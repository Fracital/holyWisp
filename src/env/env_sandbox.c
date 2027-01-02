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

static int join_path2(char *out, size_t cap, const char *a, size_t alen, const char *b, size_t blen) {
	if (alen >= cap || blen >= cap - alen) return -1;
	memcpy(out, a, alen);
	memcpy(out + alen, b, blen);
	out[alen + blen] = '\0';
	return 0;
}

static void env_kv_copy(char *dst, size_t cap, const char *prefix, size_t plen, const char *val) {
	if (plen >= cap) return;
	memcpy(dst, prefix, plen);
	size_t vlen = val ? strlen(val) : 0;
	if (vlen >= cap - plen) vlen = cap - plen - 1;
	if (vlen > 0) memcpy(dst + plen, val, vlen);
	dst[plen + vlen] = '\0';
}

static void copy_str_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	size_t len = src ? strlen(src) : 0;
	if (len >= cap) len = cap - 1;
	if (len > 0) memcpy(dst, src, len);
	dst[len] = '\0';
}

static size_t fmt_i32(int val, char out[16]) {
	char rev[16];
	size_t n = 0;
	uint32_t u;
	int neg = 0;
	if (val < 0) {
		neg = 1;
		u = (uint32_t)(-(val + 1)) + 1u;
	} else {
		u = (uint32_t)val;
	}
	do {
		rev[n++] = (char)('0' + (u % 10u));
		u /= 10u;
	} while (u > 0);
	size_t o = 0;
	if (neg) out[o++] = '-';
	for (size_t i = 0; i < n; i++) out[o++] = rev[n - 1 - i];
	out[o] = '\0';
	return o;
}

