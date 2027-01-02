/*
 * common/sandbox_linux.c - Linux 7.0 forked-child sandbox with Round 5 hardening.
 *
 * Hardening applied strictly inside the child process:
 *  - close_range(3, ~0u, CLOSE_RANGE_UNSHARE | CLOSE_RANGE_CLOEXEC)
 *  - setsid() + prctl(PR_SET_NO_NEW_PRIVS, 1) + prctl(PR_SET_DUMPABLE, 0)
 *  - Environment scrubbed to {PATH, HOME, TMPDIR, LANG=C}
 *  - setrlimit caps (RLIMIT_NPROC, RLIMIT_AS, RLIMIT_NOFILE, RLIMIT_FSIZE, RLIMIT_CPU)
 *  - CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID with UID/GID maps
 *  - overlayfs (lowerdir RO CAS + ephemeral upperdir/workdir, MS_NOSUID | MS_NODEV)
 *    with automatic bind-mount fallback if nested overlay returns EPERM/EINVAL
 *  - Fresh /proc (hidepid=2) inside new PID namespace when permitted
 *  - Landlock LSM path + TCP scoping + ABI v6 abstract unix socket & signal scopes
 *  - seccomp-bpf filter with AUDIT_ARCH_X86_64/AARCH64 check at BPF offset 0
 *    returning SECCOMP_RET_KILL_PROCESS on mismatch
 */
#include "holywisp/sandbox.h"

#include <stdio.h>
#include <string.h>

#if defined(__linux__)

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include <linux/audit.h>
#include <linux/close_range.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>

#ifndef SYS_landlock_create_ruleset
#define SYS_landlock_create_ruleset 444
#endif
#ifndef SYS_landlock_add_rule
#define SYS_landlock_add_rule 445
#endif
#ifndef SYS_landlock_restrict_self
#define SYS_landlock_restrict_self 446
#endif
#ifndef SYS_close_range
#define SYS_close_range 436
#endif
#ifndef SYS_seccomp
#define SYS_seccomp 317
#endif

#ifndef SECCOMP_RET_KILL_PROCESS
#define SECCOMP_RET_KILL_PROCESS 0x80000000U
#endif

#if defined(__x86_64__)
#define HW_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define HW_AUDIT_ARCH AUDIT_ARCH_AARCH64
#else
#define HW_AUDIT_ARCH 0
#endif

#define SB_DEFAULT_TIMEOUT_S 60u

typedef struct sandbox_meta {
	int used_overlay;
	int used_landlock;
	int used_seccomp;
	int used_userns;
	int exec_errno;
} sandbox_meta;

static void set_err(char *err, size_t cap, const char *fmt, ...) {
	if (!err || cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, cap, fmt, ap);
	va_end(ap);
}

