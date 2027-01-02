/*
 * server/git_sync.h implementation: zero-rate-limit Git repo sync and auto-updater.
 */
#include "git_sync.h"

#include <stdio.h>
#include <string.h>

#if defined(__linux__) || defined(__APPLE__)

#include "holywisp/aead.h"
#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sandbox.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include "asset_cache.h"
#include "bake.h"
#include "dev_hmr.h"
#include "nextjs.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

#define GIT_DEFAULT_POLL_S    60
#define GIT_DEFAULT_TIMEOUT_S 60
#define GIT_OUTPUT_MAX        (256 * 1024)

struct hw_git_sync {
	hw_git_repo_config cfg;
	pthread_mutex_t mu;
	char last_sha[HW_GIT_SHA_LEN + 1];
	uint64_t last_sync_ms;

	int running;
	_Atomic int stop;
	int wake_fds[2];
	pthread_t thread;

	// Optional CI hot-update targets (reloaded after atomic git pull + bake).
	struct hw_nextjs_app *nextjs;
	struct hw_dev_hmr *hmr;
	struct hw_asset_cache *asset_cache;
	char site_name[64];
	hw_git_sync_update_cb update_cb;
	void *update_ud;
};

static inline void git_copy_str_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strnlen(src, cap - 1);
	if (n > 0) memcpy(dst, src, n);
	dst[n] = '\0';
}

static inline int git_join_path(char *dst, size_t cap, const char *dir, size_t dlen, const char *suffix, size_t slen) {
	if (dlen + slen >= cap) return -1;
	memcpy(dst, dir, dlen);
	memcpy(dst + dlen, suffix, slen);
	dst[dlen + slen] = '\0';
	return 0;
}

static const int8_t GIT_HEX_DEC[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
    -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static const uint8_t GIT_BRANCH_BAD_LUT[256] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    ['*'] = 1, [':'] = 1, ['?'] = 1, ['['] = 1, ['\\'] = 1, ['^'] = 1, ['~'] = 1, [0x7f] = 1,
    [0x80] = 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
};

static const uint8_t GIT_WS_LUT[256] = {[' '] = 1, ['\t'] = 1, ['\r'] = 1, ['\n'] = 1};

static void set_err(char *err, size_t cap, const char *fmt, ...) HW_PRINTF(3, 4);

static void set_err(char *err, size_t cap, const char *fmt, ...) {
	if (!err || cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, cap, fmt, ap);
	va_end(ap);
}

// execvp() takes char *const[], though POSIX guarantees it does not modify the strings.
static char *exec_arg(const char *s) {
	union {
		const char *c;
		char *m;
	} u = {.c = s};
	return u.m;
}

void hw_git_repo_config_defaults(hw_git_repo_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	memcpy(cfg->branch, "main", 5);
	cfg->poll_interval_s = GIT_DEFAULT_POLL_S;
	cfg->cmd_timeout_s = GIT_DEFAULT_TIMEOUT_S;
}

int hw_git_validate_url(const char *url) {
	if (!url || !*url) return 0;
	if (url[0] == '-') return 0; // reject option injection such as --upload-pack=...
	size_t len = 0;
	unsigned char prev = 0;
	for (;; len++) {
		unsigned char c = (unsigned char)url[len];
		if (c == '\0') break;
		if (len >= 511 || c <= 0x20 || c >= 0x7f) return 0; // reject control chars, whitespace, non-ASCII
		// Reject git remote-helper syntax (ext::, fd::, etc.) in the same pass.
		if (c == ':' && prev == ':') return 0;
		prev = c;
	}
	if (len >= 512) return 0;
	if ((len >= 8 && memcmp(url, "https://", 8) == 0) || (len >= 7 && memcmp(url, "http://", 7) == 0) ||
	    (len >= 6 && memcmp(url, "git://", 6) == 0) || (len >= 7 && memcmp(url, "file://", 7) == 0)) {
		return 1;
	}
	if (len >= 6 && memcmp(url, "ssh://", 6) == 0) {
		const char *auth = url + 6;
		if (*auth == '\0' || *auth == '-' || *auth == '/') return 0;
		const char *slash = memchr(auth, '/', len - 6);
		size_t auth_len = slash ? (size_t)(slash - auth) : (len - 6);
		// Reject '-' at the start of hostname after '@' (CVE-2017-1000117).
		for (size_t i = 0; i < auth_len; i++) {
			if (auth[i] == '@') {
				const char *host = auth + i + 1;
				if (host >= auth + auth_len || *host == '-') return 0;
			}
		}
		return 1;
	}
	if (url[0] == '/') return 1;
	const char *colon = memchr(url, ':', len);
	if (colon && colon > url) {
		// SCP-style [user@]host:path — check EVERY '@' before ':' (Git splits on the last '@', CVE-2017-1000117).
		const char *last_at = NULL;
		for (const char *p = url; p < colon; p++) {
			if (*p == '@') {
				last_at = p;
				if (p + 1 >= colon || p[1] == '-' || p[1] == ':') return 0;
			}
		}
		if (last_at) return 1;
	}
	return 0;
}

