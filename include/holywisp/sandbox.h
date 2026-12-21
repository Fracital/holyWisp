/*
 * holywisp/sandbox.h - forked-child process sandbox with tiered hardening.
 *
 * All isolation (close_range, setsid, no_new_privs, dumpable=0, env scrub,
 * rlimits, user/mount/pid namespaces, overlayfs, Landlock ABI v6, seccomp-bpf)
 * runs strictly inside a forked/cloned child process and never alters the
 * caller's shared epoll worker thread or parent process state.
 */
#ifndef HOLYWISP_SANDBOX_H
#define HOLYWISP_SANDBOX_H

#include <stddef.h>
#include <stdint.h>

typedef enum hw_sandbox_tier {
	HW_SANDBOX_STRICT = 0,  // Maximum isolation: strict fs/net/ipc scoping + seccomp deny list
	HW_SANDBOX_BUILDER = 1, // Build tier: shared CAS lowerdir + ephemeral upperdir/workdir
	HW_SANDBOX_TRUSTED = 2, // Minimal isolation: fd scrub, no_new_privs, dumpable=0, env scrub, rlimits
} hw_sandbox_tier;

#define HW_SANDBOX_OK          0
#define HW_SANDBOX_ERR         -1
#define HW_SANDBOX_UNAVAILABLE -2

typedef struct hw_sandbox_limits {
	uint64_t rlimit_nproc;  // 0 = tier default
	uint64_t rlimit_as;     // bytes, 0 = tier default
	uint64_t rlimit_nofile; // 0 = tier default
	uint64_t rlimit_fsize;  // bytes, 0 = tier default
	uint64_t rlimit_cpu;    // seconds, 0 = tier default
	uint32_t timeout_s;     // wall-clock timeout in seconds, 0 = 60
} hw_sandbox_limits;

typedef struct hw_sandbox_opts {
	hw_sandbox_tier tier;
	const char *work_dir;              // Working directory / repo dir inside sandbox (required)
	const char *lower_dir;             // Optional read-only shared CAS lowerdir for overlayfs
	const char *const *ro_paths;       // Optional NULL-terminated extra read-only paths for Landlock
	const char *const *rw_paths;       // Optional NULL-terminated extra read-write paths for Landlock
	const char *const *extra_env;      // Optional NULL-terminated "KEY=VALUE" entries applied after env scrub
	const uint16_t *allow_tcp_connect; // Optional TCP connect ports for Landlock
	size_t allow_tcp_connect_count;
	const uint16_t *allow_tcp_bind; // Optional TCP bind ports for Landlock
	size_t allow_tcp_bind_count;
	int allow_network; // 0 = scope TCP via Landlock when supported, 1 = allow outbound TCP
	hw_sandbox_limits limits;
} hw_sandbox_opts;

typedef struct hw_sandbox_result {
	int exit_code;     // Child exit status (0-255) if exited normally, -1 if killed by signal
	int term_signal;   // Signal number if killed by signal, 0 otherwise
	int timed_out;     // 1 if killed due to wall-clock timeout
	int used_overlay;  // 1 if overlayfs succeeded, 0 if bind-mount/direct fallback used
	int used_landlock; // 1 if Landlock LSM ruleset was applied
	int used_seccomp;  // 1 if seccomp-bpf filter was applied
	int used_userns;   // 1 if CLONE_NEWUSER|NEWNS|NEWPID was applied
} hw_sandbox_result;

// Populate default options for the given tier.
void hw_sandbox_opts_defaults(hw_sandbox_opts *opts, hw_sandbox_tier tier);

// Run argv[0..] inside an isolated child process.
// Never mutates the caller's namespaces, rlimits, Landlock, or seccomp state.
// Returns HW_SANDBOX_OK when child exited normally with status 0,
// HW_SANDBOX_UNAVAILABLE when sandboxing is unsupported on this platform,
// or HW_SANDBOX_ERR on setup error or non-zero/signaled exit.
int hw_sandbox_run_cmd(const hw_sandbox_opts *opts, char *const argv[], char *stdout_buf, size_t stdout_cap,
                       char *stderr_buf, size_t stderr_cap, hw_sandbox_result *result, char *err, size_t err_cap);

#endif
