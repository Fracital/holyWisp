/*
 * server/worktree_watch.c - Lightweight cross-container worktree & deployment monitor.
 *
 * Uses Linux kernel inotify for local worktrees and same-host Proxmox LXC bind-mounts (zero idle
 * CPU, zero FUSE overhead, automatic recursive watch skipping heavy vendor/object dirs), plus a
 * multiplexed SSH (ControlMaster) fingerprint + delta sync path for cross-host containers.
 */
#include "worktree_watch.h"

#include "holywisp/log.h"

#include "dev_hmr.h"
#include "nextjs.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#ifdef __linux__
#include <sys/inotify.h>
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define HW_WATCH_MAX_WDS 512

typedef struct hw_watch_entry {
	hw_watch_target_cfg cfg;
	struct hw_nextjs_app *nextjs;
	struct hw_dev_hmr *hmr;
	hw_watch_change_cb cb;
	void *ud;

	uint64_t rev;
	uint64_t last_fingerprint;
	uint64_t last_poll_ms;
	uint64_t pending_since_ms; // non-zero when debouncing local inotify burst
	char last_remote_fp[128];

#ifdef __linux__
	int wds[HW_WATCH_MAX_WDS];
	int wd_count;
#endif
} hw_watch_entry;

struct hw_worktree_watch {
	pthread_mutex_t mu;
	hw_watch_entry entries[HW_WATCH_MAX_TARGETS];
	int count;
	_Atomic int count_atomic;

	int inotify_fd;
	int wake_pipe[2];
	pthread_t thr;
	int started;
	_Atomic int stopping;
};

static inline void copy_str_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strnlen(src, cap - 1);
	if (n > 0) memcpy(dst, src, n);
	dst[n] = '\0';
}

static inline size_t fmt_rev_str(char out[32], uint64_t rev) {
	char tmp[24];
	size_t n = 0;
	do {
		tmp[n++] = (char)('0' + (rev % 10u));
		rev /= 10u;
	} while (rev > 0);
	out[0] = 'r';
	for (size_t i = 0; i < n; i++) out[1 + i] = tmp[n - 1 - i];
	out[1 + n] = '\0';
	return 1 + n;
}

static inline int join_path(char *dst, size_t cap, const char *dir, size_t dlen, const char *name, size_t nlen) {
	if (dlen + 1 + nlen >= cap) return -1;
	memcpy(dst, dir, dlen);
	dst[dlen] = '/';
	memcpy(dst + dlen + 1, name, nlen);
	dst[dlen + 1 + nlen] = '\0';
	return 0;
}