static uint64_t monotonic_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void set_nonblock(int fd) {
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static void set_cloexec(int fd) {
	int fl = fcntl(fd, F_GETFD, 0);
	if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
}

static int write_all_fd(int fd, const void *buf, size_t len) {
	const uint8_t *p = (const uint8_t *)buf;
	while (len > 0) {
		ssize_t n = write(fd, p, len);
		if (n < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		p += (size_t)n;
		len -= (size_t)n;
	}
	return 0;
}

static int write_text_file(const char *path, const char *text) {
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	int rc = write_all_fd(fd, text, strlen(text));
	int saved = errno;
	close(fd);
	errno = saved;
	return rc;
}

static void remove_tree_recursive(const char *path) {
	int dfd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (dfd < 0) {
		if (errno == ENOTDIR || errno == ELOOP) (void)unlink(path);
		return;
	}
	DIR *d = fdopendir(dfd);
	if (!d) {
		close(dfd);
		return;
	}
	size_t plen = strlen(path);
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		const char *nm = ent->d_name;
		if (nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0'))) continue;
		size_t nlen = strlen(nm);
		if (plen + 1 + nlen >= PATH_MAX) continue;
		char child[PATH_MAX];
		memcpy(child, path, plen);
		child[plen] = '/';
		memcpy(child + plen + 1, nm, nlen + 1);
		if (ent->d_type == DT_DIR) {
			remove_tree_recursive(child);
		} else if (ent->d_type != DT_UNKNOWN) {
			(void)unlink(child);
		} else {
			struct stat st;
			if (lstat(child, &st) == 0) {
				if (S_ISDIR(st.st_mode)) {
					remove_tree_recursive(child);
				} else {
					(void)unlink(child);
				}
			}
		}
	}
	closedir(d);
	(void)rmdir(path);
}

static void apply_rlimit(int resource, uint64_t val) {
	if (val == 0) return;
	struct rlimit cur;
	struct rlimit rl;
	if (getrlimit(resource, &cur) == 0) {
		rlim_t want = (rlim_t)val;
		if (cur.rlim_max != RLIM_INFINITY && want > cur.rlim_max) {
			want = cur.rlim_max;
		}
		rl.rlim_cur = want;
		rl.rlim_max = want;
	} else {
		rl.rlim_cur = (rlim_t)val;
		rl.rlim_max = (rlim_t)val;
	}
	(void)setrlimit(resource, &rl);
}

static void apply_tier_rlimits(const hw_sandbox_opts *opts) {
	uint64_t nproc = opts->limits.rlimit_nproc;
	uint64_t as_lim = opts->limits.rlimit_as;
	uint64_t nofile = opts->limits.rlimit_nofile;
	uint64_t fsize = opts->limits.rlimit_fsize;
	uint64_t cpu = opts->limits.rlimit_cpu;

	if (opts->tier == HW_SANDBOX_STRICT) {
		if (!nproc) nproc = 0; // avoid breaking host-UID proc count when unspecified
		if (!as_lim) as_lim = 512ULL * 1024ULL * 1024ULL;
		if (!nofile) nofile = 64ULL;
		if (!fsize) fsize = 64ULL * 1024ULL * 1024ULL;
		if (!cpu) cpu = 30ULL;
	} else if (opts->tier == HW_SANDBOX_BUILDER) {
		if (!as_lim) as_lim = 2048ULL * 1024ULL * 1024ULL;
		if (!nofile) nofile = 256ULL;
		if (!fsize) fsize = 512ULL * 1024ULL * 1024ULL;
		if (!cpu) cpu = 300ULL;
	} else {
		if (!as_lim) as_lim = 4096ULL * 1024ULL * 1024ULL;
		if (!nofile) nofile = 1024ULL;
		if (!fsize) fsize = 1024ULL * 1024ULL * 1024ULL;
		if (!cpu) cpu = 600ULL;
	}

	apply_rlimit(RLIMIT_NPROC, nproc);
	apply_rlimit(RLIMIT_AS, as_lim);
	apply_rlimit(RLIMIT_NOFILE, nofile);
	apply_rlimit(RLIMIT_FSIZE, fsize);
	apply_rlimit(RLIMIT_CPU, cpu);
}

static void scrub_fds_from_3(void) {
	if (syscall(SYS_close_range, 3u, ~0u, CLOSE_RANGE_UNSHARE | CLOSE_RANGE_CLOEXEC) == 0) {
		return;
	}
	// Fallback for pre-5.11 kernels without CLOSE_RANGE_CLOEXEC.
	struct rlimit rl;
	int max_fd = 1024;
	if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur < 65536) {
		max_fd = (int)rl.rlim_cur;
	}
	for (int fd = 3; fd < max_fd; fd++) {
		int fl = fcntl(fd, F_GETFD, 0);
		if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
	}
}

static int setup_user_mount_pid_ns(uid_t orig_uid, gid_t orig_gid) {
	if (unshare(CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID) != 0) {
		return 0;
	}
	char buf[64];
	int n = snprintf(buf, sizeof(buf), "0 %lu 1\n", (unsigned long)orig_uid);
	if (n <= 0 || (size_t)n >= sizeof(buf) || write_text_file("/proc/self/uid_map", buf) != 0) {
		return 0;
	}
	(void)write_text_file("/proc/self/setgroups", "deny\n");
	n = snprintf(buf, sizeof(buf), "0 %lu 1\n", (unsigned long)orig_gid);
	if (n <= 0 || (size_t)n >= sizeof(buf) || write_text_file("/proc/self/gid_map", buf) != 0) {
		return 0;
	}
	(void)mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL);
	return 1;
}

