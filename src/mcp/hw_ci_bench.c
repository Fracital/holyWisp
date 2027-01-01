/*
 * src/mcp/hw_ci_bench.c - Outbound SSH remote runner backend for holyWisp CI (host-bench).
 *
 * Uses no persistent daemon on host-bench (Linger=no), no HTTP callback, and no secrets on the
 * remote host. Each probe and step opens an outbound SSH channel with strict options, streams
 * stdout/stderr straight back into the caller's log sink with line-buffered secret redaction, and
 * classifies exit codes so only SSH transport errors (255) and OOM kills (137) trigger fallback.
 */
#include "holywisp/ci_bench.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

#define BENCH_LINE_BUF_CAP 8192
#define BENCH_CMD_BUF_CAP  8192
#define BENCH_PATH_CAP     512
#define BENCH_TOKEN_TAG    "[REDACTED]"

static pthread_mutex_t g_bench_cache_mu = PTHREAD_MUTEX_INITIALIZER;
static hw_ci_bench_cache g_bench_cache = {0};

static long monotonic_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int is_safe_ident(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		char c = *p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		      c == '.')) {
			return 0;
		}
	}
	return 1;
}

static int is_valid_sha40(const char *s) {
	if (!s || strlen(s) != 40) return 0;
	for (size_t i = 0; i < 40; i++) {
		char c = s[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return 0;
	}
	return 1;
}

static int is_safe_rel_path(const char *s) {
	if (!s || !s[0] || s[0] == '/') return 0;
	const char *p = s;
	while (*p) {
		while (*p == '/') p++;
		if (!*p) break;
		const char *seg = p;
		while (*p && *p != '/') p++;
		size_t len = (size_t)(p - seg);
		if (len == 2 && seg[0] == '.' && seg[1] == '.') return 0;
	}
	return 1;
}

// Append a single-quoted POSIX shell token into out[pos..cap).
static int sh_append_quoted(char *out, size_t cap, size_t *pos, const char *val) {
	if (!val) return -1;
	size_t o = *pos;
	if (o + 3 >= cap) return -1;
	out[o++] = '\'';
	for (const char *p = val; *p; p++) {
		if (*p == '\'') {
			if (o + 5 >= cap) return -1;
			memcpy(out + o, "'\\''", 4);
			o += 4;
		} else {
			if (o + 2 >= cap) return -1;
			out[o++] = *p;
		}
	}
	if (o + 2 >= cap) return -1;
	out[o++] = '\'';
	out[o] = '\0';
	*pos = o;
	return 0;
}

static int sh_append_raw(char *out, size_t cap, size_t *pos, const char *s) {
	size_t sl = strlen(s);
	if (*pos + sl + 1 >= cap) return -1;
	memcpy(out + *pos, s, sl);
	*pos += sl;
	out[*pos] = '\0';
	return 0;
}

const char *hw_ci_bench_state_name(hw_ci_bench_state state) {
	switch (state) {
	case HW_BENCH_OK:
		return "ok";
	case HW_BENCH_BUSY:
		return "busy";
	case HW_BENCH_DOWN:
		return "down";
	default:
		return "unknown";
	}
}

const char *hw_ci_bench_disposition_name(hw_ci_bench_disposition disp) {
	switch (disp) {
	case HW_BENCH_DISP_COMPLETED:
		return "completed";
	case HW_BENCH_DISP_TRANSPORT_FAILURE:
		return "transport_failure";
	case HW_BENCH_DISP_OOM_KILLED:
		return "oom_killed";
	case HW_BENCH_DISP_UNREACHABLE:
		return "bench_unreachable";
	default:
		return "unknown";
	}
}

hw_ci_bench_state hw_ci_bench_classify(int reachable, double load1, double mem_current_gib, double disk_free_gib,
                                       double *mem_avail_out, char *reason_out, size_t reason_cap) {
	if (mem_avail_out) *mem_avail_out = 0.0;
	if (!reachable) {
		if (reason_out && reason_cap > 0) snprintf(reason_out, reason_cap, "unreachable");
		return HW_BENCH_DOWN;
	}
	double headroom = HW_CI_BENCH_MEM_HIGH_GIB - mem_current_gib;
	if (headroom < 0.0) headroom = 0.0;
	if (mem_avail_out) *mem_avail_out = headroom;

	if (load1 > HW_CI_BENCH_LOAD1_MAX) {
		if (reason_out && reason_cap > 0) {
			snprintf(reason_out, reason_cap, "load1=%.2f>%.1f", load1, HW_CI_BENCH_LOAD1_MAX);
		}
		return HW_BENCH_BUSY;
	}
	if (headroom < HW_CI_BENCH_MEM_MIN_HEADROOM_GIB) {
		if (reason_out && reason_cap > 0) {
			snprintf(reason_out, reason_cap, "mem_headroom=%.2fGiB<%.1fGiB", headroom,
			         HW_CI_BENCH_MEM_MIN_HEADROOM_GIB);
		}
		return HW_BENCH_BUSY;
	}
	if (disk_free_gib < HW_CI_BENCH_DISK_MIN_GIB) {
		if (reason_out && reason_cap > 0) {
			snprintf(reason_out, reason_cap, "disk_free=%.1fGiB<%.1fGiB", disk_free_gib, HW_CI_BENCH_DISK_MIN_GIB);
		}
		return HW_BENCH_BUSY;
	}
	if (reason_out && reason_cap > 0) snprintf(reason_out, reason_cap, "ok");
	return HW_BENCH_OK;
}

hw_ci_bench_state hw_ci_bench_classify_ssh_timeout(int timed_out, int authenticated, long latency_ms, int exit_code,
                                                   char *reason_out, size_t reason_cap) {
	if (timed_out && authenticated) {
		if (reason_out && reason_cap > 0) {
			snprintf(reason_out, reason_cap, "bench congested: auth ok, no output after %ldms", latency_ms);
		}
		return HW_BENCH_BUSY;
	}
	if (timed_out) {
		if (reason_out && reason_cap > 0) {
			snprintf(reason_out, reason_cap, "connect/auth timeout after %ldms", latency_ms);
		}
		return HW_BENCH_DOWN;
	}
	if (reason_out && reason_cap > 0) {
		snprintf(reason_out, reason_cap, "ssh exit %d", exit_code);
	}
	return HW_BENCH_DOWN;
}

hw_ci_bench_exit_kind hw_ci_bench_classify_exit(int exit_code) {
	if (exit_code == 0) return HW_BENCH_EXIT_OK;
	if (exit_code == 255) return HW_BENCH_EXIT_TRANSPORT;
	if (exit_code == 137) return HW_BENCH_EXIT_OOM;
	return HW_BENCH_EXIT_FAILURE;
}

int hw_ci_bench_should_defer(hw_ci_bench_state bench_state, int devbox_saturated) {
	return (bench_state == HW_BENCH_BUSY && devbox_saturated) ? 1 : 0;
}

static size_t replace_all_exact(char *buf, size_t len, size_t cap, const char *needle) {
	if (!needle || !needle[0]) return len;
	size_t nlen = strlen(needle);
	size_t tag_len = sizeof(BENCH_TOKEN_TAG) - 1;
	size_t i = 0;
	while (i + nlen <= len) {
		if (memcmp(buf + i, needle, nlen) != 0) {
			i++;
			continue;
		}
		if (tag_len <= nlen) {
			memcpy(buf + i, BENCH_TOKEN_TAG, tag_len);
			size_t tail = len - (i + nlen);
			memmove(buf + i + tag_len, buf + i + nlen, tail);
			len -= (nlen - tag_len);
			i += tag_len;
		} else {
			size_t grow = tag_len - nlen;
			if (len + grow + 1 >= cap) {
				// Buffer cannot fit the full replacement tag; mask in place with asterisks.
				memset(buf + i, '*', nlen);
				i += nlen;
			} else {
				memmove(buf + i + tag_len, buf + i + nlen, len - (i + nlen));
				memcpy(buf + i, BENCH_TOKEN_TAG, tag_len);
				len += grow;
				i += tag_len;
			}
		}
	}
	buf[len] = '\0';
	return len;
}

static int is_token_char(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

static size_t redact_prefix_tokens(char *buf, size_t len, const char *prefix) {
	size_t plen = strlen(prefix);
	size_t i = 0;
	while (i + plen <= len) {
		if (memcmp(buf + i, prefix, plen) == 0) {
			size_t j = i + plen;
			while (j < len && is_token_char(buf[j])) j++;
			if (j - i >= plen + 8) {
				memset(buf + i, '*', j - i);
			}
			i = j;
		} else {
			i++;
		}
	}
	return len;
}

size_t hw_ci_bench_redact_buf(const char *src, size_t src_len, char *dst, size_t dst_cap, const char *webhook_secret,
                              const char *api_token) {
	static const char *const prefixes[] = {"ghp_", "gho_", "ghu_", "ghs_", "ghr_", "github_pat_"};
	if (!dst || dst_cap == 0) return 0;
	size_t len = src_len < dst_cap - 1 ? src_len : dst_cap - 1;
	if (src && len > 0) memcpy(dst, src, len);
	dst[len] = '\0';
	len = replace_all_exact(dst, len, dst_cap, webhook_secret);
	len = replace_all_exact(dst, len, dst_cap, api_token);
	for (size_t p = 0; p < sizeof(prefixes) / sizeof(prefixes[0]); p++) {
		len = redact_prefix_tokens(dst, len, prefixes[p]);
	}
	dst[len] = '\0';
	return len;
}

void hw_ci_bench_redact_in_place(char *buf, const char *webhook_secret, const char *api_token) {
	static const char *const prefixes[] = {"ghp_", "gho_", "ghu_", "ghs_", "ghr_", "github_pat_"};
	if (!buf) return;
	size_t len = strlen(buf);
	size_t cap = len + 1;
	len = replace_all_exact(buf, len, cap, webhook_secret);
	len = replace_all_exact(buf, len, cap, api_token);
	for (size_t p = 0; p < sizeof(prefixes) / sizeof(prefixes[0]); p++) {
		redact_prefix_tokens(buf, len, prefixes[p]);
	}
}

int hw_ci_bench_build_ssh_probe_argv(const char *host, const char *remote_cmd, const char *argv_out[24]) {
	if (!host || !host[0] || !remote_cmd || !argv_out) return -1;
	int i = 0;
	argv_out[i++] = "ssh";
	argv_out[i++] = "-o";
	argv_out[i++] = "BatchMode=yes";
	argv_out[i++] = "-o";
	argv_out[i++] = "LogLevel=VERBOSE";
	argv_out[i++] = "-o";
	argv_out[i++] = "ConnectTimeout=2";
	argv_out[i++] = "-o";
	argv_out[i++] = "ConnectionAttempts=1";
	argv_out[i++] = "-o";
	argv_out[i++] = "ControlMaster=no";
	argv_out[i++] = "-o";
	argv_out[i++] = "ControlPath=none";
	argv_out[i++] = "-o";
	argv_out[i++] = "ClearAllForwardings=yes";
	argv_out[i++] = "-o";
	argv_out[i++] = "ForwardAgent=no";
	argv_out[i++] = "-o";
	argv_out[i++] = "ServerAliveInterval=5";
	argv_out[i++] = "-o";
	argv_out[i++] = "ServerAliveCountMax=1";
	argv_out[i++] = host;
	argv_out[i++] = remote_cmd;
	argv_out[i] = NULL;
	return i;
}

int hw_ci_bench_build_ssh_job_argv(const char *host, const char *remote_cmd, const char *argv_out[24]) {
	if (!host || !host[0] || !remote_cmd || !argv_out) return -1;
	int i = 0;
	argv_out[i++] = "ssh";
	argv_out[i++] = "-o";
	argv_out[i++] = "BatchMode=yes";
	argv_out[i++] = "-o";
	argv_out[i++] = "ConnectTimeout=5";
	argv_out[i++] = "-o";
	argv_out[i++] = "ConnectionAttempts=1";
	argv_out[i++] = "-o";
	argv_out[i++] = "ControlMaster=no";
	argv_out[i++] = "-o";
	argv_out[i++] = "ControlPath=none";
	argv_out[i++] = "-o";
	argv_out[i++] = "ClearAllForwardings=yes";
	argv_out[i++] = "-o";
	argv_out[i++] = "ForwardAgent=no";
	argv_out[i++] = "-o";
	argv_out[i++] = "ServerAliveInterval=15";
	argv_out[i++] = "-o";
	argv_out[i++] = "ServerAliveCountMax=2";
	argv_out[i++] = host;
	argv_out[i++] = remote_cmd;
	argv_out[i] = NULL;
	return i;
}

// Run argv with a hard wall-clock timeout (<= 0 disables timeout). Captures merged stdout/stderr.
// Returns child exit status, 255 on spawn/timeout/signal transport failure.
static int exec_capture_timeout(const char *const argv[], const char *const envp[], int timeout_ms, char *out,
                                size_t out_cap, long *dur_ms_out) {
	long t0 = monotonic_ms();
	int pfd[2];
	if (pipe(pfd) != 0) return 255;

	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return 255;
	}
	if (pid == 0) {
		close(pfd[0]);
		dup2(pfd[1], STDOUT_FILENO);
		dup2(pfd[1], STDERR_FILENO);
		close(pfd[1]);
		if (envp) {
			execve("/usr/bin/ssh", (char *const *)(uintptr_t)argv, (char *const *)(uintptr_t)envp);
			_exit(255); // Do not fall back to execvp with unscrubbed parent environ.
		}
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		_exit(255);
	}

	close(pfd[1]);
	int flags = fcntl(pfd[0], F_GETFL, 0);
	if (flags >= 0) fcntl(pfd[0], F_SETFL, flags | O_NONBLOCK);

	size_t used = 0;
	int timed_out = 0;
	long deadline = (timeout_ms > 0) ? (t0 + timeout_ms) : 0;
	for (;;) {
		int wait_ms = -1;
		if (timeout_ms > 0) {
			long now = monotonic_ms();
			if (now >= deadline) {
				timed_out = 1;
				break;
			}
			wait_ms = (int)(deadline - now);
		}
		struct pollfd p = {.fd = pfd[0], .events = POLLIN};
		int pr = poll(&p, 1, wait_ms);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (pr == 0) {
			timed_out = 1;
			break;
		}
		char chunk[1024];
		ssize_t r = read(pfd[0], chunk, sizeof(chunk));
		if (r > 0) {
			if (out && out_cap > 0 && used + 1 < out_cap) {
				size_t copy = (size_t)r;
				if (copy > out_cap - 1 - used) copy = out_cap - 1 - used;
				memcpy(out + used, chunk, copy);
				used += copy;
			}
			continue;
		}
		if (r == 0) break;
		if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) break;
	}
	if (out && out_cap > 0) out[used] = '\0';
	close(pfd[0]);
	if (timed_out) {
		kill(pid, SIGKILL);
	}
	int st = 0;
	waitpid(pid, &st, 0);
	if (dur_ms_out) *dur_ms_out = monotonic_ms() - t0;
	if (timed_out) return 255;
	if (WIFEXITED(st)) return WEXITSTATUS(st);
	if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
	return 255;
}

