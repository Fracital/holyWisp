/*
 * src/env/env_sandbox.c - Hardened bubblewrap sandbox execution for holyWisp envs.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "holywisp/env.h"
#include "holywisp/hw.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

#define ENV_EXEC_DEFAULT_TIMEOUT_MS 30000
#define ENV_EXEC_MAX_CAPTURE_BYTES  (1024 * 1024)

static void set_err(char *err, size_t err_cap, const char *fmt, ...) {
	if (!err || err_cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, err_cap, fmt, ap);
	va_end(ap);
}

static int dir_exists(const char *path) {
	if (!path || !path[0]) return 0;
	struct stat st;
	return (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) ? 1 : 0;
}

static int dir_has_rootfs(const char *dir) {
	if (!dir_exists(dir)) return 0;
	char sub[HW_ENV_PATH_MAX + 16];
	int n = snprintf(sub, sizeof(sub), "%s/bin", dir);
	if (n > 0 && (size_t)n < sizeof(sub)) {
		struct stat st;
		if (stat(sub, &st) == 0) return 1;
	}
	n = snprintf(sub, sizeof(sub), "%s/usr", dir);
	if (n > 0 && (size_t)n < sizeof(sub)) {
		struct stat st;
		if (stat(sub, &st) == 0) return 1;
	}
	return 0;
}

static const char *pool_strdup(char *pool, size_t pool_cap, size_t *off, const char *s) {
	if (!s) return NULL;
	if (!pool || pool_cap == 0) return s;
	size_t len = strlen(s) + 1;
	if (*off + len > pool_cap) return NULL;
	char *dst = pool + *off;
	memcpy(dst, s, len);
	*off += len;
	return dst;
}

static int push_arg(const char *argv_out[HW_ENV_MAX_ARGV], int *argc, const char *arg) {
	if (!arg || *argc + 1 >= HW_ENV_MAX_ARGV) return -1;
	argv_out[(*argc)++] = arg;
	return 0;
}

int hw_env_sandbox_build_argv(const hw_env_record *rec, const char *cmd, char *str_pool, size_t pool_cap,
                              const char *argv_out[HW_ENV_MAX_ARGV]) {
	if (!rec || !cmd || !cmd[0] || !argv_out) return -1;

	size_t pool_off = 0;
	int argc = 0;

	const char *host = rec->id[0] ? rec->id : "holywisp-env";
	const char *host_s = pool_strdup(str_pool, pool_cap, &pool_off, host);
	const char *cmd_s = pool_strdup(str_pool, pool_cap, &pool_off, cmd);
	if (!host_s || !cmd_s) return -1;

	if (push_arg(argv_out, &argc, "/usr/bin/bwrap") != 0 || push_arg(argv_out, &argc, "--unshare-user") != 0 ||
	    push_arg(argv_out, &argc, "--unshare-pid") != 0 || push_arg(argv_out, &argc, "--unshare-ipc") != 0 ||
	    push_arg(argv_out, &argc, "--unshare-uts") != 0 || push_arg(argv_out, &argc, "--die-with-parent") != 0 ||
	    push_arg(argv_out, &argc, "--new-session") != 0 || push_arg(argv_out, &argc, "--cap-drop") != 0 ||
	    push_arg(argv_out, &argc, "ALL") != 0 || push_arg(argv_out, &argc, "--hostname") != 0 ||
	    push_arg(argv_out, &argc, host_s) != 0) {
		return -1;
	}
	// Proxmox LXC containers mount /proc/sys read-only, which causes bwrap --disable-userns
	// to fail with EROFS when writing max_user_namespaces; enable it whenever writable.
	if (access("/proc/sys/user/max_user_namespaces", W_OK) == 0) {
		if (push_arg(argv_out, &argc, "--disable-userns") != 0) return -1;
	}

	if (rec->isolated_net) {
		if (push_arg(argv_out, &argc, "--unshare-net") != 0) return -1;
	}

	if (dir_has_rootfs(rec->merged_dir)) {
		const char *merged_s = pool_strdup(str_pool, pool_cap, &pool_off, rec->merged_dir);
		if (!merged_s || push_arg(argv_out, &argc, "--bind") != 0 || push_arg(argv_out, &argc, merged_s) != 0 ||
		    push_arg(argv_out, &argc, "/") != 0) {
			return -1;
		}
	} else if (dir_has_rootfs(rec->rootfs_dir)) {
		const char *rootfs_s = pool_strdup(str_pool, pool_cap, &pool_off, rec->rootfs_dir);
		if (!rootfs_s || push_arg(argv_out, &argc, "--ro-bind") != 0 || push_arg(argv_out, &argc, rootfs_s) != 0 ||
		    push_arg(argv_out, &argc, "/") != 0) {
			return -1;
		}
	} else {
		if (push_arg(argv_out, &argc, "--ro-bind") != 0 || push_arg(argv_out, &argc, "/") != 0 ||
		    push_arg(argv_out, &argc, "/") != 0) {
			return -1;
		}
	}

	if (push_arg(argv_out, &argc, "--dev") != 0 || push_arg(argv_out, &argc, "/dev") != 0 ||
	    push_arg(argv_out, &argc, "--proc") != 0 || push_arg(argv_out, &argc, "/proc") != 0 ||
	    push_arg(argv_out, &argc, "--tmpfs") != 0 || push_arg(argv_out, &argc, "/tmp") != 0) {
		return -1;
	}

	int has_workspace = dir_exists(rec->upper_dir);
	if (has_workspace) {
		const char *upper_s = pool_strdup(str_pool, pool_cap, &pool_off, rec->upper_dir);
		if (!upper_s || push_arg(argv_out, &argc, "--bind") != 0 || push_arg(argv_out, &argc, upper_s) != 0 ||
		    push_arg(argv_out, &argc, "/tmp/workspace") != 0) {
			return -1;
		}
	}

	const char *home = getenv("HOME");
	if (!home || !home[0]) home = "/home/dev";

	static const struct {
		const char *rel_host;
		const char *guest_path;
	} shared_caches[] = {
	    {".cache/ccache", "/tmp/hw-cache/ccache"},     {".cargo/registry", "/tmp/hw-cache/cargo/registry"},
	    {".cargo/git", "/tmp/hw-cache/cargo/git"},     {".cache/hw-cargo-target", "/tmp/hw-cache/cargo-target"},
	    {".cache/zig", "/tmp/hw-cache/zig"},           {".local/share/pnpm", "/tmp/hw-cache/pnpm"},
	    {".cache/holywisp", "/tmp/hw-cache/holywisp"},
	};

	for (size_t i = 0; i < sizeof(shared_caches) / sizeof(shared_caches[0]); i++) {
		char cache_src[HW_ENV_PATH_MAX];
		int n = snprintf(cache_src, sizeof(cache_src), "%s/%s", home, shared_caches[i].rel_host);
		if (n < 0 || (size_t)n >= sizeof(cache_src)) return -1;
		const char *src_s = pool_strdup(str_pool, pool_cap, &pool_off, cache_src);
		if (!src_s || push_arg(argv_out, &argc, "--bind-try") != 0 || push_arg(argv_out, &argc, src_s) != 0 ||
		    push_arg(argv_out, &argc, shared_caches[i].guest_path) != 0) {
			return -1;
		}
	}

	int has_repo = (rec->repo_path[0] && dir_exists(rec->repo_path));
	if (has_repo) {
		const char *repo_s = pool_strdup(str_pool, pool_cap, &pool_off, rec->repo_path);
		if (!repo_s || push_arg(argv_out, &argc, "--bind") != 0 || push_arg(argv_out, &argc, repo_s) != 0 ||
		    push_arg(argv_out, &argc, "/tmp/repo") != 0) {
			return -1;
		}
	}

	static const struct {
		const char *host_path;
		const char *guest_path;
	} ro_tools[] = {
	    {"/home/dev/ida-pro-9.4", "/tmp/hw-tools/ida-pro-9.4"},
	    {"/home/dev/ida-pro-9.5", "/tmp/hw-tools/ida-pro-9.5"},
	    {"/home/dev/idapro.hexlic", "/tmp/hw-tools/idapro.hexlic"},
	    {"/home/dev/.local/bin/ida64", "/tmp/hw-bin/ida64"},
	    {"/home/dev/.local/bin/idat64", "/tmp/hw-bin/idat64"},
	    {"/home/dev/.local/bin/idat", "/tmp/hw-bin/idat"},
	    {"/home/dev/.local/opt/blender-5.3.0-linux-x64", "/tmp/hw-tools/blender-5.3.0-linux-x64"},
	    {"/home/dev/.local/opt/blender-mcp", "/tmp/hw-tools/blender-mcp"},
	    {"/home/dev/.local/bin/blender", "/tmp/hw-bin/blender"},
	    {"/home/dev/.local/opt/node", "/tmp/hw-tools/node"},
	    {"/home/dev/.local/opt/node-v24.22.3-linux-x64", "/tmp/hw-tools/node-v24.22.3-linux-x64"},
	    {"/home/dev/.local/bin", "/tmp/hw-local-bin"},
	    {"/home/dev/.local/bin/holywisp", "/tmp/hw-bin/holywisp"},
	    {"/home/dev/.local/bin/holywisp-mcp", "/tmp/hw-bin/holywisp-mcp"},
	};

	for (size_t i = 0; i < sizeof(ro_tools) / sizeof(ro_tools[0]); i++) {
		if (push_arg(argv_out, &argc, "--ro-bind-try") != 0 || push_arg(argv_out, &argc, ro_tools[i].host_path) != 0 ||
		    push_arg(argv_out, &argc, ro_tools[i].guest_path) != 0) {
			return -1;
		}
	}

	if (push_arg(argv_out, &argc, "--chdir") != 0 ||
	    push_arg(argv_out, &argc, has_repo ? "/tmp/repo" : (has_workspace ? "/tmp/workspace" : "/tmp")) != 0 ||
	    push_arg(argv_out, &argc, "--") != 0 || push_arg(argv_out, &argc, "/bin/sh") != 0 ||
	    push_arg(argv_out, &argc, "-c") != 0 || push_arg(argv_out, &argc, cmd_s) != 0) {
		return -1;
	}

	argv_out[argc] = NULL;
	return argc;
}

int hw_env_sandbox_exec(const hw_env_record *rec, const char *cmd, int timeout_ms, hw_buf *out, hw_env_exec_result *res,
                        char *err, size_t err_cap) {
	if (!rec || !cmd || !cmd[0]) {
		set_err(err, err_cap, "invalid sandbox exec arguments");
		return -1;
	}
	if (timeout_ms <= 0) timeout_ms = ENV_EXEC_DEFAULT_TIMEOUT_MS;

	if (res) {
		memset(res, 0, sizeof(*res));
		res->exit_code = -1;
		snprintf(res->runner_host, sizeof(res->runner_host), "%s", rec->host[0] ? rec->host : "devbox");
		snprintf(res->route_reason, sizeof(res->route_reason), "bwrap-local");
	}

	char pool[8192];
	const char *argv[HW_ENV_MAX_ARGV];
	if (hw_env_sandbox_build_argv(rec, cmd, pool, sizeof(pool), argv) < 0) {
		set_err(err, err_cap, "failed to build bubblewrap argv");
		return -1;
	}

	int has_workspace = dir_exists(rec->upper_dir);
	char env_id[HW_ENV_ID_MAX + 16];
	char env_owner[HW_ENV_USER_MAX + 16];
	char env_device[HW_ENV_DEVICE_MAX + 16];
	char env_repo[HW_ENV_REPO_MAX + 16];
	char env_toolchain[HW_ENV_TOOLCHAIN_MAX + 24];
	char env_vibe_sess[HW_ENV_URL_MAX + 24];
	snprintf(env_id, sizeof(env_id), "HW_ENV_ID=%s", rec->id);
	snprintf(env_owner, sizeof(env_owner), "HW_ENV_OWNER=%s", rec->owner);
	snprintf(env_device, sizeof(env_device), "HW_ENV_DEVICE=%s", rec->device);
	snprintf(env_repo, sizeof(env_repo), "HW_ENV_REPO=%s", rec->repo);
	snprintf(env_toolchain, sizeof(env_toolchain), "HW_ENV_TOOLCHAIN=%s", rec->toolchain);
	snprintf(env_vibe_sess, sizeof(env_vibe_sess), "HW_VIBE_SESS_URL=%s", rec->vibe_sess_url);

	const char *envp[16] = {
	    "PATH=/tmp/hw-bin:/tmp/hw-tools/node/bin:/tmp/hw-tools/blender-5.3.0-linux-x64:/tmp/hw-tools/ida-pro-9.5:/tmp/hw-local-bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
	    has_workspace ? "HOME=/tmp/workspace" : "HOME=/tmp",
	    "TERM=xterm-256color",
	    "IDAUSR=/tmp/hw-tools",
	    "CCACHE_DIR=/tmp/hw-cache/ccache",
	    "CARGO_HOME=/tmp/hw-cache/cargo",
	    "CARGO_TARGET_DIR=/tmp/hw-cache/cargo-target",
	    "ZIG_GLOBAL_CACHE_DIR=/tmp/hw-cache/zig",
	    "PNPM_HOME=/tmp/hw-cache/pnpm",
	    env_id,
	    env_owner,
	    env_device,
	    env_repo,
	    env_toolchain,
	    env_vibe_sess,
	    NULL,
	};

	int pfd[2];
	if (pipe(pfd) != 0) {
		set_err(err, err_cap, "pipe failed: %s", strerror(errno));
		return -1;
	}
	(void)fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
	(void)fcntl(pfd[1], F_SETFD, FD_CLOEXEC);

	uint64_t start_ms = hw_now_ms();
	pid_t pid = fork();
	if (pid < 0) {
		set_err(err, err_cap, "fork failed: %s", strerror(errno));
		close(pfd[0]);
		close(pfd[1]);
		return -1;
	}

	if (pid == 0) {
		setpgid(0, 0);
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			close(devnull);
		}
		dup2(pfd[1], STDOUT_FILENO);
		dup2(pfd[1], STDERR_FILENO);
		close(pfd[0]);
		close(pfd[1]);
		// POSIX execve signature takes non-const char *const *.
		execve(argv[0], (char *const *)(uintptr_t)argv, (char *const *)(uintptr_t)envp);
		char eb[256];
		int elen = snprintf(eb, sizeof(eb), "execve(%s): %s\n", argv[0], strerror(errno));
		if (elen > 0) {
			ssize_t wr = write(STDERR_FILENO, eb, (size_t)(elen < (int)sizeof(eb) ? elen : (int)sizeof(eb) - 1));
			(void)wr;
		}
		_exit(127);
	}

	(void)setpgid(pid, pid);
	close(pfd[1]);
	(void)hw_set_nonblock(pfd[0]);

	size_t captured = 0;
	int truncated = 0;
	int timed_out = 0;
	uint64_t deadline = start_ms + (uint64_t)timeout_ms;

	for (;;) {
		uint64_t now = hw_now_ms();
		if (now >= deadline) {
			timed_out = 1;
			kill(-pid, SIGKILL);
			break;
		}
		int rem = (int)(deadline - now);
		struct pollfd pf;
		pf.fd = pfd[0];
		pf.events = POLLIN;
		pf.revents = 0;

		int pr = poll(&pf, 1, rem);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (pr == 0) {
			timed_out = 1;
			kill(-pid, SIGKILL);
			break;
		}

		uint8_t chunk[4096];
		ssize_t r = read(pfd[0], chunk, sizeof(chunk));
		if (r > 0) {
			if (out) {
				if (captured < ENV_EXEC_MAX_CAPTURE_BYTES) {
					size_t room = ENV_EXEC_MAX_CAPTURE_BYTES - captured;
					size_t take = (size_t)r <= room ? (size_t)r : room;
					(void)hw_buf_append(out, chunk, take);
					captured += take;
					if (take < (size_t)r) truncated = 1;
				} else {
					truncated = 1;
				}
			}
			continue;
		}
		if (r == 0) break;
		if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
		break;
	}
	close(pfd[0]);

	int status = 0;
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) break;
	}

	long elapsed = (long)(hw_now_ms() - start_ms);
	if (res) {
		res->duration_ms = elapsed;
		res->truncated = truncated;
	}

	if (timed_out) {
		if (res) res->exit_code = 124;
		set_err(err, err_cap, "sandbox command timed out after %d ms", timeout_ms);
		return -1;
	}

	int code = WIFEXITED(status) ? WEXITSTATUS(status) : (WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1);
	if (res) res->exit_code = code;
	return 0;
}

void hw_env_firehose_emit_failure(const hw_env_record *rec, const char *step, int exit_code, const char *summary) {
	(void)summary;
	static const char firehose_bin[] = "/home/dev/.local/bin/ci-firehose";
	if (access(firehose_bin, X_OK) != 0) return;

	const char *repo_name = (rec && rec->repo[0]) ? rec->repo : ((rec && rec->id[0]) ? rec->id : "unknown");
	const char *step_name = (step && step[0]) ? step : "exec";
	char exit_str[24];
	snprintf(exit_str, sizeof(exit_str), "%d", exit_code);

	const char *argv[9] = {
	    "ci-firehose", "emit", "--repo", repo_name, "--step", step_name, "--exit", exit_str, NULL,
	};
	const char *envp[3] = {
	    "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
	    "HOME=/home/dev",
	    NULL,
	};

	pid_t pid = fork();
	if (pid < 0) return;
	if (pid == 0) {
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > STDERR_FILENO) close(devnull);
		}
		execve(firehose_bin, (char *const *)(uintptr_t)argv, (char *const *)(uintptr_t)envp);
		_exit(127);
	}

	uint64_t deadline = hw_now_ms() + 2000;
	int status = 0;
	for (;;) {
		pid_t r = waitpid(pid, &status, WNOHANG);
		if (r == pid || (r < 0 && errno != EINTR)) return;
		if (hw_now_ms() >= deadline) {
			(void)kill(pid, SIGKILL);
			while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
			}
			return;
		}
		(void)poll(NULL, 0, 20);
	}
}