static int setup_overlay_or_bind(const char *lower_dir, const char *upper_dir, const char *work_dir,
                                 const char *merged_dir) {
	char opts[PATH_MAX * 3 + 64];
	int n = snprintf(opts, sizeof(opts), "lowerdir=%s,upperdir=%s,workdir=%s", lower_dir, upper_dir, work_dir);
	if (n > 0 && (size_t)n < sizeof(opts)) {
		if (mount("overlay", merged_dir, "overlay", MS_NOSUID | MS_NODEV, opts) == 0) {
			return 1;
		}
	}
	// Automatic bind-mount fallback if nested overlay returns EPERM/EINVAL.
	if (mount(lower_dir, merged_dir, NULL, MS_BIND | MS_REC, NULL) == 0) {
		(void)mount(NULL, merged_dir, NULL, MS_REMOUNT | MS_BIND | MS_NOSUID | MS_NODEV, NULL);
	}
	return 0;
}

/* Forward-compatibility Landlock ABI v2-v6 definitions for older UAPI headers (e.g. Ubuntu 22.04). */
#ifndef LANDLOCK_ACCESS_FS_REFER
#define LANDLOCK_ACCESS_FS_REFER (1ULL << 13)
#endif
#ifndef LANDLOCK_ACCESS_FS_TRUNCATE
#define LANDLOCK_ACCESS_FS_TRUNCATE (1ULL << 14)
#endif
#ifndef LANDLOCK_ACCESS_FS_IOCTL_DEV
#define LANDLOCK_ACCESS_FS_IOCTL_DEV (1ULL << 15)
#endif
#ifndef LANDLOCK_ACCESS_NET_BIND_TCP
#define LANDLOCK_ACCESS_NET_BIND_TCP (1ULL << 0)
#endif
#ifndef LANDLOCK_ACCESS_NET_CONNECT_TCP
#define LANDLOCK_ACCESS_NET_CONNECT_TCP (1ULL << 1)
#endif
#ifndef LANDLOCK_RULE_NET_PORT
#define LANDLOCK_RULE_NET_PORT 2
#endif
#ifndef LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET
#define LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET (1ULL << 0)
#endif
#ifndef LANDLOCK_SCOPE_SIGNAL
#define LANDLOCK_SCOPE_SIGNAL (1ULL << 1)
#endif

struct hw_landlock_ruleset_attr {
	uint64_t handled_access_fs;
	uint64_t handled_access_net;
	uint64_t scoped;
};

struct hw_landlock_net_port_attr {
	uint64_t allowed_access;
	uint64_t port;
};

static int landlock_allow_path(int ruleset_fd, const char *path, uint64_t access, uint64_t handled_fs) {
	uint64_t masked = access & handled_fs;
	if (!path || !*path || masked == 0) return 0;
	int fd = open(path, O_PATH | O_CLOEXEC);
	if (fd < 0) return 0; // optional path may not exist on this host
	struct stat st;
	if (fstat(fd, &st) == 0 && !S_ISDIR(st.st_mode)) {
		// Linux Landlock rejects directory-only rights on non-directory fds.
		masked &= (LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_READ_FILE |
		           LANDLOCK_ACCESS_FS_TRUNCATE | LANDLOCK_ACCESS_FS_IOCTL_DEV);
	}
	int rc = 0;
	if (masked != 0) {
		struct landlock_path_beneath_attr attr;
		memset(&attr, 0, sizeof(attr));
		attr.allowed_access = masked;
		attr.parent_fd = fd;
		rc = (int)syscall(SYS_landlock_add_rule, ruleset_fd, LANDLOCK_RULE_PATH_BENEATH, &attr, 0u);
	}
	close(fd);
	return rc;
}