static const uint8_t WATCH_HOST_LUT[256] = {
    ['-'] = 1, ['.'] = 1, ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
    ['8'] = 1, ['9'] = 1, [':'] = 1, ['@'] = 1, ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1,
    ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1, ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1,
    ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1, ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
    ['_'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1,
    ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1,
    ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

static const uint8_t WATCH_PATH_BAD_LUT[256] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    ['"'] = 1, ['$'] = 1, ['&'] = 1, ['\''] = 1, ['('] = 1, [')'] = 1, ['*'] = 1, [';'] = 1, ['<'] = 1,
    ['>'] = 1, ['?'] = 1, ['\\'] = 1, ['`'] = 1, ['{'] = 1, ['|'] = 1, ['}'] = 1, ['~'] = 1, [0x7f] = 1,
};

static uint64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

void hw_watch_target_cfg_defaults(hw_watch_target_cfg *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->kind = HW_WATCH_LOCAL;
	cfg->debounce_ms = 150;
	cfg->interval_ms = 3000;
}

int hw_watch_validate_host(const char *host) {
	if (!host || !*host || host[0] == '-') return 0;
	for (size_t i = 0;; i++) {
		unsigned char c = (unsigned char)host[i];
		if (c == '\0') return i < 256;
		if (i >= 255 || !WATCH_HOST_LUT[c]) return 0;
	}
}

int hw_watch_validate_path(const char *path) {
	if (!path || path[0] != '/') return 0;
	for (size_t i = 1;; i++) {
		unsigned char c = (unsigned char)path[i];
		if (c == '\0') {
			if (i >= 3 && path[i - 3] == '/' && path[i - 2] == '.' && path[i - 1] == '.') return 0;
			return i < 512;
		}
		if (i >= 511 || WATCH_PATH_BAD_LUT[c]) return 0;
		if (c == '/' && i >= 3 && path[i - 3] == '/' && path[i - 2] == '.' && path[i - 1] == '.') return 0;
	}
}

int hw_watch_parse_spec(const char *spec, hw_watch_target_cfg *out) {
	if (!spec || !*spec || !out) return -1;
	hw_watch_target_cfg_defaults(out);

	if (strncmp(spec, "ssh://", 6) == 0) {
		const char *p = spec + 6;
		const char *slash = strchr(p, '/');
		if (!slash || slash == p) return -1;

		char hostport[256];
		size_t hlen = (size_t)(slash - p);
		if (hlen >= sizeof(hostport)) return -1;
		memcpy(hostport, p, hlen);
		hostport[hlen] = '\0';

		// Optional :port at end of hostport (only when not IPv6 bracketed).
		char *colon = strrchr(hostport, ':');
		if (colon && strchr(hostport, '[') == NULL) {
			char *endp = NULL;
			long port = strtol(colon + 1, &endp, 10);
			if (!endp || *endp != '\0' || port <= 0 || port > 65535) return -1;
			out->ssh_port = (uint16_t)port;
			*colon = '\0';
		}

		if (!hw_watch_validate_host(hostport) || !hw_watch_validate_path(slash)) return -1;
		out->kind = HW_WATCH_SSH;
		copy_str_trunc(out->ssh_host, sizeof(out->ssh_host), hostport);
		copy_str_trunc(out->source, sizeof(out->source), slash);
		return 0;
	}

	if (!hw_watch_validate_path(spec)) return -1;
	out->kind = HW_WATCH_LOCAL;
	copy_str_trunc(out->source, sizeof(out->source), spec);
	return 0;
}

// Skip heavy build/dependency directories so inotify never wastes watch descriptors or CPU.
static int should_skip_dir_name(const char *name) {
	if (!name || !*name) return 1;
	switch (name[0]) {
	case '.':
		if (name[1] == '\0') return 1;
		if (name[1] == '.' && name[2] == '\0') return 1;
		if (strcmp(name + 1, "turbo") == 0 || strcmp(name + 1, "cache") == 0) return 1;
		return 0;
	case 'b':
		return strcmp(name + 1, "uild") == 0;
	case 'n':
		return strcmp(name + 1, "ode_modules") == 0;
	case 'o':
		return strcmp(name + 1, "bjects") == 0;
	case 't':
		return strcmp(name + 1, "arget") == 0;
	default:
		return 0;
	}
}

// Compute a fast FNV-1a metadata fingerprint over key files/dirs (mtime + size + inode).
static uint64_t fnv_mix(uint64_t h, uint64_t v) {
	h ^= v;
	return h * 1099511628211ULL;
}

static uint64_t stat_fingerprint_rec(const char *path, int depth, uint64_t h) {
	if (depth > 4) return h;
	struct stat st;
	if (lstat(path, &st) != 0) return h;
	h = fnv_mix(h, (uint64_t)st.st_ino);
	h = fnv_mix(h, (uint64_t)st.st_mtime);
	h = fnv_mix(h, (uint64_t)st.st_size);
#ifdef __linux__
	h = fnv_mix(h, (uint64_t)st.st_mtim.tv_nsec);
#endif
	if (!S_ISDIR(st.st_mode)) return h;

	DIR *d = opendir(path);
	if (!d) return h;
	size_t dlen = strlen(path);
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		const char *nm = de->d_name;
		if (should_skip_dir_name(nm)) continue;
		// For .git, only watch HEAD and refs/ so packfile churn doesn't spam reloads.
		if (nm[0] == '.' && strcmp(nm, ".git") == 0) {
			char ghead[PATH_MAX];
			if (join_path(ghead, sizeof(ghead), path, dlen, ".git/HEAD", 9) == 0) {
				h = stat_fingerprint_rec(ghead, depth + 1, h);
			}
			continue;
		}
		char child[PATH_MAX];
		if (join_path(child, sizeof(child), path, dlen, nm, strlen(nm)) == 0) {
			h = stat_fingerprint_rec(child, depth + 1, h);
		}
	}
	closedir(d);
	return h;
}