int hw_git_validate_branch(const char *branch) {
	if (!branch || !*branch) return 0;
	unsigned char first = (unsigned char)branch[0];
	if (first == '-' || first == '/' || first == '.') return 0;
	unsigned char prev = 0;
	size_t len = 0;
	for (;; len++) {
		unsigned char c = (unsigned char)branch[len];
		if (c == '\0') break;
		if (len >= 127 || GIT_BRANCH_BAD_LUT[c]) return 0;
		if (prev == '.' && c == '.') return 0;
		if (prev == '/' && c == '/') return 0;
		if (prev == '@' && c == '{') return 0;
		prev = c;
	}
	if (prev == '/' || prev == '.') return 0;
	if (len >= 5 && memcmp(branch + len - 5, ".lock", 5) == 0) return 0;
	return 1;
}

int hw_git_validate_path(const char *path) {
	if (!path || !*path || path[0] == '-') return 0;
	for (size_t i = 0;; i++) {
		unsigned char c = (unsigned char)path[i];
		if (c == '\0') return i < 512;
		if (i >= 511 || c < 0x20 || c == 0x7f) return 0;
	}
}

static inline int hex_nibble(char c) {
	return GIT_HEX_DEC[(unsigned char)c];
}

int hw_git_verify_webhook(const char *secret, const void *body, size_t body_len, const char *sig_header) {
	if (!secret || !*secret || !sig_header) return 0;
	if (!body && body_len > 0) return 0;

	static const char prefix[] = "sha256=";
	size_t prefix_len = sizeof(prefix) - 1;
	if (memcmp(sig_header, prefix, prefix_len) != 0) return 0;

	const char *hex = sig_header + prefix_len;
	if (strnlen(hex, HW_SHA256_LEN * 2 + 1) != HW_SHA256_LEN * 2) return 0;

	uint8_t got[HW_SHA256_LEN];
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		int hi = hex_nibble(hex[i * 2]);
		int lo = hex_nibble(hex[i * 2 + 1]);
		if ((hi | lo) < 0) return 0;
		got[i] = (uint8_t)((hi << 4) | lo);
	}

	uint8_t expected[HW_SHA256_LEN];
	hw_hmac_sha256((const uint8_t *)secret, strlen(secret), body ? body : "", body_len, expected);

	return hw_ct_equal(got, expected, HW_SHA256_LEN);
}

// Run git with `argv` (no shell), capturing stdout/stderr up to GIT_OUTPUT_MAX bytes with timeout.
// Returns 0 if child exited with status 0, -1 otherwise.
static int run_git_cmd(char *const argv[], uint32_t timeout_s, hw_buf *stdout_out, char *err, size_t err_cap) {
	int out_pipe[2] = {-1, -1};
	int err_pipe[2] = {-1, -1};
	if (pipe(out_pipe) != 0) {
		set_err(err, err_cap, "pipe(stdout): %s", strerror(errno));
		return -1;
	}
	if (pipe(err_pipe) != 0) {
		close(out_pipe[0]);
		close(out_pipe[1]);
		set_err(err, err_cap, "pipe(stderr): %s", strerror(errno));
		return -1;
	}

	hw_set_cloexec(out_pipe[0]);
	hw_set_cloexec(out_pipe[1]);
	hw_set_cloexec(err_pipe[0]);
	hw_set_cloexec(err_pipe[1]);

	pid_t pid = fork();
	if (pid < 0) {
		set_err(err, err_cap, "fork: %s", strerror(errno));
		close(out_pipe[0]);
		close(out_pipe[1]);
		close(err_pipe[0]);
		close(err_pipe[1]);
		return -1;
	}

	if (pid == 0) {
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			if (devnull > STDERR_FILENO) close(devnull);
		}
		dup2(out_pipe[1], STDOUT_FILENO);
		dup2(err_pipe[1], STDERR_FILENO);
		close(out_pipe[0]);
		close(out_pipe[1]);
		close(err_pipe[0]);
		close(err_pipe[1]);

		// Never hang waiting for interactive credentials or run arbitrary remote-helper/hook code.
		setenv("GIT_TERMINAL_PROMPT", "0", 1);
		setenv("GIT_ALLOW_PROTOCOL", "https:http:ssh:git:file", 1);
		setenv("GIT_CONFIG_COUNT", "2", 1);
		setenv("GIT_CONFIG_KEY_0", "protocol.ext.allow", 1);
		setenv("GIT_CONFIG_VALUE_0", "never", 1);
		setenv("GIT_CONFIG_KEY_1", "core.hooksPath", 1);
		setenv("GIT_CONFIG_VALUE_1", "/dev/null", 1);
		execvp("git", argv);
		_exit(127);
	}

	close(out_pipe[1]);
	close(err_pipe[1]);
	hw_set_nonblock(out_pipe[0]);
	hw_set_nonblock(err_pipe[0]);

	hw_buf stderr_buf;
	hw_buf_init(&stderr_buf);

	uint64_t deadline = hw_now_ms() + (uint64_t)(timeout_s ? timeout_s : GIT_DEFAULT_TIMEOUT_S) * 1000ULL;
	int out_open = 1;
	int err_open = 1;
	int timed_out = 0;

	while (out_open || err_open) {
		uint64_t now = hw_now_ms();
		if (now >= deadline) {
			timed_out = 1;
			break;
		}
		int wait_ms = (int)HW_MIN(deadline - now, 1000ULL);
		struct pollfd pfds[2];
		nfds_t nfds = 0;
		int out_idx = -1;
		int err_idx = -1;
		if (out_open) {
			out_idx = (int)nfds;
			pfds[nfds].fd = out_pipe[0];
			pfds[nfds].events = POLLIN;
			pfds[nfds].revents = 0;
			nfds++;
		}
		if (err_open) {
			err_idx = (int)nfds;
			pfds[nfds].fd = err_pipe[0];
			pfds[nfds].events = POLLIN;
			pfds[nfds].revents = 0;
			nfds++;
		}

		int pr = poll(pfds, nfds, wait_ms);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (pr == 0) continue;

		char tmp[4096];
		if (out_idx >= 0 && (pfds[out_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
			for (;;) {
				ssize_t n = read(out_pipe[0], tmp, sizeof(tmp));
				if (n > 0) {
					if (stdout_out && stdout_out->len < GIT_OUTPUT_MAX) {
						size_t keep = HW_MIN((size_t)n, GIT_OUTPUT_MAX - stdout_out->len);
						hw_buf_append(stdout_out, tmp, keep);
					}
				} else if (n == 0) {
					out_open = 0;
					break;
				} else {
					if (errno == EAGAIN || errno == EWOULDBLOCK) break;
					if (errno == EINTR) continue;
					out_open = 0;
					break;
				}
			}
		}
		if (err_idx >= 0 && (pfds[err_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
			for (;;) {
				ssize_t n = read(err_pipe[0], tmp, sizeof(tmp));
				if (n > 0) {
					if (stderr_buf.len < 4096) {
						size_t keep = HW_MIN((size_t)n, 4096 - stderr_buf.len);
						hw_buf_append(&stderr_buf, tmp, keep);
					}
				} else if (n == 0) {
					err_open = 0;
					break;
				} else {
					if (errno == EAGAIN || errno == EWOULDBLOCK) break;
					if (errno == EINTR) continue;
					err_open = 0;
					break;
				}
			}
		}
	}

	close(out_pipe[0]);
	close(err_pipe[0]);

	if (timed_out) kill(pid, SIGKILL);

	int status = 0;
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) break;
	}

	if (timed_out) {
		hw_buf_free(&stderr_buf);
		set_err(err, err_cap, "git %s timed out after %us", argv[1] ? argv[1] : "",
		        timeout_s ? timeout_s : GIT_DEFAULT_TIMEOUT_S);
		return -1;
	}

	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		// Trim trailing whitespace from stderr for a cleaner error message.
		while (stderr_buf.len > 0 &&
		       (stderr_buf.data[stderr_buf.len - 1] == '\n' || stderr_buf.data[stderr_buf.len - 1] == '\r' ||
		        stderr_buf.data[stderr_buf.len - 1] == ' ')) {
			stderr_buf.len--;
		}
		if (stderr_buf.len > 0) {
			set_err(err, err_cap, "git %s failed (status %d): %.*s", argv[1] ? argv[1] : "",
			        WIFEXITED(status) ? WEXITSTATUS(status) : -1, (int)stderr_buf.len, (const char *)stderr_buf.data);
		} else {
			set_err(err, err_cap, "git %s failed (status %d)", argv[1] ? argv[1] : "",
			        WIFEXITED(status) ? WEXITSTATUS(status) : -1);
		}
		hw_buf_free(&stderr_buf);
		return -1;
	}

	hw_buf_free(&stderr_buf);
	return 0;
}