static int apply_landlock(const hw_sandbox_opts *opts, const char *ephem_home, const char *ephem_tmp,
                          const char *merged_dir) {
	if (opts->tier == HW_SANDBOX_TRUSTED) return 0;

	long abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
	if (abi < 1) return 0;

	uint64_t fs_ro = LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR;
	uint64_t fs_all = fs_ro | LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR |
	                  LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR |
	                  LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO |
	                  LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_SYM;
	if (abi >= 2) fs_all |= LANDLOCK_ACCESS_FS_REFER;
	if (abi >= 3) fs_all |= LANDLOCK_ACCESS_FS_TRUNCATE;
	if (abi >= 5) fs_all |= LANDLOCK_ACCESS_FS_IOCTL_DEV;

	struct hw_landlock_ruleset_attr attr;
	memset(&attr, 0, sizeof(attr));
	attr.handled_access_fs = fs_all;

	size_t attr_size = offsetof(struct hw_landlock_ruleset_attr, handled_access_net);
	if (abi >= 4) {
		attr_size = offsetof(struct hw_landlock_ruleset_attr, scoped);
		if (!opts->allow_network) {
			attr.handled_access_net = LANDLOCK_ACCESS_NET_BIND_TCP | LANDLOCK_ACCESS_NET_CONNECT_TCP;
		}
	}
	if (abi >= 6) {
		attr_size = sizeof(attr);
		attr.scoped = LANDLOCK_SCOPE_ABSTRACT_UNIX_SOCKET | LANDLOCK_SCOPE_SIGNAL;
	}

	int rs_fd = (int)syscall(SYS_landlock_create_ruleset, &attr, attr_size, 0u);
	if (rs_fd < 0) return 0;

	// Minimal runtime read+exec paths needed for dynamic binaries and shells.
	static const char *const sys_ro[] = {
	    "/bin",
	    "/usr",
	    "/lib",
	    "/lib64",
	    "/etc/ld.so.cache",
	    "/etc/ld.so.conf",
	    "/etc/ld.so.conf.d",
	    "/etc/localtime",
	    "/etc/nsswitch.conf",
	    "/etc/passwd",
	    "/etc/group",
	    "/etc/ssl",
	    "/dev/null",
	    "/dev/zero",
	    "/dev/urandom",
	    "/dev/random",
	    NULL,
	};
	for (size_t i = 0; sys_ro[i] != NULL; i++) {
		(void)landlock_allow_path(rs_fd, sys_ro[i], fs_ro, fs_all);
	}
	// Character devices need write access for standard redirection (e.g. >/dev/null).
	(void)landlock_allow_path(rs_fd, "/dev/null", LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_WRITE_FILE, fs_all);
	(void)landlock_allow_path(rs_fd, "/dev/zero", LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_WRITE_FILE, fs_all);

	uint64_t rw_flags = (opts->tier == HW_SANDBOX_STRICT) ? (fs_all & ~LANDLOCK_ACCESS_FS_EXECUTE) : fs_all;
	// Work dir: STRICT allows read-only on work_dir if desired? Keep RW on ephemeral home/tmp and builder work_dir.
	if (opts->work_dir && opts->work_dir[0]) {
		uint64_t wd_flags = (opts->tier == HW_SANDBOX_STRICT) ? fs_ro : fs_all;
		(void)landlock_allow_path(rs_fd, opts->work_dir, wd_flags, fs_all);
	}
	if (merged_dir && merged_dir[0]) {
		(void)landlock_allow_path(rs_fd, merged_dir, fs_all, fs_all);
	}
	if (ephem_home && ephem_home[0]) {
		(void)landlock_allow_path(rs_fd, ephem_home, rw_flags, fs_all);
	}
	if (ephem_tmp && ephem_tmp[0]) {
		(void)landlock_allow_path(rs_fd, ephem_tmp, rw_flags, fs_all);
	}
	if (opts->ro_paths) {
		for (size_t i = 0; opts->ro_paths[i] != NULL; i++) {
			(void)landlock_allow_path(rs_fd, opts->ro_paths[i], fs_ro, fs_all);
		}
	}
	if (opts->rw_paths) {
		for (size_t i = 0; opts->rw_paths[i] != NULL; i++) {
			(void)landlock_allow_path(rs_fd, opts->rw_paths[i], rw_flags, fs_all);
		}
	}

	if (abi >= 4 && !opts->allow_network) {
		for (size_t i = 0; i < opts->allow_tcp_connect_count && opts->allow_tcp_connect; i++) {
			struct hw_landlock_net_port_attr net_attr;
			memset(&net_attr, 0, sizeof(net_attr));
			net_attr.allowed_access = LANDLOCK_ACCESS_NET_CONNECT_TCP;
			net_attr.port = opts->allow_tcp_connect[i];
			(void)syscall(SYS_landlock_add_rule, rs_fd, LANDLOCK_RULE_NET_PORT, &net_attr, 0u);
		}
		for (size_t i = 0; i < opts->allow_tcp_bind_count && opts->allow_tcp_bind; i++) {
			struct hw_landlock_net_port_attr net_attr;
			memset(&net_attr, 0, sizeof(net_attr));
			net_attr.allowed_access = LANDLOCK_ACCESS_NET_BIND_TCP;
			net_attr.port = opts->allow_tcp_bind[i];
			(void)syscall(SYS_landlock_add_rule, rs_fd, LANDLOCK_RULE_NET_PORT, &net_attr, 0u);
		}
	}

	int ok = 0;
	if (syscall(SYS_landlock_restrict_self, rs_fd, 0u) == 0) {
		ok = 1;
	}
	close(rs_fd);
	return ok;
}