static int parse_probe_line(const char *buf, double *load1_out, double *mem_cur_gib_out, double *disk_free_gib_out,
                            double *cpu_psi_out, double *mem_psi_out, uint64_t *nr_throttled_out) {
	double load1 = -1.0;
	long long mem_bytes = -1;
	long long disk_kb = -1;
	double cpu_psi = 0.0, mem_psi = 0.0;
	unsigned long long nr_thr = 0;
	const char *lp = strstr(buf, "LOAD=");
	const char *mp = strstr(buf, "MEMCUR=");
	const char *dp = strstr(buf, "DISKFREE_KB=");
	if (!lp || !mp || !dp) return -1;
	if (sscanf(lp, "LOAD=%lf", &load1) != 1) return -1;
	if (sscanf(mp, "MEMCUR=%lld", &mem_bytes) != 1) return -1;
	if (sscanf(dp, "DISKFREE_KB=%lld", &disk_kb) != 1) return -1;
	const char *cp = strstr(buf, "PSICPU=");
	if (cp) (void)sscanf(cp, "PSICPU=%lf", &cpu_psi);
	const char *mpsi = strstr(buf, "PSIMEM=");
	if (mpsi) (void)sscanf(mpsi, "PSIMEM=%lf", &mem_psi);
	const char *tp = strstr(buf, "THR=");
	if (tp) (void)sscanf(tp, "THR=%llu", &nr_thr);
	if (load1 < 0.0 || disk_kb < 0) return -1;
	*load1_out = load1;
	if (mem_bytes < 0) return -1;
	*mem_cur_gib_out = (double)mem_bytes / (1024.0 * 1024.0 * 1024.0);
	*disk_free_gib_out = (double)disk_kb / (1024.0 * 1024.0);
	if (cpu_psi_out) *cpu_psi_out = cpu_psi;
	if (mem_psi_out) *mem_psi_out = mem_psi;
	if (nr_throttled_out) *nr_throttled_out = (uint64_t)nr_thr;
	return 0;
}