#ifdef __linux__
static void inotify_add_tree(hw_worktree_watch *w, hw_watch_entry *e, const char *dir, int depth) {
	if (w->inotify_fd < 0 || depth > 5 || e->wd_count >= HW_WATCH_MAX_WDS) return;
	uint32_t mask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_ATTRIB | IN_MODIFY;
	int wd = inotify_add_watch(w->inotify_fd, dir, mask);
	if (wd >= 0) {
		int dup = 0;
		for (int i = 0; i < e->wd_count; i++) {
			if (e->wds[i] == wd) {
				dup = 1;
				break;
			}
		}
		if (!dup && e->wd_count < HW_WATCH_MAX_WDS) e->wds[e->wd_count++] = wd;
	}
	DIR *d = opendir(dir);
	if (!d) return;
	size_t dlen = strlen(dir);
	struct dirent *de;
	while ((de = readdir(d)) != NULL && e->wd_count < HW_WATCH_MAX_WDS) {
		const char *nm = de->d_name;
		if (should_skip_dir_name(nm)) continue;
		if (nm[0] == '.' && strcmp(nm, ".git") == 0) continue;
		unsigned char dt = de->d_type;
		if (dt != DT_DIR && dt != DT_UNKNOWN) continue;
		char child[PATH_MAX];
		if (join_path(child, sizeof(child), dir, dlen, nm, strlen(nm)) != 0) continue;
		if (dt == DT_DIR) {
			inotify_add_tree(w, e, child, depth + 1);
		} else {
			struct stat st;
			if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
				inotify_add_tree(w, e, child, depth + 1);
			}
		}
	}
	closedir(d);
}
#endif