static int parse_ls_remote_sha(const char *out, size_t out_len, const char *branch, char sha_out[HW_GIT_SHA_LEN + 1]) {
	static const char HEX_LOWER[] = "0123456789abcdef";
	char want_ref[256];
	size_t blen = strlen(branch);
	if (git_join_path(want_ref, sizeof(want_ref), "refs/heads/", 11, branch, blen) != 0) return -1;
	size_t want_len = 11 + blen;

	size_t pos = 0;
	while (pos < out_len) {
		const char *line = out + pos;
		const char *nl = memchr(line, '\n', out_len - pos);
		size_t line_len = nl ? (size_t)(nl - line) : (out_len - pos);
		pos += line_len + (nl ? 1u : 0u);
		if (line_len > 0 && line[line_len - 1] == '\r') line_len--;

		// Format: "<40 hex>\trefs/heads/<branch>"
		if (line_len != HW_GIT_SHA_LEN + 1 + want_len) continue;
		if (line[HW_GIT_SHA_LEN] != '\t' && line[HW_GIT_SHA_LEN] != ' ') continue;
		if (memcmp(line + HW_GIT_SHA_LEN + 1, want_ref, want_len) != 0) continue;

		int ok = 1;
		for (size_t i = 0; i < HW_GIT_SHA_LEN; i++) {
			int v = hex_nibble(line[i]);
			if (v < 0) {
				ok = 0;
				break;
			}
			sha_out[i] = HEX_LOWER[v];
		}
		if (ok) {
			sha_out[HW_GIT_SHA_LEN] = '\0';
			return 0;
		}
	}
	return -1;
}

int hw_git_ls_remote(const char *url, const char *branch, uint32_t timeout_s, char sha_out[HW_GIT_SHA_LEN + 1],
                     char *err, size_t err_cap) {
	if (!sha_out) {
		set_err(err, err_cap, "sha_out is NULL");
		return -1;
	}
	if (!hw_git_validate_url(url)) {
		set_err(err, err_cap, "invalid git url");
		return -1;
	}
	if (!hw_git_validate_branch(branch)) {
		set_err(err, err_cap, "invalid git branch");
		return -1;
	}

	char ref_arg[256];
	int rn = snprintf(ref_arg, sizeof(ref_arg), "refs/heads/%s", branch);
	if (rn <= 0 || (size_t)rn >= sizeof(ref_arg)) {
		set_err(err, err_cap, "branch name too long");
		return -1;
	}

	char *argv[] = {
	    exec_arg("git"), exec_arg("ls-remote"), exec_arg("--heads"), exec_arg("--"), exec_arg(url), ref_arg, NULL,
	};

	hw_buf out;
	hw_buf_init(&out);
	if (run_git_cmd(argv, timeout_s, &out, err, err_cap) != 0) {
		hw_buf_free(&out);
		return -1;
	}

	int rc = parse_ls_remote_sha((const char *)out.data, out.len, branch, sha_out);
	hw_buf_free(&out);
	if (rc != 0) {
		set_err(err, err_cap, "branch '%s' not found in ls-remote output", branch);
		return -1;
	}
	return 0;
}