static int apply_seccomp_filter(hw_sandbox_tier tier) {
	if (tier == HW_SANDBOX_TRUSTED) return 0;
#if HW_AUDIT_ARCH == 0
	return 0;
#else
	// Offset 0: verify syscall ABI architecture to defeat 32-bit int 0x80 / compat bypass.
	struct sock_filter filter[] = {
	    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (unsigned int)offsetof(struct seccomp_data, arch)),
	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)HW_AUDIT_ARCH, 1, 0),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),

	    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (unsigned int)offsetof(struct seccomp_data, nr)),

	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_ptrace, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),

	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_mount, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),

	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_umount2, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),

	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_bpf, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),

	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_io_uring_setup, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),

	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_kexec_load, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),

#ifdef SYS_kexec_file_load
	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_kexec_file_load, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),
#endif

	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_reboot, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),

	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_unshare, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),

	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_setns, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),

	    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned int)SYS_pivot_root, 0, 1),
	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | (unsigned int)EPERM),

	    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
	};

	struct sock_fprog prog;
	memset(&prog, 0, sizeof(prog));
	prog.len = (unsigned short)(sizeof(filter) / sizeof(filter[0]));
	prog.filter = filter;

	if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0u, &prog) == 0) return 1;
	if (prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog, 0, 0) == 0) return 1;
	return 0;
#endif
}

static void exec_sandboxed_leaf(const hw_sandbox_opts *opts, char *const argv[], int meta_wr, const char *ephem_home,
                                const char *ephem_tmp, const char *merged_dir, sandbox_meta *meta) {
	// Fresh /proc with hidepid=2 inside the new PID namespace when permitted.
	if (meta->used_userns) {
		(void)mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, "hidepid=2");
	}

	const char *target_dir = (merged_dir && merged_dir[0]) ? merged_dir : opts->work_dir;
	if (target_dir && target_dir[0] && chdir(target_dir) != 0) {
		meta->exec_errno = errno;
		(void)write_all_fd(meta_wr, meta, sizeof(*meta));
		close(meta_wr);
		_exit(126);
	}

	// Scrub environment to minimal allowlist.
	(void)clearenv();
	(void)setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1);
	(void)setenv("HOME", ephem_home, 1);
	(void)setenv("TMPDIR", ephem_tmp, 1);
	(void)setenv("LANG", "C", 1);
	if (opts->extra_env) {
		for (size_t i = 0; opts->extra_env[i]; i++) {
			const char *eq = strchr(opts->extra_env[i], '=');
			if (eq && eq > opts->extra_env[i]) {
				size_t klen = (size_t)(eq - opts->extra_env[i]);
				if (klen < 256) {
					char key[256];
					memcpy(key, opts->extra_env[i], klen);
					key[klen] = '\0';
					(void)setenv(key, eq + 1, 1);
				}
			}
		}
	}

	apply_tier_rlimits(opts);

	// Apply Landlock LSM (paths + TCP ports + ABI v6 abstract unix & signal scopes).
	meta->used_landlock = apply_landlock(opts, ephem_home, ephem_tmp, merged_dir);

	// Apply seccomp-bpf last so setup syscalls above remain permitted.
	meta->used_seccomp = apply_seccomp_filter(opts->tier);

	// Report applied layers to parent; meta_wr is O_CLOEXEC so it closes on successful exec.
	(void)write_all_fd(meta_wr, meta, sizeof(*meta));

	execvp(argv[0], argv);
	meta->exec_errno = errno;
	(void)write_all_fd(meta_wr, meta, sizeof(*meta));
	close(meta_wr);
	_exit(127);
}

static void drain_pipe(int fd, char *buf, size_t cap, size_t *pos, int *open_flag) {
	char tmp[4096];
	for (;;) {
		ssize_t n = read(fd, tmp, sizeof(tmp));
		if (n > 0) {
			if (buf && cap > 1 && *pos < cap - 1) {
				size_t keep = (size_t)n;
				size_t room = (cap - 1) - *pos;
				if (keep > room) keep = room;
				memcpy(buf + *pos, tmp, keep);
				*pos += keep;
				buf[*pos] = '\0';
			}
		} else if (n == 0) {
			*open_flag = 0;
			break;
		} else {
			if (errno == EAGAIN || errno == EWOULDBLOCK) break;
			if (errno == EINTR) continue;
			*open_flag = 0;
			break;
		}
	}
}