// Run a child command directly via fork/execvp (no shell!) and capture up to `out_cap - 1` stdout bytes.
static int run_exec_capture(char *const argv[], char *out, size_t out_cap) {
	int pfd[2] = {-1, -1};
	if (out && out_cap > 0) {
		if (pipe(pfd) != 0) return -1;
		(void)fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
		(void)fcntl(pfd[1], F_SETFD, FD_CLOEXEC);
	}
	pid_t pid = fork();
	if (pid < 0) {
		if (pfd[0] >= 0) close(pfd[0]);
		if (pfd[1] >= 0) close(pfd[1]);
		return -1;
	}
	if (pid == 0) {
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (pfd[1] < 0) dup2(devnull, STDOUT_FILENO);
			close(devnull);
		}
		if (pfd[1] >= 0) {
			dup2(pfd[1], STDOUT_FILENO);
			close(pfd[0]);
			close(pfd[1]);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	if (pfd[1] >= 0) close(pfd[1]);
	size_t off = 0;
	if (pfd[0] >= 0) {
		while (off + 1 < out_cap) {
			ssize_t r = read(pfd[0], out + off, out_cap - 1 - off);
			if (r < 0 && errno == EINTR) continue;
			if (r <= 0) break;
			off += (size_t)r;
		}
		out[off] = '\0';
		close(pfd[0]);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
}

// Poll remote container fingerprint over multiplexed SSH and delta-sync if changed.
static int check_ssh_entry(hw_watch_entry *e) {
	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%u", e->cfg.ssh_port ? e->cfg.ssh_port : 22u);

	// Lightweight remote fingerprint: stat mtime/inode of source + .next/BUILD_ID + current symlink.
	char remote_cmd[2200];
	snprintf(remote_cmd, sizeof(remote_cmd),
	         "stat -c '%%Y:%%i:%%s' -- '%s' '%s/.next/BUILD_ID' '%s/current' '%s/index.html' 2>/dev/null || true",
	         e->cfg.source, e->cfg.source, e->cfg.source, e->cfg.source);

	char *ssh_argv[] = {(char *)"ssh",
	                    (char *)"-o",
	                    (char *)"BatchMode=yes",
	                    (char *)"-o",
	                    (char *)"ConnectTimeout=5",
	                    (char *)"-o",
	                    (char *)"ControlMaster=auto",
	                    (char *)"-o",
	                    (char *)"ControlPersist=60",
	                    (char *)"-o",
	                    (char *)"ControlPath=/tmp/hw-mux-%r@%h:%p",
	                    (char *)"-p",
	                    port_str,
	                    (char *)"--",
	                    e->cfg.ssh_host,
	                    remote_cmd,
	                    NULL};

	char fp[128] = "";
	if (run_exec_capture(ssh_argv, fp, sizeof(fp)) != 0) return 0;
	if (!fp[0] || strcmp(fp, e->last_remote_fp) == 0) return 0;

	// Remote changed: pull delta into local_dest if configured.
	if (e->cfg.local_dest[0]) {
		char src_spec[800];
		char dst_spec[600];
		char ssh_rsh[256];
		snprintf(src_spec, sizeof(src_spec), "%s:%s/", e->cfg.ssh_host, e->cfg.source);
		snprintf(dst_spec, sizeof(dst_spec), "%s/", e->cfg.local_dest);
		snprintf(ssh_rsh, sizeof(ssh_rsh),
		         "ssh -o BatchMode=yes -o ConnectTimeout=5 -o ControlMaster=auto -o ControlPersist=60 "
		         "-o ControlPath=/tmp/hw-mux-%%r@%%h:%%p -p %s",
		         port_str);
		char *rsync_argv[] = {(char *)"rsync", (char *)"-azs", (char *)"--delete", (char *)"-e", ssh_rsh,
		                      (char *)"--",    src_spec,       dst_spec,           NULL};
		if (run_exec_capture(rsync_argv, NULL, 0) != 0) {
			HW_WARN("watch", "rsync pull failed for %s (%s)", e->cfg.name, src_spec);
			return 0;
		}
	}
	snprintf(e->last_remote_fp, sizeof(e->last_remote_fp), "%s", fp);
	return 1;
}

static uint64_t root_lstat_fp(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return 0;
	uint64_t h = 14695981039346656037ULL;
	h = fnv_mix(h, (uint64_t)st.st_ino);
	h = fnv_mix(h, (uint64_t)st.st_mtime);
	h = fnv_mix(h, (uint64_t)st.st_size);
#ifdef __linux__
	h = fnv_mix(h, (uint64_t)st.st_mtim.tv_nsec);
#endif
	return h;
}

hw_worktree_watch *hw_worktree_watch_new(void) {
	hw_worktree_watch *w = calloc(1, sizeof(*w));
	if (!w) return NULL;
	pthread_mutex_init(&w->mu, NULL);
	w->inotify_fd = -1;
	w->wake_pipe[0] = -1;
	w->wake_pipe[1] = -1;
#ifdef __linux__
	w->inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
#endif
	if (pipe(w->wake_pipe) == 0) {
		(void)fcntl(w->wake_pipe[0], F_SETFL, O_NONBLOCK);
		(void)fcntl(w->wake_pipe[1], F_SETFL, O_NONBLOCK);
		(void)fcntl(w->wake_pipe[0], F_SETFD, FD_CLOEXEC);
		(void)fcntl(w->wake_pipe[1], F_SETFD, FD_CLOEXEC);
	}
	atomic_init(&w->stopping, 0);
	return w;
}

void hw_worktree_watch_free(hw_worktree_watch *w) {
	if (!w) return;
	hw_worktree_watch_stop(w);
	if (w->inotify_fd >= 0) close(w->inotify_fd);
	if (w->wake_pipe[0] >= 0) close(w->wake_pipe[0]);
	if (w->wake_pipe[1] >= 0) close(w->wake_pipe[1]);
	pthread_mutex_destroy(&w->mu);
	free(w);
}

int hw_worktree_watch_add(hw_worktree_watch *w, const hw_watch_target_cfg *cfg, struct hw_nextjs_app *nextjs,
                          struct hw_dev_hmr *hmr, hw_watch_change_cb cb, void *ud) {
	if (!w || !cfg || !cfg->source[0]) return -1;
	if (!hw_watch_validate_path(cfg->source)) return -1;
	if (cfg->kind == HW_WATCH_SSH && !hw_watch_validate_host(cfg->ssh_host)) return -1;
	if (cfg->local_dest[0] && !hw_watch_validate_path(cfg->local_dest)) return -1;

	pthread_mutex_lock(&w->mu);
	if (w->count >= HW_WATCH_MAX_TARGETS) {
		pthread_mutex_unlock(&w->mu);
		return -1;
	}
	int idx = w->count++;
	hw_watch_entry *e = &w->entries[idx];
	memset(e, 0, sizeof(*e));
	e->cfg = *cfg;
	if (!e->cfg.name[0]) snprintf(e->cfg.name, sizeof(e->cfg.name), "worktree_%d", idx);
	if (e->cfg.debounce_ms == 0) e->cfg.debounce_ms = 150;
	if (e->cfg.interval_ms == 0) e->cfg.interval_ms = 3000;
	e->nextjs = nextjs;
	e->hmr = hmr;
	e->cb = cb;
	e->ud = ud;
	e->last_poll_ms = now_ms();

	if (e->cfg.kind == HW_WATCH_LOCAL) {
		e->last_fingerprint = (w->inotify_fd >= 0) ? root_lstat_fp(e->cfg.source)
		                                           : stat_fingerprint_rec(e->cfg.source, 0, 14695981039346656037ULL);
#ifdef __linux__
		inotify_add_tree(w, e, e->cfg.source, 0);
#endif
	}
	atomic_store_explicit(&w->count_atomic, w->count, memory_order_release);
	pthread_mutex_unlock(&w->mu);
	return idx;
}

typedef struct watch_dispatch_item {
	char name[64];
	char active_path[512];
	uint64_t rev;
	struct hw_nextjs_app *nextjs;
	struct hw_dev_hmr *hmr;
	hw_watch_change_cb cb;
	void *ud;
} watch_dispatch_item;

int hw_worktree_watch_poll_once(hw_worktree_watch *w) {
	if (!w || atomic_load_explicit(&w->count_atomic, memory_order_acquire) == 0) return 0;
	int changed_total = 0;
	uint64_t now = now_ms();

	watch_dispatch_item to_dispatch[HW_WATCH_MAX_TARGETS];
	int dispatch_n = 0;

	int ssh_indices[HW_WATCH_MAX_TARGETS];
	hw_watch_entry ssh_copies[HW_WATCH_MAX_TARGETS];
	int ssh_n = 0;

	pthread_mutex_lock(&w->mu);
#ifdef __linux__
	// Drain any pending kernel inotify events, prune IN_IGNORED wds, and mark matching worktrees dirty.
	if (w->inotify_fd >= 0) {
		char evbuf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
		for (;;) {
			ssize_t n = read(w->inotify_fd, evbuf, sizeof(evbuf));
			if (n <= 0) break;
			for (ssize_t off = 0; off < n;) {
				const struct inotify_event *ev = (const struct inotify_event *)(evbuf + off);
				for (int i = 0; i < w->count; i++) {
					hw_watch_entry *e = &w->entries[i];
					if (e->cfg.kind != HW_WATCH_LOCAL) continue;
					for (int k = 0; k < e->wd_count; k++) {
						if (e->wds[k] == ev->wd) {
							if (ev->mask & IN_IGNORED) {
								e->wds[k] = e->wds[e->wd_count - 1];
								e->wd_count--;
							} else {
								if (e->pending_since_ms == 0) e->pending_since_ms = now;
							}
							break;
						}
					}
				}
				off += (ssize_t)(sizeof(struct inotify_event) + ev->len);
			}
		}
	}
#endif

	for (int i = 0; i < w->count; i++) {
		hw_watch_entry *e = &w->entries[i];
		int fire = 0;
		if (e->cfg.kind == HW_WATCH_LOCAL) {
			if (e->pending_since_ms != 0 && now - e->pending_since_ms >= e->cfg.debounce_ms) {
				e->pending_since_ms = 0;
				e->last_fingerprint = (w->inotify_fd >= 0)
				                          ? root_lstat_fp(e->cfg.source)
				                          : stat_fingerprint_rec(e->cfg.source, 0, 14695981039346656037ULL);
#ifdef __linux__
				inotify_add_tree(w, e, e->cfg.source, 0);
#endif
				fire = 1;
			} else if (w->inotify_fd < 0 && now - e->last_poll_ms >= e->cfg.interval_ms) {
				e->last_poll_ms = now;
				uint64_t fp = stat_fingerprint_rec(e->cfg.source, 0, 14695981039346656037ULL);
				if (fp != e->last_fingerprint) {
					e->last_fingerprint = fp;
					fire = 1;
				}
			} else if (e->pending_since_ms == 0 && now - e->last_poll_ms >= e->cfg.interval_ms) {
				// 1-syscall lstat on root path catches symlink flips / replaced root dirs without walking the tree.
				e->last_poll_ms = now;
				uint64_t fp = root_lstat_fp(e->cfg.source);
				if (fp != e->last_fingerprint) {
					e->last_fingerprint = fp;
#ifdef __linux__
					inotify_add_tree(w, e, e->cfg.source, 0);
#endif
					fire = 1;
				}
			}
		} else if (e->cfg.kind == HW_WATCH_SSH) {
			if (now - e->last_poll_ms >= e->cfg.interval_ms) {
				e->last_poll_ms = now;
				if (ssh_n < HW_WATCH_MAX_TARGETS) {
					ssh_indices[ssh_n] = i;
					ssh_copies[ssh_n] = *e;
					ssh_n++;
				}
			}
		}
		if (fire && dispatch_n < HW_WATCH_MAX_TARGETS) {
			e->rev++;
			watch_dispatch_item *di = &to_dispatch[dispatch_n++];
			copy_str_trunc(di->name, sizeof(di->name), e->cfg.name);
			copy_str_trunc(di->active_path, sizeof(di->active_path), e->cfg.source);
			di->rev = e->rev;
			di->nextjs = e->nextjs;
			di->hmr = e->hmr;
			di->cb = e->cb;
			di->ud = e->ud;
		}
	}
	pthread_mutex_unlock(&w->mu);

	// Run SSH checks OUTSIDE w->mu so stop()/add()/rev() never block on network I/O.
	for (int s = 0; s < ssh_n; s++) {
		if (check_ssh_entry(&ssh_copies[s])) {
			pthread_mutex_lock(&w->mu);
			int idx = ssh_indices[s];
			if (idx < w->count) {
				hw_watch_entry *e = &w->entries[idx];
				copy_str_trunc(e->last_remote_fp, sizeof(e->last_remote_fp), ssh_copies[s].last_remote_fp);
				e->rev++;
				if (dispatch_n < HW_WATCH_MAX_TARGETS) {
					watch_dispatch_item *di = &to_dispatch[dispatch_n++];
					copy_str_trunc(di->name, sizeof(di->name), e->cfg.name);
					copy_str_trunc(di->active_path, sizeof(di->active_path),
					               e->cfg.local_dest[0] ? e->cfg.local_dest : e->cfg.source);
					di->rev = e->rev;
					di->nextjs = e->nextjs;
					di->hmr = e->hmr;
					di->cb = e->cb;
					di->ud = e->ud;
				}
			}
			pthread_mutex_unlock(&w->mu);
		}
	}

	// Dispatch reloads and user callbacks OUTSIDE w->mu (no lock-order inversion or self-deadlock!).
	for (int d = 0; d < dispatch_n; d++) {
		watch_dispatch_item *di = &to_dispatch[d];
		char rev_str[32];
		fmt_rev_str(rev_str, di->rev);
		if (di->nextjs) {
			char nerr[256] = "";
			if (hw_nextjs_reload(di->nextjs, nerr, sizeof(nerr)) != 0) {
				HW_WARN("watch", "nextjs reload failed for %s: %s", di->name, nerr);
			}
		}
		if (di->hmr) {
			(void)hw_hmr_broadcast_reload(di->hmr, di->name, "worktree", rev_str);
		}
		if (di->cb) {
			di->cb(di->name, di->active_path, di->rev, di->ud);
		}
		changed_total++;
	}
	return changed_total;
}

static void *watch_thread_main(void *arg) {
	hw_worktree_watch *w = (hw_worktree_watch *)arg;
	while (!atomic_load_explicit(&w->stopping, memory_order_relaxed)) {
		struct pollfd pfds[2];
		int nfds = 0;
		if (w->wake_pipe[0] >= 0) {
			pfds[nfds].fd = w->wake_pipe[0];
			pfds[nfds].events = POLLIN;
			nfds++;
		}
		if (w->inotify_fd >= 0) {
			pfds[nfds].fd = w->inotify_fd;
			pfds[nfds].events = POLLIN;
			nfds++;
		}

		// Compute tightest sleep timeout: 50 ms if debouncing a burst, otherwise 500 ms.
		int timeout_ms = 500;
		pthread_mutex_lock(&w->mu);
		for (int i = 0; i < w->count; i++) {
			if (w->entries[i].pending_since_ms != 0) {
				timeout_ms = 50;
				break;
			}
		}
		pthread_mutex_unlock(&w->mu);

		if (nfds > 0) {
			(void)poll(pfds, (nfds_t)nfds, timeout_ms);
			if (w->wake_pipe[0] >= 0 && (pfds[0].revents & POLLIN)) {
				char drain[32];
				while (read(w->wake_pipe[0], drain, sizeof(drain)) > 0) {
				}
			}
		} else {
			struct timespec ts = {0, (long)timeout_ms * 1000000L};
			nanosleep(&ts, NULL);
		}
		if (atomic_load_explicit(&w->stopping, memory_order_relaxed)) break;
		(void)hw_worktree_watch_poll_once(w);
	}
	return NULL;
}

int hw_worktree_watch_start(hw_worktree_watch *w) {
	if (!w) return -1;
	pthread_mutex_lock(&w->mu);
	if (w->started) {
		pthread_mutex_unlock(&w->mu);
		return 0;
	}
	atomic_store_explicit(&w->stopping, 0, memory_order_relaxed);
	if (pthread_create(&w->thr, NULL, watch_thread_main, w) != 0) {
		pthread_mutex_unlock(&w->mu);
		return -1;
	}
	w->started = 1;
	pthread_mutex_unlock(&w->mu);
	return 0;
}

void hw_worktree_watch_stop(hw_worktree_watch *w) {
	if (!w) return;
	pthread_mutex_lock(&w->mu);
	if (!w->started) {
		pthread_mutex_unlock(&w->mu);
		return;
	}
	atomic_store_explicit(&w->stopping, 1, memory_order_release);
	if (w->wake_pipe[1] >= 0) {
		char b = 1;
		ssize_t wn = write(w->wake_pipe[1], &b, 1);
		(void)wn;
	}
	pthread_t thr = w->thr;
	w->started = 0;
	pthread_mutex_unlock(&w->mu);
	pthread_join(thr, NULL);
}

int hw_worktree_watch_count(const hw_worktree_watch *w) {
	if (!w) return 0;
	hw_worktree_watch *mut = (hw_worktree_watch *)(uintptr_t)w;
	pthread_mutex_lock(&mut->mu);
	int c = mut->count;
	pthread_mutex_unlock(&mut->mu);
	return c;
}

uint64_t hw_worktree_watch_rev(const hw_worktree_watch *w, int idx) {
	if (!w || idx < 0) return 0;
	hw_worktree_watch *mut = (hw_worktree_watch *)(uintptr_t)w;
	pthread_mutex_lock(&mut->mu);
	uint64_t r = (idx < mut->count) ? mut->entries[idx].rev : 0;
	pthread_mutex_unlock(&mut->mu);
	return r;
}