static int validate_build_cmd(const char *cmd) {
	if (!cmd) return 0;
	size_t len = strlen(cmd);
	if (len >= 512) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)cmd[i];
		if ((c < 0x20 && c != '\t') || c == 0x7f) return 0;
	}
	return 1;
}

hw_git_sync *hw_git_sync_new(const hw_git_repo_config *cfg) {
	if (!cfg) return NULL;
	if (!hw_git_validate_url(cfg->url)) return NULL;
	if (!hw_git_validate_branch(cfg->branch)) return NULL;
	if (!hw_git_validate_path(cfg->local_dir)) return NULL;
	if (cfg->manifest_path[0] != '\0' && !hw_git_validate_path(cfg->manifest_path)) return NULL;
	if (cfg->bake_out_dir[0] != '\0' && !hw_git_validate_path(cfg->bake_out_dir)) return NULL;
	if (cfg->env_file[0] != '\0' && !hw_git_validate_path(cfg->env_file)) return NULL;
	if (cfg->build_cmd[0] != '\0' && !validate_build_cmd(cfg->build_cmd)) return NULL;

	hw_git_sync *s = calloc(1, sizeof(*s));
	if (!s) return NULL;
	s->cfg = *cfg;
	if (s->cfg.poll_interval_s == 0) s->cfg.poll_interval_s = GIT_DEFAULT_POLL_S;
	if (s->cfg.cmd_timeout_s == 0) s->cfg.cmd_timeout_s = GIT_DEFAULT_TIMEOUT_S;
	s->wake_fds[0] = -1;
	s->wake_fds[1] = -1;
	pthread_mutex_init(&s->mu, NULL);
	if (s->cfg.bake_out_dir[0] != '\0') {
		(void)hw_bake_ensure_bootstrap(s->cfg.bake_out_dir, NULL, 0);
	}
	return s;
}

void hw_git_sync_free(hw_git_sync *s) {
	if (!s) return;
	hw_git_sync_stop(s);
	pthread_mutex_destroy(&s->mu);
	free(s);
}

static int dir_has_git(const char *local_dir) {
	char git_dir[600];
	if (git_join_path(git_dir, sizeof(git_dir), local_dir, strlen(local_dir), "/.git", 5) != 0) return 0;
	struct stat st;
	return stat(git_dir, &st) == 0;
}