// Run probe argv with stdout and stderr on separate pipes and a hard wall-clock timeout.
// Keeps auth diagnostics (stderr) separate from probe metrics (stdout) in a single SSH fork.
static int exec_probe_split_timeout(const char *const argv[], const char *const envp[], int timeout_ms, char *out,
                                    size_t out_cap, char *err, size_t err_cap, int *timed_out_out, long *dur_ms_out) {
	long t0 = monotonic_ms();
	int ofd[2], efd[2];
	if (timed_out_out) *timed_out_out = 0;
	if (pipe(ofd) != 0) return 255;
	if (pipe(efd) != 0) {
		close(ofd[0]);
		close(ofd[1]);
		return 255;
	}

	pid_t pid = fork();
	if (pid < 0) {
		close(ofd[0]);
		close(ofd[1]);
		close(efd[0]);
		close(efd[1]);
		return 255;
	}
	if (pid == 0) {
		close(ofd[0]);
		close(efd[0]);
		dup2(ofd[1], STDOUT_FILENO);
		dup2(efd[1], STDERR_FILENO);
		close(ofd[1]);
		close(efd[1]);
		if (envp) {
			execve("/usr/bin/ssh", (char *const *)(uintptr_t)argv, (char *const *)(uintptr_t)envp);
			_exit(255); // Do not fall back to execvp with unscrubbed parent environ.
		}
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		_exit(255);
	}

	close(ofd[1]);
	close(efd[1]);
	int oflags = fcntl(ofd[0], F_GETFL, 0);
	if (oflags >= 0) fcntl(ofd[0], F_SETFL, oflags | O_NONBLOCK);
	int eflags = fcntl(efd[0], F_GETFL, 0);
	if (eflags >= 0) fcntl(efd[0], F_SETFL, eflags | O_NONBLOCK);

	size_t oused = 0, eused = 0;
	int oopen = 1, eopen = 1, timed_out = 0;
	long deadline = (timeout_ms > 0) ? (t0 + timeout_ms) : 0;
	while (oopen || eopen) {
		int wait_ms = -1;
		if (timeout_ms > 0) {
			long now = monotonic_ms();
			if (now >= deadline) {
				timed_out = 1;
				break;
			}
			wait_ms = (int)(deadline - now);
		}
		struct pollfd pfds[2] = {
		    {.fd = oopen ? ofd[0] : -1, .events = POLLIN},
		    {.fd = eopen ? efd[0] : -1, .events = POLLIN},
		};
		int pr = poll(pfds, 2, wait_ms);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (pr == 0) {
			timed_out = 1;
			break;
		}
		char chunk[1024];
		if (oopen && (pfds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
			ssize_t r = read(ofd[0], chunk, sizeof(chunk));
			if (r > 0) {
				if (out && out_cap > 0 && oused + 1 < out_cap) {
					size_t copy = (size_t)r;
					if (copy > out_cap - 1 - oused) copy = out_cap - 1 - oused;
					memcpy(out + oused, chunk, copy);
					oused += copy;
				}
			} else if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
				oopen = 0;
			}
		}
		if (eopen && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
			ssize_t r = read(efd[0], chunk, sizeof(chunk));
			if (r > 0) {
				if (err && err_cap > 0 && eused + 1 < err_cap) {
					size_t copy = (size_t)r;
					if (copy > err_cap - 1 - eused) copy = err_cap - 1 - eused;
					memcpy(err + eused, chunk, copy);
					eused += copy;
				}
			} else if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
				eopen = 0;
			}
		}
	}
	if (out && out_cap > 0) out[oused] = '\0';
	if (err && err_cap > 0) err[eused] = '\0';
	close(ofd[0]);
	close(efd[0]);
	if (timed_out) {
		kill(pid, SIGKILL);
	}
	int st = 0;
	waitpid(pid, &st, 0);
	if (timed_out_out) *timed_out_out = timed_out;
	if (dur_ms_out) *dur_ms_out = monotonic_ms() - t0;
	if (timed_out) return 255;
	if (WIFEXITED(st)) return WEXITSTATUS(st);
	if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
	return 255;
}