static int dir_has_rootfs(const char *dir) {
	if (!dir_exists(dir)) return 0;
	size_t dlen = strlen(dir);
	char sub[HW_ENV_PATH_MAX + 16];
	struct stat st;
	if (join_path2(sub, sizeof(sub), dir, dlen, "/bin", 4) == 0 && stat(sub, &st) == 0) return 1;
	if (join_path2(sub, sizeof(sub), dir, dlen, "/usr", 4) == 0 && stat(sub, &st) == 0) return 1;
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

static const char *pool_join_slash(char *pool, size_t pool_cap, size_t *off, const char *a, size_t alen, const char *b,
                                   size_t blen) {
	if (!pool || pool_cap == 0) return NULL;
	size_t need = alen + 1 + blen + 1;
	if (need > pool_cap - *off) return NULL;
	char *dst = pool + *off;
	memcpy(dst, a, alen);
	dst[alen] = '/';
	memcpy(dst + alen + 1, b, blen);
	dst[alen + 1 + blen] = '\0';
	*off += need;
	return dst;
}

static int push_arg(const char *argv_out[HW_ENV_MAX_ARGV], int *argc, const char *arg) {
	if (!arg || *argc + 1 >= HW_ENV_MAX_ARGV) return -1;
	argv_out[(*argc)++] = arg;
	return 0;
}

static int build_cargo_target_dir(const char *upper_dir, char *out, size_t cap) {
	if (!upper_dir || !upper_dir[0] || !out || cap == 0) return -1;
	size_t len = strlen(upper_dir);
	while (len > 1 && upper_dir[len - 1] == '/') len--;
	static const char suf[] = "/../cargo-target";
	return join_path2(out, cap, upper_dir, len, suf, sizeof(suf) - 1);
}

static const char *get_host_home(void) {
	const char *home = getenv("HOME");
	return (home && home[0]) ? home : "/home/dev";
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

	const char *home = get_host_home();
	size_t home_len = strlen(home);

	static const struct {
		const char *rel_host;
		size_t rel_len;
		const char *guest_path;
	} shared_caches[] = {
	    {".cache/ccache", 13, "/tmp/hw-cache/ccache"},
	    {".cargo/registry", 15, "/tmp/hw-cache/cargo/registry"},
	    {".cargo/git", 10, "/tmp/hw-cache/cargo/git"},
	    {".cache/zig", 10, "/tmp/hw-cache/zig"},
	    {".local/share/pnpm", 17, "/tmp/hw-cache/pnpm"},
	    {".cache/holywisp", 15, "/tmp/hw-cache/holywisp"},
	};

	for (size_t i = 0; i < sizeof(shared_caches) / sizeof(shared_caches[0]); i++) {
		const char *src_s = pool_join_slash(str_pool, pool_cap, &pool_off, home, home_len, shared_caches[i].rel_host,
		                                    shared_caches[i].rel_len);
		if (!src_s || push_arg(argv_out, &argc, "--bind-try") != 0 || push_arg(argv_out, &argc, src_s) != 0 ||
		    push_arg(argv_out, &argc, shared_caches[i].guest_path) != 0) {
			return -1;
		}
	}

	// Bind a per-env cargo target dir outside upper_dir so concurrent builds do not contend
	// on one shared target lock and upper_dir snapshots stay small.
	if (has_workspace) {
		char cargo_target_src[HW_ENV_PATH_MAX];
		if (build_cargo_target_dir(rec->upper_dir, cargo_target_src, sizeof(cargo_target_src)) == 0) {
			const char *ct_s = pool_strdup(str_pool, pool_cap, &pool_off, cargo_target_src);
			if (!ct_s || push_arg(argv_out, &argc, "--bind-try") != 0 || push_arg(argv_out, &argc, ct_s) != 0 ||
			    push_arg(argv_out, &argc, "/tmp/hw-cache/cargo-target") != 0) {
				return -1;
			}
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
		const char *rel_host;
		size_t rel_len;
		const char *guest_path;
	} ro_tools[] = {
	    {"ida-pro-9.4", 11, "/tmp/hw-tools/ida-pro-9.4"},
	    {"ida-pro-9.5", 11, "/tmp/hw-tools/ida-pro-9.5"},
	    {"idapro.hexlic", 13, "/tmp/hw-tools/idapro.hexlic"},
	    {".local/bin/ida64", 16, "/tmp/hw-bin/ida64"},
	    {".local/bin/idat64", 17, "/tmp/hw-bin/idat64"},
	    {".local/bin/idat", 15, "/tmp/hw-bin/idat"},
	    {".local/opt/blender-5.3.0-linux-x64", 34, "/tmp/hw-tools/blender-5.3.0-linux-x64"},
	    {".local/opt/blender-mcp", 22, "/tmp/hw-tools/blender-mcp"},
	    {".local/bin/blender", 18, "/tmp/hw-bin/blender"},
	    {".local/opt/node", 15, "/tmp/hw-tools/node"},
	    {".local/opt/node-v24.22.3-linux-x64", 34, "/tmp/hw-tools/node-v24.22.3-linux-x64"},
	    {".local/bin", 10, "/tmp/hw-local-bin"},
	    {".local/bin/holywisp", 19, "/tmp/hw-bin/holywisp"},
	    {".local/bin/holywisp-mcp", 23, "/tmp/hw-bin/holywisp-mcp"},
	};

	for (size_t i = 0; i < sizeof(ro_tools) / sizeof(ro_tools[0]); i++) {
		const char *src_s = pool_join_slash(str_pool, pool_cap, &pool_off, home, home_len, ro_tools[i].rel_host,
		                                    ro_tools[i].rel_len);
		if (!src_s || push_arg(argv_out, &argc, "--ro-bind-try") != 0 || push_arg(argv_out, &argc, src_s) != 0 ||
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

int hw_env_sandbox_exec_stream(const hw_env_record *rec, const char *cmd, int timeout_ms, hw_env_stream_cb cb,
                               void *cb_ctx, hw_buf *out, hw_env_exec_result *res, char *err, size_t err_cap) {
	if (!rec || !cmd || !cmd[0]) {
		set_err(err, err_cap, "invalid sandbox exec arguments");
		return -1;
	}
	if (timeout_ms <= 0) timeout_ms = ENV_EXEC_DEFAULT_TIMEOUT_MS;

	if (res) {
		memset(res, 0, sizeof(*res));
		res->exit_code = -1;
		copy_str_trunc(res->runner_host, sizeof(res->runner_host), rec->host[0] ? rec->host : "devbox");
		copy_str_trunc(res->route_reason, sizeof(res->route_reason), "bwrap-local");
	}

	int has_workspace = dir_exists(rec->upper_dir);
	if (has_workspace) {
		char cargo_target_src[HW_ENV_PATH_MAX];
		if (build_cargo_target_dir(rec->upper_dir, cargo_target_src, sizeof(cargo_target_src)) == 0) {
			(void)mkdir(cargo_target_src, 0700);
		}
	}

	char pool[8192];
	const char *argv[HW_ENV_MAX_ARGV];
	if (hw_env_sandbox_build_argv(rec, cmd, pool, sizeof(pool), argv) < 0) {
		set_err(err, err_cap, "failed to build bubblewrap argv");
		return -1;
	}

	char env_id[HW_ENV_ID_MAX + 16];
	char env_host[HW_ENV_HOST_MAX + 16];
	char env_owner[HW_ENV_USER_MAX + 16];
	char env_device[HW_ENV_DEVICE_MAX + 16];
	char env_repo[HW_ENV_REPO_MAX + 16];
	char env_toolchain[HW_ENV_TOOLCHAIN_MAX + 24];
	char env_vibe_sess[HW_ENV_URL_MAX + 24];
	env_kv_copy(env_id, sizeof(env_id), "HW_ENV_ID=", 10, rec->id);
	env_kv_copy(env_host, sizeof(env_host), "HW_ENV_HOST=", 12, rec->host[0] ? rec->host : "devbox");
	env_kv_copy(env_owner, sizeof(env_owner), "HW_ENV_OWNER=", 13, rec->owner);
	env_kv_copy(env_device, sizeof(env_device), "HW_ENV_DEVICE=", 14, rec->device);
	env_kv_copy(env_repo, sizeof(env_repo), "HW_ENV_REPO=", 12, rec->repo);
	env_kv_copy(env_toolchain, sizeof(env_toolchain), "HW_ENV_TOOLCHAIN=", 17, rec->toolchain);
	env_kv_copy(env_vibe_sess, sizeof(env_vibe_sess), "HW_VIBE_SESS_URL=", 17, rec->vibe_sess_url);

	const char *envp[18] = {
	    "PATH=/tmp/hw-bin:/tmp/hw-tools/node/bin:/tmp/hw-tools/blender-5.3.0-linux-x64:/tmp/hw-tools/ida-pro-9.5:/tmp/hw-local-bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
	    has_workspace ? "HOME=/tmp/workspace" : "HOME=/tmp",
	    "TERM=xterm-256color",
	    "IDAUSR=/tmp/hw-tools",
	    "CCACHE_DIR=/tmp/hw-cache/ccache",
	    "CARGO_HOME=/tmp/hw-cache/cargo",
	    has_workspace ? "CARGO_TARGET_DIR=/tmp/hw-cache/cargo-target" : "CARGO_TARGET_DIR=/tmp/cargo-target",
	    "ZIG_GLOBAL_CACHE_DIR=/tmp/hw-cache/zig",
	    "PNPM_HOME=/tmp/hw-cache/pnpm",
	    env_id,
	    env_host,
	    env_owner,
	    env_device,
	    env_repo,
	    env_toolchain,
	    env_vibe_sess,
	    NULL,
	};

	int pfd_out[2];
	int pfd_err[2];
	if (pipe(pfd_out) != 0) {
		set_err(err, err_cap, "stdout pipe failed: %s", strerror(errno));
		return -1;
	}
	if (pipe(pfd_err) != 0) {
		set_err(err, err_cap, "stderr pipe failed: %s", strerror(errno));
		close(pfd_out[0]);
		close(pfd_out[1]);
		return -1;
	}
	(void)fcntl(pfd_out[0], F_SETFD, FD_CLOEXEC);
	(void)fcntl(pfd_out[1], F_SETFD, FD_CLOEXEC);
	(void)fcntl(pfd_err[0], F_SETFD, FD_CLOEXEC);
	(void)fcntl(pfd_err[1], F_SETFD, FD_CLOEXEC);

	uint64_t start_ms = hw_now_ms();
	pid_t pid = fork();
	if (pid < 0) {
		set_err(err, err_cap, "fork failed: %s", strerror(errno));
		close(pfd_out[0]);
		close(pfd_out[1]);
		close(pfd_err[0]);
		close(pfd_err[1]);
		return -1;
	}

	if (pid == 0) {
		setpgid(0, 0);
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			close(devnull);
		}
		dup2(pfd_out[1], STDOUT_FILENO);
		dup2(pfd_err[1], STDERR_FILENO);
		close(pfd_out[0]);
		close(pfd_out[1]);
		close(pfd_err[0]);
		close(pfd_err[1]);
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
	close(pfd_out[1]);
	close(pfd_err[1]);
	(void)hw_set_nonblock(pfd_out[0]);
	(void)hw_set_nonblock(pfd_err[0]);

	size_t captured = 0;
	int truncated = 0;
	int timed_out = 0;
	uint64_t deadline = start_ms + (uint64_t)timeout_ms;

	struct pollfd pfds[2];
	pfds[0].fd = pfd_out[0];
	pfds[0].events = POLLIN;
	pfds[1].fd = pfd_err[0];
	pfds[1].events = POLLIN;

	while (pfds[0].fd >= 0 || pfds[1].fd >= 0) {
		uint64_t now = hw_now_ms();
		if (now >= deadline) {
			timed_out = 1;
			kill(-pid, SIGKILL);
			break;
		}
		int rem = (int)(deadline - now);
		pfds[0].revents = 0;
		pfds[1].revents = 0;

		int pr = poll(pfds, 2, rem);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (pr == 0) {
			timed_out = 1;
			kill(-pid, SIGKILL);
			break;
		}

		for (int i = 0; i < 2; i++) {
			if (pfds[i].fd < 0) continue;
			if ((pfds[i].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) == 0) continue;
			if (pfds[i].revents & POLLNVAL) {
				close(pfds[i].fd);
				pfds[i].fd = -1;
				continue;
			}

			uint8_t chunk[4096];
			ssize_t r = read(pfds[i].fd, chunk, sizeof(chunk));
			if (r > 0) {
				if (cb) {
					cb(i, chunk, (size_t)r, cb_ctx);
				}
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
			} else if (r == 0) {
				close(pfds[i].fd);
				pfds[i].fd = -1;
			} else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
				close(pfds[i].fd);
				pfds[i].fd = -1;
			}
		}
	}
	if (pfds[0].fd >= 0) close(pfds[0].fd);
	if (pfds[1].fd >= 0) close(pfds[1].fd);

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

int hw_env_sandbox_exec(const hw_env_record *rec, const char *cmd, int timeout_ms, hw_buf *out, hw_env_exec_result *res,
                        char *err, size_t err_cap) {
	return hw_env_sandbox_exec_stream(rec, cmd, timeout_ms, NULL, NULL, out, res, err, err_cap);
}

void hw_env_firehose_emit_failure(const hw_env_record *rec, const char *step, int exit_code, const char *summary) {
	(void)summary;
	const char *home = get_host_home();
	size_t home_len = strlen(home);
	char firehose_bin[HW_ENV_PATH_MAX];
	static const char fh_rel[] = "/.local/bin/ci-firehose";
	if (join_path2(firehose_bin, sizeof(firehose_bin), home, home_len, fh_rel, sizeof(fh_rel) - 1) != 0) return;
	if (access(firehose_bin, X_OK) != 0) return;

	const char *repo_name = (rec && rec->repo[0]) ? rec->repo : ((rec && rec->id[0]) ? rec->id : "unknown");
	const char *step_name = (step && step[0]) ? step : "exec";
	char exit_str[16];
	(void)fmt_i32(exit_code, exit_str);
	char home_env[HW_ENV_PATH_MAX + 8];
	env_kv_copy(home_env, sizeof(home_env), "HOME=", 5, home);

	const char *argv[9] = {
	    "ci-firehose", "emit", "--repo", repo_name, "--step", step_name, "--exit", exit_str, NULL,
	};
	const char *envp[3] = {
	    "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
	    home_env,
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