static int dir_is_nonempty(const char *path) {
	DIR *d = opendir(path);
	if (!d) return 0;
	struct dirent *ent;
	int nonempty = 0;
	while ((ent = readdir(d)) != NULL) {
		const char *nm = ent->d_name;
		if (nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0'))) continue;
		nonempty = 1;
		break;
	}
	closedir(d);
	return nonempty;
}

static inline size_t json_skip_ws(const char *s, size_t len, size_t pos) {
	while (pos < len && GIT_WS_LUT[(unsigned char)s[pos]]) pos++;
	return pos;
}

static int json_read_str(const char *s, size_t len, size_t *pos_io, char *out, size_t cap) {
	size_t p = *pos_io;
	if (p >= len || s[p] != '"') return -1;
	p++;
	size_t o = 0;
	while (p < len) {
		char c = s[p++];
		if (c == '"') {
			if (out && cap > 0) out[o] = '\0';
			*pos_io = p;
			return (int)o;
		}
		if (c == '\\' && p < len) {
			c = s[p++];
		}
		if (out && o + 1 < cap) out[o++] = c;
	}
	return -1;
}

// Inspect `<local_dir>/package.json` for a non-empty `"scripts"."build"` entry, Vite/Astro presence,
// and pre-built `.next/BUILD_ID` presence without executing any external process.
static void inspect_package_json(const char *local_dir, int *has_pkg, int *has_build_script, int *has_vite_or_astro,
                                 int *has_prebuilt_next) {
	*has_pkg = 0;
	*has_build_script = 0;
	*has_vite_or_astro = 0;
	*has_prebuilt_next = 0;

	size_t dlen = strlen(local_dir);
	char next_id[640];
	struct stat st;
	if (git_join_path(next_id, sizeof(next_id), local_dir, dlen, "/.next/BUILD_ID", 15) == 0 &&
	    stat(next_id, &st) == 0 && S_ISREG(st.st_mode)) {
		*has_prebuilt_next = 1;
	}

	static const char *const cfg_files[] = {"/vite.config.ts",   "/vite.config.js",  "/vite.config.mjs",
	                                        "/astro.config.mjs", "/astro.config.ts", "/astro.config.js"};
	for (size_t i = 0; i < sizeof(cfg_files) / sizeof(cfg_files[0]); i++) {
		char cp[640];
		if (git_join_path(cp, sizeof(cp), local_dir, dlen, cfg_files[i], strlen(cfg_files[i])) == 0 &&
		    stat(cp, &st) == 0 && S_ISREG(st.st_mode)) {
			*has_vite_or_astro = 1;
			break;
		}
	}

	char pkg_path[640];
	if (git_join_path(pkg_path, sizeof(pkg_path), local_dir, dlen, "/package.json", 13) != 0) return;
	int fd = open(pkg_path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return;

	*has_pkg = 1;
	size_t want = 256 * 1024;
	if (fstat(fd, &st) == 0 && st.st_size >= 0 && (size_t)st.st_size < want) {
		want = (size_t)st.st_size;
	}
	char *buf = malloc(want + 1);
	if (!buf) {
		close(fd);
		return;
	}
	size_t n = 0;
	while (n < want) {
		ssize_t r = read(fd, buf + n, want - n);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		n += (size_t)r;
	}
	close(fd);
	buf[n] = '\0';

	if (strstr(buf, "\"vite\"") != NULL || strstr(buf, "\"astro\"") != NULL) {
		*has_vite_or_astro = 1;
	}

	int depth = 0;
	int in_scripts = 0;
	size_t pos = 0;
	while (pos < n) {
		pos = json_skip_ws(buf, n, pos);
		if (pos >= n) break;
		char c = buf[pos];
		if (c == '{') {
			depth++;
			pos++;
			continue;
		}
		if (c == '}') {
			if (in_scripts && depth == 2) in_scripts = 0;
			if (depth > 0) depth--;
			pos++;
			continue;
		}
		if (c == '"') {
			char tok[64];
			int slen = json_read_str(buf, n, &pos, tok, sizeof(tok));
			if (slen < 0) break;
			size_t after = json_skip_ws(buf, n, pos);
			if (after < n && buf[after] == ':') {
				size_t vpos = json_skip_ws(buf, n, after + 1);
				if (depth == 1 && strcmp(tok, "scripts") == 0 && vpos < n && buf[vpos] == '{') {
					in_scripts = 1;
					depth = 2;
					pos = vpos + 1;
					continue;
				}
				if (in_scripts && depth == 2 && strcmp(tok, "build") == 0 && vpos < n && buf[vpos] == '"') {
					char cmd_val[128];
					int vlen = json_read_str(buf, n, &vpos, cmd_val, sizeof(cmd_val));
					if (vlen > 0) {
						*has_build_script = 1;
						break;
					}
					pos = vpos;
					continue;
				}
			}
			continue;
		}
		pos++;
	}

	free(buf);
}

#define GIT_SYNC_MAX_ENV 64

typedef struct git_sync_sb_env {
	char *items[GIT_SYNC_MAX_ENV + 1];
	size_t count;
} git_sync_sb_env;

static int git_sync_collect_env_cb(const char *key, const char *val, void *ud) {
	git_sync_sb_env *list = ud;
	if (list->count >= GIT_SYNC_MAX_ENV) return -1;
	size_t klen = strlen(key);
	size_t vlen = strlen(val);
	char *entry = malloc(klen + 1 + vlen + 1);
	if (!entry) return -1;
	memcpy(entry, key, klen);
	entry[klen] = '=';
	memcpy(entry + klen + 1, val, vlen + 1);
	list->items[list->count++] = entry;
	list->items[list->count] = NULL;
	return 0;
}

static void git_sync_sb_env_free(git_sync_sb_env *list) {
	for (size_t i = 0; i < list->count; i++) free(list->items[i]);
	list->count = 0;
	list->items[0] = NULL;
}

int hw_git_sync_check(hw_git_sync *s, int force, char *err, size_t err_cap) {
	if (!s) {
		set_err(err, err_cap, "git_sync handle is NULL");
		return HW_GIT_SYNC_ERR;
	}

	pthread_mutex_lock(&s->mu);

	char remote_sha[HW_GIT_SHA_LEN + 1];
	if (hw_git_ls_remote(s->cfg.url, s->cfg.branch, s->cfg.cmd_timeout_s, remote_sha, err, err_cap) != 0) {
		pthread_mutex_unlock(&s->mu);
		return HW_GIT_SYNC_ERR;
	}

	if (!force && s->last_sha[0] != '\0' && strcmp(remote_sha, s->last_sha) == 0) {
		pthread_mutex_unlock(&s->mu);
		return HW_GIT_SYNC_UNCHANGED;
	}

	if (!dir_has_git(s->cfg.local_dir)) {
		if (!dir_is_nonempty(s->cfg.local_dir)) {
			char *clone_argv[] = {
			    exec_arg("git"),
			    exec_arg("clone"),
			    exec_arg("--depth"),
			    exec_arg("1"),
			    exec_arg("--branch"),
			    exec_arg(s->cfg.branch),
			    exec_arg("--"),
			    exec_arg(s->cfg.url),
			    exec_arg(s->cfg.local_dir),
			    NULL,
			};
			if (run_git_cmd(clone_argv, s->cfg.cmd_timeout_s, NULL, err, err_cap) != 0) {
				pthread_mutex_unlock(&s->mu);
				return HW_GIT_SYNC_ERR;
			}
		} else {
			char *init_argv[] = {exec_arg("git"), exec_arg("init"), exec_arg("--"), exec_arg(s->cfg.local_dir), NULL};
			char *rem_argv[] = {exec_arg("git"),    exec_arg("-C"),       exec_arg(s->cfg.local_dir),
			                    exec_arg("remote"), exec_arg("add"),      exec_arg("origin"),
			                    exec_arg("--"),     exec_arg(s->cfg.url), NULL};
			char *fetch_argv[] = {
			    exec_arg("git"),         exec_arg("-C"), exec_arg(s->cfg.local_dir), exec_arg("fetch"),
			    exec_arg("--depth"),     exec_arg("1"),  exec_arg("origin"),         exec_arg("--"),
			    exec_arg(s->cfg.branch), NULL,
			};
			char *reset_argv[] = {
			    exec_arg("git"),
			    exec_arg("-C"),
			    exec_arg(s->cfg.local_dir),
			    exec_arg("reset"),
			    exec_arg("--hard"),
			    exec_arg("FETCH_HEAD"),
			    NULL,
			};
			if (run_git_cmd(init_argv, s->cfg.cmd_timeout_s, NULL, err, err_cap) != 0 ||
			    run_git_cmd(rem_argv, s->cfg.cmd_timeout_s, NULL, err, err_cap) != 0 ||
			    run_git_cmd(fetch_argv, s->cfg.cmd_timeout_s, NULL, err, err_cap) != 0 ||
			    run_git_cmd(reset_argv, s->cfg.cmd_timeout_s, NULL, err, err_cap) != 0) {
				pthread_mutex_unlock(&s->mu);
				return HW_GIT_SYNC_ERR;
			}
		}
	} else {
		char *fetch_argv[] = {
		    exec_arg("git"),         exec_arg("-C"), exec_arg(s->cfg.local_dir), exec_arg("fetch"),
		    exec_arg("--depth"),     exec_arg("1"),  exec_arg("origin"),         exec_arg("--"),
		    exec_arg(s->cfg.branch), NULL,
		};
		if (run_git_cmd(fetch_argv, s->cfg.cmd_timeout_s, NULL, err, err_cap) != 0) {
			pthread_mutex_unlock(&s->mu);
			return HW_GIT_SYNC_ERR;
		}

		char *reset_argv[] = {
		    exec_arg("git"),        exec_arg("-C"), exec_arg(s->cfg.local_dir), exec_arg("reset"), exec_arg("--hard"),
		    exec_arg("FETCH_HEAD"), NULL,
		};
		if (run_git_cmd(reset_argv, s->cfg.cmd_timeout_s, NULL, err, err_cap) != 0) {
			pthread_mutex_unlock(&s->mu);
			return HW_GIT_SYNC_ERR;
		}
	}

	if (s->cfg.manifest_path[0] != '\0') {
		if (hw_bake_run(s->cfg.manifest_path, err, err_cap) != 0) {
			pthread_mutex_unlock(&s->mu);
			return HW_GIT_SYNC_ERR;
		}
	} else {
		char auto_manifest[640];
		int mn = snprintf(auto_manifest, sizeof(auto_manifest), "%s/holywisp-site.toml", s->cfg.local_dir);
		struct stat mst;
		if (mn > 0 && (size_t)mn < sizeof(auto_manifest) && stat(auto_manifest, &mst) == 0 && S_ISREG(mst.st_mode)) {
			if (hw_bake_run(auto_manifest, err, err_cap) != 0) {
				pthread_mutex_unlock(&s->mu);
				return HW_GIT_SYNC_ERR;
			}
		} else {
			int has_pkg = 0, has_build_script = 0, has_vite_or_astro = 0, has_prebuilt_next = 0;
			inspect_package_json(s->cfg.local_dir, &has_pkg, &has_build_script, &has_vite_or_astro, &has_prebuilt_next);
			int explicit_bake = (s->cfg.auto_bake != 0 || s->cfg.build_cmd[0] != '\0' ||
			                     s->cfg.bake_out_dir[0] != '\0');
			int auto_detect_bake = (has_pkg && has_build_script && !(has_prebuilt_next && !has_vite_or_astro));
			if (explicit_bake || auto_detect_bake) {
				char default_bake_out[640];
				const char *out_dir = s->cfg.bake_out_dir;
				if (!out_dir[0]) {
					int bn = snprintf(default_bake_out, sizeof(default_bake_out), "%s/.hw-baked", s->cfg.local_dir);
					if (bn <= 0 || (size_t)bn >= sizeof(default_bake_out)) {
						set_err(err, err_cap, "default bake output path too long");
						pthread_mutex_unlock(&s->mu);
						return HW_GIT_SYNC_ERR;
					}
					out_dir = default_bake_out;
				}
				hw_bake_spec bspec;
				hw_bake_spec_defaults(&bspec);
				bspec.src_dir = s->cfg.local_dir;
				bspec.out_dir = out_dir;
				const char *build_cmd = NULL;
				if (s->cfg.build_cmd[0] != '\0') {
					build_cmd = s->cfg.build_cmd;
				} else if (has_pkg && has_build_script) {
					build_cmd = "npm run build";
				}
				if (build_cmd) {
					git_sync_sb_env sb_env;
					memset(&sb_env, 0, sizeof(sb_env));
					if (s->cfg.env_file[0] != '\0') {
						if (hw_bake_parse_env_file(s->cfg.env_file, git_sync_collect_env_cb, &sb_env, err, err_cap) <
						    0) {
							git_sync_sb_env_free(&sb_env);
							pthread_mutex_unlock(&s->mu);
							return HW_GIT_SYNC_ERR;
						}
					}
					hw_sandbox_opts sb;
					hw_sandbox_opts_defaults(&sb, HW_SANDBOX_BUILDER);
					sb.work_dir = s->cfg.local_dir;
					sb.extra_env = sb_env.count > 0 ? (const char *const *)sb_env.items : NULL;
					sb.limits.timeout_s = s->cfg.cmd_timeout_s;
					char *sb_argv[] = {exec_arg("/bin/sh"), exec_arg("-c"), exec_arg(build_cmd), NULL};
					char sb_err_out[1024];
					hw_sandbox_result sb_res;
					int sb_rc = hw_sandbox_run_cmd(&sb, sb_argv, NULL, 0, sb_err_out, sizeof(sb_err_out), &sb_res, err,
					                               err_cap);
					git_sync_sb_env_free(&sb_env);
					if (sb_rc == HW_SANDBOX_OK) {
						bspec.build_cmd = NULL; // already built inside HW_SANDBOX_BUILDER
					} else if (sb_rc == HW_SANDBOX_UNAVAILABLE) {
						hw_log(HW_LOG_WARN, "git_sync", "sandbox unavailable, running build_cmd directly");
						bspec.build_cmd = build_cmd;
					} else {
						pthread_mutex_unlock(&s->mu);
						return HW_GIT_SYNC_ERR;
					}
				} else {
					bspec.build_cmd = NULL;
				}
				bspec.env_file = s->cfg.env_file[0] != '\0' ? s->cfg.env_file : NULL;
				bspec.ensure_node_modules = has_pkg ? 1 : 0;
				if (hw_bake_site_dir(&bspec, err, err_cap) != 0) {
					pthread_mutex_unlock(&s->mu);
					return HW_GIT_SYNC_ERR;
				}
			}
		}
	}

	memcpy(s->last_sha, remote_sha, HW_GIT_SHA_LEN + 1);
	s->last_sync_ms = hw_now_ms();

	// Snapshot hot-update targets under lock, then invoke outside `s->mu` to avoid lock ordering cycles.
	struct hw_nextjs_app *nextjs = s->nextjs;
	struct hw_dev_hmr *hmr = s->hmr;
	struct hw_asset_cache *asset_cache = s->asset_cache;
	hw_git_sync_update_cb update_cb = s->update_cb;
	void *update_ud = s->update_ud;
	char site_name[64];
	char local_dir[512];
	git_copy_str_trunc(site_name, sizeof(site_name), s->site_name[0] ? s->site_name : "default");
	git_copy_str_trunc(local_dir, sizeof(local_dir), s->cfg.local_dir);
	pthread_mutex_unlock(&s->mu);

	if (asset_cache) {
		hw_asset_cache_purge_site(asset_cache, site_name);
	}
	if (nextjs) {
		char nj_err[256] = "";
		if (hw_nextjs_reload(nextjs, nj_err, sizeof(nj_err)) != 0) {
			hw_log(HW_LOG_WARN, "git_sync: nextjs atomic reload failed for %s: %s", site_name, nj_err);
		}
	}
	if (hmr) {
		(void)hw_hmr_broadcast_reload(hmr, site_name, "ci", remote_sha);
	}
	if (update_cb) {
		update_cb(local_dir, remote_sha, update_ud);
	}
	return HW_GIT_SYNC_UPDATED;
}

int hw_git_sync_webhook(hw_git_sync *s, const void *body, size_t body_len, const char *sig_header, char *err,
                        size_t err_cap) {
	if (!s) {
		set_err(err, err_cap, "git_sync handle is NULL");
		return HW_GIT_SYNC_ERR;
	}
	if (!hw_git_verify_webhook(s->cfg.webhook_secret, body, body_len, sig_header)) {
		set_err(err, err_cap, "invalid webhook signature");
		return HW_GIT_SYNC_ERR;
	}
	return hw_git_sync_check(s, 0, err, err_cap);
}

static void *git_sync_poll_thread(void *arg) {
	hw_git_sync *s = arg;
	void *stack = hw_sys_thread_begin("hw-gitsync");

	while (!atomic_load_explicit(&s->stop, memory_order_acquire)) {
		char err[256] = {0};
		int rc = hw_git_sync_check(s, 0, err, sizeof(err));
		if (rc == HW_GIT_SYNC_UPDATED) {
			char sha[HW_GIT_SHA_LEN + 1];
			hw_git_sync_last_sha(s, sha);
			hw_log(HW_LOG_INFO, "git_sync: updated %s (%s) to %.12s", s->cfg.url, s->cfg.branch, sha);
		} else if (rc == HW_GIT_SYNC_ERR) {
			hw_log(HW_LOG_WARN, "git_sync: sync failed for %s: %s", s->cfg.url, err);
		}

		struct pollfd pfd;
		pfd.fd = s->wake_fds[0];
		pfd.events = POLLIN;
		pfd.revents = 0;
		int wait_ms = (int)HW_MIN((uint64_t)s->cfg.poll_interval_s * 1000ULL, 2147483647ULL);
		int pr = poll(&pfd, 1, wait_ms);
		if (pr > 0 && (pfd.revents & POLLIN)) {
			char drain[64];
			while (read(s->wake_fds[0], drain, sizeof(drain)) > 0) {
			}
		}
	}

	hw_sys_thread_end(stack);
	return NULL;
}

int hw_git_sync_start(hw_git_sync *s) {
	if (!s) return -1;
	if (s->running) return 0;
	if (pipe(s->wake_fds) != 0) return -1;
	hw_set_cloexec(s->wake_fds[0]);
	hw_set_cloexec(s->wake_fds[1]);
	hw_set_nonblock(s->wake_fds[0]);
	hw_set_nonblock(s->wake_fds[1]);

	atomic_store_explicit(&s->stop, 0, memory_order_release);
	if (pthread_create(&s->thread, NULL, git_sync_poll_thread, s) != 0) {
		close(s->wake_fds[0]);
		close(s->wake_fds[1]);
		s->wake_fds[0] = -1;
		s->wake_fds[1] = -1;
		return -1;
	}
	s->running = 1;
	return 0;
}

void hw_git_sync_trigger(hw_git_sync *s) {
	(void)s;
}

void hw_git_sync_stop(hw_git_sync *s) {
	if (!s || !s->running) return;
	atomic_store_explicit(&s->stop, 1, memory_order_release);
	char b = 1;
	if (s->wake_fds[1] >= 0) {
		ssize_t ignored = write(s->wake_fds[1], &b, 1);
		(void)ignored;
	}
	pthread_join(s->thread, NULL);
	s->running = 0;
	if (s->wake_fds[0] >= 0) close(s->wake_fds[0]);
	if (s->wake_fds[1] >= 0) close(s->wake_fds[1]);
	s->wake_fds[0] = -1;
	s->wake_fds[1] = -1;
}

void hw_git_sync_last_sha(hw_git_sync *s, char sha_out[HW_GIT_SHA_LEN + 1]) {
	if (!sha_out) return;
	sha_out[0] = '\0';
	if (!s) return;
	pthread_mutex_lock(&s->mu);
	memcpy(sha_out, s->last_sha, HW_GIT_SHA_LEN + 1);
	pthread_mutex_unlock(&s->mu);
}

void hw_git_sync_attach_hot_update(hw_git_sync *s, struct hw_nextjs_app *nextjs, struct hw_dev_hmr *hmr,
                                   const char *site_name, hw_git_sync_update_cb cb, void *ud) {
	if (!s) return;
	pthread_mutex_lock(&s->mu);
	s->nextjs = nextjs;
	s->hmr = hmr;
	if (site_name && *site_name) {
		git_copy_str_trunc(s->site_name, sizeof(s->site_name), site_name);
	} else {
		s->site_name[0] = '\0';
	}
	s->update_cb = cb;
	s->update_ud = ud;
	pthread_mutex_unlock(&s->mu);
}

void hw_git_sync_attach_asset_cache(hw_git_sync *s, struct hw_asset_cache *cache) {
	if (!s) return;
	pthread_mutex_lock(&s->mu);
	s->asset_cache = cache;
	pthread_mutex_unlock(&s->mu);
}

#else

void hw_git_repo_config_defaults(hw_git_repo_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	snprintf(cfg->branch, sizeof(cfg->branch), "main");
	cfg->poll_interval_s = 60;
	cfg->cmd_timeout_s = 60;
}

int hw_git_validate_url(const char *url) {
	return url && *url ? 1 : 0;
}

int hw_git_validate_branch(const char *branch) {
	return branch && *branch ? 1 : 0;
}

int hw_git_validate_path(const char *path) {
	return path && *path ? 1 : 0;
}

int hw_git_verify_webhook(const char *secret, const void *body, size_t body_len, const char *sig_header) {
	(void)secret;
	(void)body;
	(void)body_len;
	(void)sig_header;
	return 0;
}

int hw_git_ls_remote(const char *url, const char *branch, uint32_t timeout_s, char sha_out[HW_GIT_SHA_LEN + 1],
                     char *err, size_t err_cap) {
	(void)url;
	(void)branch;
	(void)timeout_s;
	if (sha_out) sha_out[0] = '\0';
	if (err && err_cap > 0) snprintf(err, err_cap, "git sync is not supported on this platform");
	return -1;
}

hw_git_sync *hw_git_sync_new(const hw_git_repo_config *cfg) {
	(void)cfg;
	return NULL;
}

void hw_git_sync_free(hw_git_sync *s) {
	(void)s;
}

int hw_git_sync_check(hw_git_sync *s, int force, char *err, size_t err_cap) {
	(void)s;
	(void)force;
	if (err && err_cap > 0) snprintf(err, err_cap, "git sync is not supported on this platform");
	return HW_GIT_SYNC_ERR;
}

int hw_git_sync_webhook(hw_git_sync *s, const void *body, size_t body_len, const char *sig_header, char *err,
                        size_t err_cap) {
	(void)s;
	(void)body;
	(void)body_len;
	(void)sig_header;
	if (err && err_cap > 0) snprintf(err, err_cap, "git sync is not supported on this platform");
	return HW_GIT_SYNC_ERR;
}

int hw_git_sync_start(hw_git_sync *s) {
	(void)s;
	return -1;
}

void hw_git_sync_trigger(hw_git_sync *s) {
	(void)s;
}

void hw_git_sync_stop(hw_git_sync *s) {
	(void)s;
}

void hw_git_sync_last_sha(hw_git_sync *s, char sha_out[HW_GIT_SHA_LEN + 1]) {
	(void)s;
	if (sha_out) sha_out[0] = '\0';
}

void hw_git_sync_attach_hot_update(hw_git_sync *s, struct hw_nextjs_app *nextjs, struct hw_dev_hmr *hmr,
                                   const char *site_name, hw_git_sync_update_cb cb, void *ud) {
	(void)s;
	(void)nextjs;
	(void)hmr;
	(void)site_name;
	(void)cb;
	(void)ud;
}

void hw_git_sync_attach_asset_cache(hw_git_sync *s, struct hw_asset_cache *cache) {
	(void)s;
	(void)cache;
}

#endif