void hw_sandbox_opts_defaults(hw_sandbox_opts *opts, hw_sandbox_tier tier) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->tier = tier;
	opts->allow_network = (tier == HW_SANDBOX_TRUSTED) ? 1 : 0;
	opts->limits.timeout_s = SB_DEFAULT_TIMEOUT_S;
}

int hw_sandbox_run_cmd(const hw_sandbox_opts *opts, char *const argv[], char *stdout_buf, size_t stdout_cap,
                       char *stderr_buf, size_t stderr_cap, hw_sandbox_result *result, char *err, size_t err_cap) {
	if (stdout_buf && stdout_cap > 0) stdout_buf[0] = '\0';
	if (stderr_buf && stderr_cap > 0) stderr_buf[0] = '\0';
	if (result) memset(result, 0, sizeof(*result));
	if (result) result->exit_code = -1;

	if (!opts || !argv || !argv[0] || !argv[0][0]) {
		set_err(err, err_cap, "invalid sandbox arguments");
		return HW_SANDBOX_ERR;
	}

	// Create ephemeral sandbox root in parent so cleanup is guaranteed even on SIGKILL/SIGSYS.
	char sb_root[PATH_MAX];
	snprintf(sb_root, sizeof(sb_root), "/tmp/hw-sandbox-XXXXXX");
	if (!mkdtemp(sb_root)) {
		set_err(err, err_cap, "mkdtemp sandbox root: %s", strerror(errno));
		return HW_SANDBOX_ERR;
	}

	char ephem_home[PATH_MAX];
	char ephem_tmp[PATH_MAX];
	char upper_dir[PATH_MAX];
	char work_dir_ov[PATH_MAX];
	char merged_dir[PATH_MAX];
	merged_dir[0] = '\0';

	int ok_paths = snprintf(ephem_home, sizeof(ephem_home), "%s/home", sb_root) < (int)sizeof(ephem_home) &&
	               snprintf(ephem_tmp, sizeof(ephem_tmp), "%s/tmp", sb_root) < (int)sizeof(ephem_tmp) &&
	               mkdir(ephem_home, 0700) == 0 && mkdir(ephem_tmp, 0700) == 0;
	if (!ok_paths) {
		set_err(err, err_cap, "failed to create ephemeral sandbox subdirs: %s", strerror(errno));
		remove_tree_recursive(sb_root);
		return HW_SANDBOX_ERR;
	}

	int want_overlay = (opts->lower_dir && opts->lower_dir[0] && opts->tier != HW_SANDBOX_TRUSTED);
	if (want_overlay) {
		int ov_ok = snprintf(upper_dir, sizeof(upper_dir), "%s/upper", sb_root) < (int)sizeof(upper_dir) &&
		            snprintf(work_dir_ov, sizeof(work_dir_ov), "%s/work", sb_root) < (int)sizeof(work_dir_ov) &&
		            snprintf(merged_dir, sizeof(merged_dir), "%s/merged", sb_root) < (int)sizeof(merged_dir) &&
		            mkdir(upper_dir, 0755) == 0 && mkdir(work_dir_ov, 0755) == 0 && mkdir(merged_dir, 0755) == 0;
		if (!ov_ok) {
			set_err(err, err_cap, "failed to create overlayfs subdirs: %s", strerror(errno));
			remove_tree_recursive(sb_root);
			return HW_SANDBOX_ERR;
		}
	}

	int out_pipe[2] = {-1, -1};
	int err_pipe[2] = {-1, -1};
	int meta_pipe[2] = {-1, -1};
	if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0 || pipe(meta_pipe) != 0) {
		set_err(err, err_cap, "pipe: %s", strerror(errno));
		if (out_pipe[0] >= 0) {
			close(out_pipe[0]);
			close(out_pipe[1]);
		}
		if (err_pipe[0] >= 0) {
			close(err_pipe[0]);
			close(err_pipe[1]);
		}
		if (meta_pipe[0] >= 0) {
			close(meta_pipe[0]);
			close(meta_pipe[1]);
		}
		remove_tree_recursive(sb_root);
		return HW_SANDBOX_ERR;
	}
	set_cloexec(out_pipe[0]);
	set_cloexec(out_pipe[1]);
	set_cloexec(err_pipe[0]);
	set_cloexec(err_pipe[1]);
	set_cloexec(meta_pipe[0]);
	set_cloexec(meta_pipe[1]);

	uid_t orig_uid = geteuid();
	gid_t orig_gid = getegid();

	pid_t pid = fork();
	if (pid < 0) {
		set_err(err, err_cap, "fork: %s", strerror(errno));
		close(out_pipe[0]);
		close(out_pipe[1]);
		close(err_pipe[0]);
		close(err_pipe[1]);
		close(meta_pipe[0]);
		close(meta_pipe[1]);
		remove_tree_recursive(sb_root);
		return HW_SANDBOX_ERR;
	}

	if (pid == 0) {
		// Inside child process only.
		(void)setsid();
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			(void)dup2(devnull, STDIN_FILENO);
			if (devnull > STDERR_FILENO) close(devnull);
		}
		(void)dup2(out_pipe[1], STDOUT_FILENO);
		(void)dup2(err_pipe[1], STDERR_FILENO);

		// Close parent pipe ends explicitly, then scrub all fds >= 3 with CLOSE_RANGE_UNSHARE|CLOEXEC.
		close(out_pipe[0]);
		close(out_pipe[1]);
		close(err_pipe[0]);
		close(err_pipe[1]);
		close(meta_pipe[0]);
		scrub_fds_from_3();

		// Harden process attributes before namespaces/Landlock/seccomp.
		(void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
		(void)prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);

		sandbox_meta meta;
		memset(&meta, 0, sizeof(meta));

		if (opts->tier != HW_SANDBOX_TRUSTED) {
			meta.used_userns = setup_user_mount_pid_ns(orig_uid, orig_gid);
			if (want_overlay && meta.used_userns) {
				meta.used_overlay = setup_overlay_or_bind(opts->lower_dir, upper_dir, work_dir_ov, merged_dir);
			}
		}

		if (meta.used_userns) {
			// Fork once so the leaf runs as PID 1 inside the new PID namespace.
			pid_t inner = fork();
			if (inner < 0) {
				meta.exec_errno = errno;
				(void)write_all_fd(meta_pipe[1], &meta, sizeof(meta));
				close(meta_pipe[1]);
				_exit(126);
			}
			if (inner == 0) {
				exec_sandboxed_leaf(opts, argv, meta_pipe[1], ephem_home, ephem_tmp, want_overlay ? merged_dir : NULL,
				                    &meta);
			}
			close(meta_pipe[1]);
			int ist = 0;
			while (waitpid(inner, &ist, 0) < 0) {
				if (errno != EINTR) _exit(127);
			}
			if (WIFEXITED(ist)) _exit(WEXITSTATUS(ist));
			if (WIFSIGNALED(ist)) {
				int sig = WTERMSIG(ist);
				(void)signal(sig, SIG_DFL);
				(void)raise(sig);
				_exit(128 + sig);
			}
			_exit(127);
		}

		exec_sandboxed_leaf(opts, argv, meta_pipe[1], ephem_home, ephem_tmp, NULL, &meta);
	}

	close(out_pipe[1]);
	close(err_pipe[1]);
	close(meta_pipe[1]);
	set_nonblock(out_pipe[0]);
	set_nonblock(err_pipe[0]);
	set_nonblock(meta_pipe[0]);

	size_t out_pos = 0;
	size_t err_pos = 0;
	uint8_t meta_raw[sizeof(sandbox_meta) * 2];
	size_t meta_pos = 0;
	int out_open = 1;
	int err_open = 1;
	int meta_open = 1;
	int timed_out = 0;

	uint32_t timeout_s = opts->limits.timeout_s ? opts->limits.timeout_s : SB_DEFAULT_TIMEOUT_S;
	uint64_t deadline = monotonic_ms() + (uint64_t)timeout_s * 1000ULL;

	while (out_open || err_open || meta_open) {
		uint64_t now = monotonic_ms();
		if (now >= deadline) {
			timed_out = 1;
			break;
		}
		uint64_t rem = deadline - now;
		int wait_ms = rem > 1000ULL ? 1000 : (int)rem;
		struct pollfd pfds[3];
		nfds_t nfds = 0;
		int out_idx = -1, err_idx = -1, meta_idx = -1;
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
		if (meta_open) {
			meta_idx = (int)nfds;
			pfds[nfds].fd = meta_pipe[0];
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

		if (out_idx >= 0 && (pfds[out_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
			drain_pipe(out_pipe[0], stdout_buf, stdout_cap, &out_pos, &out_open);
		}
		if (err_idx >= 0 && (pfds[err_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
			drain_pipe(err_pipe[0], stderr_buf, stderr_cap, &err_pos, &err_open);
		}
		if (meta_idx >= 0 && (pfds[meta_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
			for (;;) {
				size_t room = sizeof(meta_raw) - meta_pos;
				if (room == 0) {
					meta_open = 0;
					break;
				}
				ssize_t n = read(meta_pipe[0], meta_raw + meta_pos, room);
				if (n > 0) {
					meta_pos += (size_t)n;
				} else if (n == 0) {
					meta_open = 0;
					break;
				} else {
					if (errno == EAGAIN || errno == EWOULDBLOCK) break;
					if (errno == EINTR) continue;
					meta_open = 0;
					break;
				}
			}
		}
	}

	close(out_pipe[0]);
	close(err_pipe[0]);
	close(meta_pipe[0]);

	if (timed_out) {
		(void)kill(-pid, SIGKILL);
		(void)kill(pid, SIGKILL);
	}

	int status = 0;
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) break;
	}

	// Always clean up ephemeral upperdir/workdir/merged/home/tmp.
	remove_tree_recursive(sb_root);

	sandbox_meta final_meta;
	memset(&final_meta, 0, sizeof(final_meta));
	if (meta_pos >= sizeof(sandbox_meta) * 2) {
		memcpy(&final_meta, meta_raw + sizeof(sandbox_meta), sizeof(sandbox_meta));
	} else if (meta_pos >= sizeof(sandbox_meta)) {
		memcpy(&final_meta, meta_raw, sizeof(sandbox_meta));
	}

	if (result) {
		result->timed_out = timed_out;
		result->used_overlay = final_meta.used_overlay;
		result->used_landlock = final_meta.used_landlock;
		result->used_seccomp = final_meta.used_seccomp;
		result->used_userns = final_meta.used_userns;
		if (WIFEXITED(status)) {
			result->exit_code = WEXITSTATUS(status);
			result->term_signal = 0;
		} else if (WIFSIGNALED(status)) {
			result->exit_code = -1;
			result->term_signal = WTERMSIG(status);
		}
	}

	if (timed_out) {
		set_err(err, err_cap, "sandbox command timed out after %us", timeout_s);
		return HW_SANDBOX_ERR;
	}
	if (final_meta.exec_errno != 0) {
		set_err(err, err_cap, "sandbox exec failed: %s", strerror(final_meta.exec_errno));
		return HW_SANDBOX_ERR;
	}
	if (!WIFEXITED(status)) {
		set_err(err, err_cap, "sandbox command terminated by signal %d", WIFSIGNALED(status) ? WTERMSIG(status) : -1);
		return HW_SANDBOX_ERR;
	}
	if (WEXITSTATUS(status) != 0) {
		set_err(err, err_cap, "sandbox command exited with status %d", WEXITSTATUS(status));
		return HW_SANDBOX_ERR;
	}
	return HW_SANDBOX_OK;
}

#else

void hw_sandbox_opts_defaults(hw_sandbox_opts *opts, hw_sandbox_tier tier) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->tier = tier;
	opts->limits.timeout_s = 60u;
}

int hw_sandbox_run_cmd(const hw_sandbox_opts *opts, char *const argv[], char *stdout_buf, size_t stdout_cap,
                       char *stderr_buf, size_t stderr_cap, hw_sandbox_result *result, char *err, size_t err_cap) {
	(void)opts;
	(void)argv;
	if (stdout_buf && stdout_cap > 0) stdout_buf[0] = '\0';
	if (stderr_buf && stderr_cap > 0) stderr_buf[0] = '\0';
	if (result) {
		memset(result, 0, sizeof(*result));
		result->exit_code = -1;
	}
	if (err && err_cap > 0) snprintf(err, err_cap, "sandbox is unavailable on this platform");
	return HW_SANDBOX_UNAVAILABLE;
}

#endif