static void bench_fill_ssh_env(const char *env_out[4], char home_buf[512]) {
	const char *home = getenv("HOME");
	snprintf(home_buf, 512, "HOME=%s", (home && home[0]) ? home : "/home/dev");
	env_out[0] = "PATH=/usr/local/bin:/usr/bin:/bin";
	env_out[1] = home_buf;
	env_out[2] = "SSH_AUTH_SOCK=";
	env_out[3] = NULL;
}

static const char *bench_disabled_reason(void) {
	const char *dis = getenv("HW_CI_BENCH_DISABLED");
	if (dis && (strcmp(dis, "1") == 0 || strcasecmp(dis, "true") == 0 || strcasecmp(dis, "yes") == 0)) {
		return "disabled via HW_CI_BENCH_DISABLED";
	}
	const char *home = getenv("HOME");
	if (!home || !home[0]) return "HOME unset; skipping ssh probe";
	char ssh_dir[512];
	int n = snprintf(ssh_dir, sizeof(ssh_dir), "%s/.ssh", home);
	struct stat st;
	if (n <= 0 || (size_t)n >= sizeof(ssh_dir) || stat(ssh_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
		return "no ~/.ssh directory; skipping ssh probe";
	}
	return NULL;
}

static void probe_exec_ssh(const char *host, int64_t now_s, hw_ci_bench_probe_result *out) {
	memset(out, 0, sizeof(*out));
	out->checked_at = now_s;
	out->state = HW_BENCH_DOWN;

	const char *dis = bench_disabled_reason();
	if (dis) {
		snprintf(out->reason, sizeof(out->reason), "%s", dis);
		return;
	}

	static const char probe_cmd[] =
	    "read l1 _ < /proc/loadavg; "
	    "CG=/sys/fs/cgroup/user.slice/user-$(id -u).slice; "
	    "mc=$(cat $CG/memory.current 2>/dev/null || echo -1); "
	    "if [ \"$mc\" = \"-1\" ]; then "
	    "mc=$(awk '/MemTotal/{t=$2}/MemAvailable/{a=$2}END{if(t>0)printf \"%d\",(t-a)*1024;else print -1}' "
	    "/proc/meminfo); "
	    "fi; "
	    "psic=$(awk '/^some/{for(i=1;i<=NF;i++)if($i~/^avg10=/){sub(/^avg10=/,\"\",$i);print $i}}' "
	    "$CG/cpu.pressure /proc/pressure/cpu 2>/dev/null | head -1); "
	    "psim=$(awk '/^some/{for(i=1;i<=NF;i++)if($i~/^avg10=/){sub(/^avg10=/,\"\",$i);print $i}}' "
	    "$CG/memory.pressure /proc/pressure/memory 2>/dev/null | head -1); "
	    "thr=$(awk '/^nr_throttled/{print $2}' $CG/cpu.stat 2>/dev/null | head -1); "
	    "dfk=$(df -Pk /home | awk 'NR==2{print $4}'); "
	    "echo \"LOAD=$l1 MEMCUR=$mc DISKFREE_KB=$dfk PSICPU=${psic:-0} PSIMEM=${psim:-0} THR=${thr:-0}\"";

	const char *argv[24];
	if (hw_ci_bench_build_ssh_probe_argv(host, probe_cmd, argv) < 0) {
		snprintf(out->reason, sizeof(out->reason), "bad probe host");
		return;
	}
	const char *ssh_env[4];
	char home_buf[512];
	bench_fill_ssh_env(ssh_env, home_buf);
	char buf[512] = "";
	char err_buf[2048] = "";
	int timed_out = 0;
	long lat_ms = 0;
	int rc = exec_probe_split_timeout(argv, ssh_env, HW_CI_BENCH_PROBE_TIMEOUT_MS, buf, sizeof(buf), err_buf,
	                                  sizeof(err_buf), &timed_out, &lat_ms);
	out->latency_ms = lat_ms;
	if (rc != 0 || timed_out) {
		int authed = (strstr(err_buf, "Authenticated to ") != NULL) ||
		             (strstr(err_buf, "Entering interactive session") != NULL);
		out->state = hw_ci_bench_classify_ssh_timeout(timed_out, authed, lat_ms, rc, out->reason, sizeof(out->reason));
		return;
	}
	double load1 = 0.0, mem_cur_gib = 0.0, disk_free_gib = 0.0, cpu_psi = 0.0, mem_psi = 0.0;
	uint64_t nr_thr = 0;
	if (parse_probe_line(buf, &load1, &mem_cur_gib, &disk_free_gib, &cpu_psi, &mem_psi, &nr_thr) != 0) {
		out->state = HW_BENCH_DOWN;
		snprintf(out->reason, sizeof(out->reason), "malformed probe output");
		return;
	}
	out->load1 = load1;
	out->cpu_psi_avg10 = cpu_psi;
	out->mem_psi_avg10 = mem_psi;
	out->nr_throttled = nr_thr;
	out->mem_current_gib = mem_cur_gib;
	out->disk_free_gib = disk_free_gib;
	out->state = hw_ci_bench_classify(1, load1, mem_cur_gib, disk_free_gib, &out->mem_available_gib, out->reason,
	                                  sizeof(out->reason));
	if (out->state == HW_BENCH_OK) {
		if (cpu_psi > HW_CI_BENCH_PSI_CPU_MAX) {
			out->state = HW_BENCH_BUSY;
			snprintf(out->reason, sizeof(out->reason), "psi_cpu_avg10=%.1f>%.1f", cpu_psi, HW_CI_BENCH_PSI_CPU_MAX);
		} else if (mem_psi > HW_CI_BENCH_PSI_MEM_MAX) {
			out->state = HW_BENCH_BUSY;
			snprintf(out->reason, sizeof(out->reason), "psi_mem_avg10=%.1f>%.1f", mem_psi, HW_CI_BENCH_PSI_MEM_MAX);
		}
	}
}

int hw_ci_bench_probe_cached(hw_ci_bench_cache *cache, const char *host, int64_t now_s, int ttl_s, int force_refresh,
                             hw_ci_bench_probe_result *out) {
	if (!out) return -1;
	if (ttl_s <= 0) ttl_s = HW_CI_BENCH_PROBE_TTL_S;
	if (cache && !force_refresh && cache->valid && now_s >= cache->last.checked_at &&
	    (now_s - cache->last.checked_at) < ttl_s) {
		*out = cache->last;
		out->from_cache = 1;
		return 0;
	}
	probe_exec_ssh((host && host[0]) ? host : HW_CI_BENCH_HOST, now_s, out);
	out->from_cache = 0;
	if (cache) {
		cache->last = *out;
		cache->valid = 1;
	}
	return 0;
}

hw_ci_bench_probe_result hw_ci_bench_probe(int force_refresh) {
	hw_ci_bench_probe_result res;
	int64_t now_s = (int64_t)time(NULL);
	pthread_mutex_lock(&g_bench_cache_mu);
	(void)hw_ci_bench_probe_cached(&g_bench_cache, HW_CI_BENCH_HOST, now_s, HW_CI_BENCH_PROBE_TTL_S, force_refresh,
	                               &res);
	pthread_mutex_unlock(&g_bench_cache_mu);
	return res;
}

void hw_ci_bench_cache_invalidate(hw_ci_bench_cache *cache) {
	if (cache) {
		cache->valid = 0;
		return;
	}
	pthread_mutex_lock(&g_bench_cache_mu);
	g_bench_cache.valid = 0;
	pthread_mutex_unlock(&g_bench_cache_mu);
}

int hw_ci_bench_cache_dir(const char *host, const char *repo_slug, char *out, size_t out_cap) {
	if (!out || out_cap == 0 || !is_safe_ident(repo_slug)) return -1;
	const char *runner = (host && host[0]) ? host : HW_CI_BENCH_HOST;
	if (!is_safe_ident(runner)) return -1;
	int n = snprintf(out, out_cap, "%s/%s/%s", HW_CI_BENCH_CACHE_DIR, runner, repo_slug);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

static void sanitize_unit_part(const char *src, char *out, size_t cap) {
	if (!out || cap == 0) return;
	size_t o = 0;
	for (const char *p = src ? src : "step"; *p && o + 1 < cap; p++) {
		char c = *p;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
			out[o++] = c;
		} else {
			out[o++] = '_';
		}
	}
	if (o == 0 && cap > 1) {
		out[o++] = 's';
	}
	out[o] = '\0';
}

int hw_ci_bench_format_step_cmd(const hw_ci_bench_run_spec *spec, const hw_ci_bench_step *step, char *out,
                                size_t out_cap) {
	if (!spec || !step || !step->argv || !step->argv[0] || !out || out_cap == 0) return -1;
	if (!is_safe_ident(spec->run_id) || !is_safe_ident(spec->repo_slug) || !is_valid_sha40(spec->commit_sha)) {
		return -1;
	}
	int max_jobs = spec->max_jobs > 0 ? spec->max_jobs : HW_CI_BENCH_MAX_JOBS;
	int mem_high_mb = spec->memory_high_mb > 0 ? spec->memory_high_mb : HW_CI_BENCH_MEM_HIGH_MB;
	int mem_max_mb = spec->memory_max_mb > 0 ? spec->memory_max_mb : HW_CI_BENCH_MEM_MAX_MB;
	int cpu_quota = spec->cpu_quota_pct > 0 ? spec->cpu_quota_pct : HW_CI_BENCH_CPU_QUOTA_PCT;
	int nice_lvl = spec->nice_level >= 0 ? spec->nice_level : HW_CI_BENCH_NICE;

	char remote_repo[BENCH_PATH_CAP], remote_wt[BENCH_PATH_CAP], remote_cache[BENCH_PATH_CAP];
	char step_cwd[BENCH_PATH_CAP * 2];
	snprintf(remote_repo, sizeof(remote_repo), "%s/%s.git", HW_CI_BENCH_REPOS_DIR, spec->repo_slug);
	snprintf(remote_wt, sizeof(remote_wt), "%s/%s", HW_CI_BENCH_WORK_DIR, spec->run_id);
	if (hw_ci_bench_cache_dir(spec->host, spec->repo_slug, remote_cache, sizeof(remote_cache)) != 0) return -1;
	if (step->cwd_rel && step->cwd_rel[0]) {
		if (!is_safe_rel_path(step->cwd_rel)) return -1;
		int cw = snprintf(step_cwd, sizeof(step_cwd), "%s/%s", remote_wt, step->cwd_rel);
		if (cw < 0 || (size_t)cw >= sizeof(step_cwd)) return -1;
	} else {
		snprintf(step_cwd, sizeof(step_cwd), "%s", remote_wt);
	}

	out[0] = '\0';
	size_t pos = 0;
	if (sh_append_raw(out, out_cap, &pos, "set -e; ") != 0) return -1;
	if (sh_append_raw(out, out_cap, &pos, "[ -f /home/dev/ci-bench/env.sh ] && . /home/dev/ci-bench/env.sh; ") != 0) {
		return -1;
	}
	char remote_npm_cache[BENCH_PATH_CAP + 8];
	snprintf(remote_npm_cache, sizeof(remote_npm_cache), "%s/npm", remote_cache);
	if (sh_append_raw(out, out_cap, &pos, "mkdir -p ") != 0 ||
	    sh_append_quoted(out, out_cap, &pos, remote_cache) != 0 || sh_append_raw(out, out_cap, &pos, " ") != 0 ||
	    sh_append_quoted(out, out_cap, &pos, remote_npm_cache) != 0 || sh_append_raw(out, out_cap, &pos, " ") != 0 ||
	    sh_append_quoted(out, out_cap, &pos, HW_CI_BENCH_CCACHE_DIR) != 0 ||
	    sh_append_raw(out, out_cap, &pos, "; ") != 0) {
		return -1;
	}
	if (sh_append_raw(out, out_cap, &pos, "[ -d ") != 0 || sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
	    sh_append_raw(out, out_cap, &pos, " ] || git --git-dir=") != 0 ||
	    sh_append_quoted(out, out_cap, &pos, remote_repo) != 0 ||
	    sh_append_raw(out, out_cap, &pos, " worktree add --detach ") != 0 ||
	    sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 || sh_append_raw(out, out_cap, &pos, " ") != 0 ||
	    sh_append_quoted(out, out_cap, &pos, spec->commit_sha) != 0 ||
	    sh_append_raw(out, out_cap, &pos, " >/dev/null; ") != 0) {
		return -1;
	}
	if (strcmp(spec->repo_slug, "krunk") == 0) {
		if (sh_append_raw(out, out_cap, &pos, "if [ -d " HW_CI_BENCH_ASSETS_KRUNK_DIR " ]; then ") != 0 ||
		    sh_append_raw(out, out_cap, &pos, "mkdir -p ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
		    sh_append_raw(out, out_cap, &pos, "/assets/models ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
		    sh_append_raw(out, out_cap, &pos, "/assets/textures ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
		    sh_append_raw(out, out_cap, &pos, "/assets/user-assets; ") != 0 ||
		    sh_append_raw(out, out_cap, &pos, "[ -e ") != 0 || sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
		    sh_append_raw(out, out_cap, &pos,
		                  "/assets/models/melee ] || ln -s " HW_CI_BENCH_ASSETS_KRUNK_DIR "/models/melee ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
		    sh_append_raw(out, out_cap, &pos, "/assets/models/melee 2>/dev/null || true; ") != 0 ||
		    sh_append_raw(out, out_cap, &pos, "[ -e ") != 0 || sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
		    sh_append_raw(out, out_cap, &pos,
		                  "/assets/textures/melee ] || ln -s " HW_CI_BENCH_ASSETS_KRUNK_DIR "/textures/melee ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
		    sh_append_raw(out, out_cap, &pos, "/assets/textures/melee 2>/dev/null || true; ") != 0 ||
		    sh_append_raw(out, out_cap, &pos, "[ -e ") != 0 || sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
		    sh_append_raw(out, out_cap, &pos,
		                  "/assets/user-assets/46802 ] || ln -s " HW_CI_BENCH_ASSETS_KRUNK_DIR
		                  "/user-assets/46802 ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
		    sh_append_raw(out, out_cap, &pos, "/assets/user-assets/46802 2>/dev/null || true; fi; ") != 0) {
			return -1;
		}
	}
	if (sh_append_raw(out, out_cap, &pos, "cd ") != 0 || sh_append_quoted(out, out_cap, &pos, step_cwd) != 0 ||
	    sh_append_raw(out, out_cap, &pos, "; ") != 0) {
		return -1;
	}

	// Export caller env entries first so bench-specific cache paths below cannot be overwritten
	// by devbox-local values (for example npm_config_cache=/var/tmp/holywisp-ci/cache/...).
	if (spec->envp) {
		for (size_t i = 0; spec->envp[i]; i++) {
			if (sh_append_raw(out, out_cap, &pos, "export ") != 0 ||
			    sh_append_quoted(out, out_cap, &pos, spec->envp[i]) != 0 ||
			    sh_append_raw(out, out_cap, &pos, "; ") != 0) {
				return -1;
			}
		}
	}
	char num_buf[256];
	snprintf(num_buf, sizeof(num_buf),
	         "export CI=true HOLYWISP_CI=1 CCACHE_NOHASHDIR=1 MAKEFLAGS='-j%d' CCACHE_DIR=", max_jobs);
	if (sh_append_raw(out, out_cap, &pos, num_buf) != 0 ||
	    sh_append_quoted(out, out_cap, &pos, HW_CI_BENCH_CCACHE_DIR) != 0 ||
	    sh_append_raw(out, out_cap, &pos, " CCACHE_BASEDIR=") != 0 ||
	    sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
	    sh_append_raw(out, out_cap, &pos, " npm_config_cache=") != 0 ||
	    sh_append_quoted(out, out_cap, &pos, remote_npm_cache) != 0 || sh_append_raw(out, out_cap, &pos, "; ") != 0) {
		return -1;
	}

	// systemd-run --user --scope enforces MemoryHigh/MemoryMax/CPUQuota without Linger=yes.
	// Give each step a deterministic unit name so hw_ci_bench_cancel() can stop the entire cgroup.
	char unit_step[64];
	sanitize_unit_part(step->name, unit_step, sizeof(unit_step));
	char unit_name[192];
	snprintf(unit_name, sizeof(unit_name), "hw-ci-%s-%s", spec->run_id, unit_step);
	char scope_buf[512];
	int sn = snprintf(
	    scope_buf, sizeof(scope_buf),
	    "systemd-run --user --scope --quiet --unit=%s -p MemoryHigh=%dM -p MemoryMax=%dM -p CPUQuota=%d%% -- "
	    "nice -n %d ",
	    unit_name, mem_high_mb, mem_max_mb, cpu_quota, nice_lvl);
	if (sn <= 0 || (size_t)sn >= sizeof(scope_buf)) return -1;
	if (sh_append_raw(out, out_cap, &pos, scope_buf) != 0) return -1;

	if (spec->use_bwrap) {
		if (sh_append_raw(out, out_cap, &pos,
		                  "/usr/bin/bwrap --ro-bind / / --dev /dev --proc /proc --tmpfs /tmp --bind ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 || sh_append_raw(out, out_cap, &pos, " ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, remote_wt) != 0 ||
		    sh_append_raw(out, out_cap, &pos, " --bind ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, remote_cache) != 0 || sh_append_raw(out, out_cap, &pos, " ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, remote_cache) != 0 ||
		    sh_append_raw(out, out_cap, &pos, " --bind " HW_CI_BENCH_CCACHE_DIR " " HW_CI_BENCH_CCACHE_DIR) != 0) {
			return -1;
		}
		for (size_t i = 0; i < spec->bind_count; i++) {
			if (!spec->binds[i].src || !spec->binds[i].dst) continue;
			const char *flag = spec->binds[i].read_only ? " --ro-bind " : " --bind ";
			if (sh_append_raw(out, out_cap, &pos, flag) != 0 ||
			    sh_append_quoted(out, out_cap, &pos, spec->binds[i].src) != 0 ||
			    sh_append_raw(out, out_cap, &pos, " ") != 0 ||
			    sh_append_quoted(out, out_cap, &pos, spec->binds[i].dst) != 0) {
				return -1;
			}
		}
		if (sh_append_raw(out, out_cap, &pos, " --unshare-pid --die-with-parent --chdir ") != 0 ||
		    sh_append_quoted(out, out_cap, &pos, step_cwd) != 0 || sh_append_raw(out, out_cap, &pos, " -- ") != 0) {
			return -1;
		}
	}

	for (size_t i = 0; step->argv[i]; i++) {
		if (i > 0 && sh_append_raw(out, out_cap, &pos, " ") != 0) return -1;
		if (sh_append_quoted(out, out_cap, &pos, step->argv[i]) != 0) return -1;
	}
	return 0;
}

static size_t bench_stream_emit_len(const char *buf, size_t len) {
	const size_t min_keep = 512;
	if (len <= min_keep) return len;
	size_t cut = len - min_keep;
	// Back up past any contiguous token chars so secrets never split across flushes.
	while (cut > 0 && is_token_char(buf[cut - 1])) cut--;
	if (cut == 0) return len - min_keep;
	return cut;
}

static void emit_redacted_line(const hw_ci_bench_run_spec *spec, const char *step_name, const char *line, size_t len) {
	if (!spec->log_fn || len == 0) return;
	char redacted[BENCH_LINE_BUF_CAP];
	size_t rlen = hw_ci_bench_redact_buf(line, len, redacted, sizeof(redacted), spec->webhook_secret, spec->api_token);
	spec->log_fn(spec->log_ctx, step_name, redacted, rlen);
}

// Spawn argv and stream merged stdout/stderr line-by-line into spec->log_fn with secret redaction.
static int exec_stream_step(const hw_ci_bench_run_spec *spec, const char *step_name, const char *const argv[],
                            const char *const envp[], long *dur_ms_out) {
	long t0 = monotonic_ms();
	int pfd[2];
	if (pipe(pfd) != 0) return 255;

	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return 255;
	}
	if (pid == 0) {
		setpgid(0, 0);
		close(pfd[0]);
		dup2(pfd[1], STDOUT_FILENO);
		dup2(pfd[1], STDERR_FILENO);
		close(pfd[1]);
		if (envp) {
			execve("/usr/bin/ssh", (char *const *)(uintptr_t)argv, (char *const *)(uintptr_t)envp);
			_exit(255); // Do not fall back to execvp with unscrubbed parent environ.
		}
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		_exit(255);
	}

	if (spec->pgid_fn) spec->pgid_fn(spec->pgid_ctx, (int)pid);
	close(pfd[1]);
	char line_buf[BENCH_LINE_BUF_CAP];
	size_t line_used = 0;
	char read_buf[2048];
	for (;;) {
		ssize_t r = read(pfd[0], read_buf, sizeof(read_buf));
		if (r < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (r == 0) break;
		for (ssize_t i = 0; i < r; i++) {
			line_buf[line_used++] = read_buf[i];
			if (read_buf[i] == '\n') {
				emit_redacted_line(spec, step_name, line_buf, line_used);
				line_used = 0;
			} else if (line_used + 1 >= sizeof(line_buf)) {
				size_t emit_len = bench_stream_emit_len(line_buf, line_used);
				emit_redacted_line(spec, step_name, line_buf, emit_len);
				size_t rem = line_used - emit_len;
				if (rem > 0) memmove(line_buf, line_buf + emit_len, rem);
				line_used = rem;
			}
		}
	}
	if (line_used > 0) emit_redacted_line(spec, step_name, line_buf, line_used);
	close(pfd[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	if (spec->pgid_fn) spec->pgid_fn(spec->pgid_ctx, 0);
	if (dur_ms_out) *dur_ms_out = monotonic_ms() - t0;
	if (WIFEXITED(st)) return WEXITSTATUS(st);
	if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
	return 255;
}

static int stage_remote_repo(const hw_ci_bench_run_spec *spec, const char *host, const char *const ssh_env[]) {
	if (!is_safe_ident(spec->repo_slug) || !is_safe_ident(spec->run_id) || !is_valid_sha40(spec->commit_sha)) {
		return 255;
	}
	char remote_repo[BENCH_PATH_CAP], init_cmd[2048];
	int rr = snprintf(remote_repo, sizeof(remote_repo), "%s/%s.git", HW_CI_BENCH_REPOS_DIR, spec->repo_slug);
	if (rr < 0 || (size_t)rr >= sizeof(remote_repo)) return 255;
	int ic = snprintf(init_cmd, sizeof(init_cmd),
	                  "mkdir -p %s %s %s %s && ([ -d '%s' ] || git init --bare --quiet '%s')", HW_CI_BENCH_REPOS_DIR,
	                  HW_CI_BENCH_WORK_DIR, HW_CI_BENCH_CACHE_DIR, HW_CI_BENCH_CCACHE_DIR, remote_repo, remote_repo);
	if (ic < 0 || (size_t)ic >= sizeof(init_cmd)) return 255;
	const char *init_argv[24];
	if (hw_ci_bench_build_ssh_job_argv(host, init_cmd, init_argv) < 0) return 255;
	int rc = exec_capture_timeout(init_argv, ssh_env, 15000, NULL, 0, NULL);
	if (rc != 0) return rc;

	char push_url[BENCH_PATH_CAP + 64], refspec[160];
	snprintf(push_url, sizeof(push_url), "ssh://%s%s", host, remote_repo);
	snprintf(refspec, sizeof(refspec), "%s:refs/heads/ci-%s", spec->commit_sha, spec->run_id);
	const char *push_argv[] = {"git", "-C", spec->repo_path, "push", "--quiet", "--force", push_url, refspec, NULL};
	return exec_capture_timeout(push_argv, NULL, 60000, NULL, 0, NULL);
}

static void cleanup_remote_worktree(const hw_ci_bench_run_spec *spec, const char *host, const char *const ssh_env[]) {
	if (!is_safe_ident(spec->repo_slug) || !is_safe_ident(spec->run_id)) return;
	char remote_repo[BENCH_PATH_CAP], remote_wt[BENCH_PATH_CAP], clean_cmd[3072];
	int rr = snprintf(remote_repo, sizeof(remote_repo), "%s/%s.git", HW_CI_BENCH_REPOS_DIR, spec->repo_slug);
	int rw = snprintf(remote_wt, sizeof(remote_wt), "%s/%s", HW_CI_BENCH_WORK_DIR, spec->run_id);
	if (rr < 0 || (size_t)rr >= sizeof(remote_repo) || rw < 0 || (size_t)rw >= sizeof(remote_wt)) return;
	int cc = snprintf(clean_cmd, sizeof(clean_cmd),
	                  "git --git-dir='%s' worktree remove --force '%s' >/dev/null 2>&1 || rm -rf '%s'; "
	                  "git --git-dir='%s' update-ref -d 'refs/heads/ci-%s' >/dev/null 2>&1 || true",
	                  remote_repo, remote_wt, remote_wt, remote_repo, spec->run_id);
	if (cc < 0 || (size_t)cc >= sizeof(clean_cmd)) return;
	const char *argv[24];
	if (hw_ci_bench_build_ssh_probe_argv(host, clean_cmd, argv) < 0) return;
	int rc = exec_capture_timeout(argv, ssh_env, HW_CI_BENCH_PROBE_TIMEOUT_MS, NULL, 0, NULL);
	if (rc != 0 && spec->log_fn) {
		char msg[512];
		int n = snprintf(msg, sizeof(msg),
		                 "[holywisp-ci] WARN: host-bench worktree cleanup failed on %s for %s (exit %d)\n", host,
		                 spec->run_id, rc);
		if (n > 0) spec->log_fn(spec->log_ctx, "cleanup", msg, (size_t)n < sizeof(msg) ? (size_t)n : sizeof(msg) - 1);
	}
}

int hw_ci_bench_cancel(const char *host, const char *run_id) {
	if (!is_safe_ident(run_id)) return -1;
	if (bench_disabled_reason() != NULL) return -1;
	const char *target = (host && host[0]) ? host : HW_CI_BENCH_HOST;
	const char *ssh_env[4];
	char home_buf[512];
	bench_fill_ssh_env(ssh_env, home_buf);
	char cmd[512];
	int n = snprintf(cmd, sizeof(cmd), "systemctl --user stop 'hw-ci-%s-*.scope' 'hw-ci-%s.scope' 2>/dev/null || true",
	                 run_id, run_id);
	if (n <= 0 || (size_t)n >= sizeof(cmd)) return -1;
	const char *argv[24];
	if (hw_ci_bench_build_ssh_probe_argv(target, cmd, argv) < 0) return -1;
	int rc = exec_capture_timeout(argv, ssh_env, HW_CI_BENCH_PROBE_TIMEOUT_MS, NULL, 0, NULL);
	return (rc == 0) ? 0 : -1;
}

int hw_ci_bench_run(const hw_ci_bench_run_spec *spec, hw_ci_bench_run_result *out) {
	if (!spec || !out || !spec->run_id || !spec->repo_slug || !spec->commit_sha || !spec->repo_path) return -1;
	long t_start = monotonic_ms();
	const char *host = (spec->host && spec->host[0]) ? spec->host : HW_CI_BENCH_HOST;
	const char *ssh_env[4];
	char home_buf[512];
	bench_fill_ssh_env(ssh_env, home_buf);

	out->disposition = HW_BENCH_DISP_UNREACHABLE;
	out->failed_step_index = -1;
	out->step_count = spec->step_count;
	out->total_duration_ms = 0;
	out->summary[0] = '\0';
	for (size_t i = 0; out->steps && i < out->steps_cap && i < spec->step_count; i++) {
		memset(&out->steps[i], 0, sizeof(out->steps[i]));
		if (spec->steps[i].name) snprintf(out->steps[i].name, sizeof(out->steps[i].name), "%s", spec->steps[i].name);
		out->steps[i].status = HW_BENCH_STEP_SKIPPED;
	}

	const char *dis = bench_disabled_reason();
	if (dis) {
		snprintf(out->summary, sizeof(out->summary), "bench unavailable: %s", dis);
		return -1;
	}

	int stage_rc = stage_remote_repo(spec, host, ssh_env);
	if (stage_rc != 0) {
		out->disposition = (stage_rc == 255) ? HW_BENCH_DISP_UNREACHABLE : HW_BENCH_DISP_TRANSPORT_FAILURE;
		out->total_duration_ms = monotonic_ms() - t_start;
		snprintf(out->summary, sizeof(out->summary), "stage failed on %s (exit %d)", host, stage_rc);
		return -1;
	}

	char cmd_buf[BENCH_CMD_BUF_CAP];
	int failed = 0;
	out->disposition = HW_BENCH_DISP_COMPLETED;
	for (size_t i = 0; i < spec->step_count; i++) {
		const hw_ci_bench_step *step = &spec->steps[i];
		hw_ci_bench_step_result *sr = (out->steps && i < out->steps_cap) ? &out->steps[i] : NULL;
		if (failed) {
			if (sr) sr->status = HW_BENCH_STEP_SKIPPED;
			continue;
		}
		if (hw_ci_bench_format_step_cmd(spec, step, cmd_buf, sizeof(cmd_buf)) != 0) {
			if (sr) {
				sr->status = HW_BENCH_STEP_FAILED;
				sr->exit_code = -1;
			}
			out->failed_step_index = (int)i;
			snprintf(out->summary, sizeof(out->summary), "step '%s' command build failed",
			         step->name ? step->name : "?");
			failed = 1;
			break;
		}
		const char *ssh_argv[24];
		if (hw_ci_bench_build_ssh_job_argv(host, cmd_buf, ssh_argv) < 0) {
			if (sr) {
				sr->status = HW_BENCH_STEP_FAILED;
				sr->exit_code = -1;
			}
			out->disposition = HW_BENCH_DISP_TRANSPORT_FAILURE;
			out->failed_step_index = (int)i;
			break;
		}
		long sdur = 0;
		int rc = exec_stream_step(spec, step->name ? step->name : "step", ssh_argv, ssh_env, &sdur);
		if (sr) {
			sr->exit_code = rc;
			sr->duration_ms = sdur;
		}
		hw_ci_bench_exit_kind ek = hw_ci_bench_classify_exit(rc);
		if (ek == HW_BENCH_EXIT_TRANSPORT) {
			if (sr) sr->status = HW_BENCH_STEP_FAILED;
			out->disposition = HW_BENCH_DISP_TRANSPORT_FAILURE;
			out->failed_step_index = (int)i;
			snprintf(out->summary, sizeof(out->summary), "step '%s' lost SSH transport (exit 255)",
			         step->name ? step->name : "?");
			hw_ci_bench_cache_invalidate(NULL);
			break;
		}
		if (ek == HW_BENCH_EXIT_OOM && spec->fallback_on_oom) {
			if (sr) sr->status = HW_BENCH_STEP_FAILED;
			out->disposition = HW_BENCH_DISP_OOM_KILLED;
			out->failed_step_index = (int)i;
			snprintf(out->summary, sizeof(out->summary), "step '%s' OOM-killed (exit 137)",
			         step->name ? step->name : "?");
			break;
		}
		if (rc == 0) {
			if (sr) sr->status = HW_BENCH_STEP_OK;
		} else {
			if (sr) sr->status = HW_BENCH_STEP_FAILED;
			out->failed_step_index = (int)i;
			snprintf(out->summary, sizeof(out->summary), "step '%s' exited %d", step->name ? step->name : "?", rc);
			failed = 1;
		}
	}

	cleanup_remote_worktree(spec, host, ssh_env);
	out->total_duration_ms = monotonic_ms() - t_start;
	if (out->disposition == HW_BENCH_DISP_COMPLETED) {
		if (!failed)
			snprintf(out->summary, sizeof(out->summary), "completed on %s in %ldms", host, out->total_duration_ms);
		return 0;
	}
	return -1;
}
