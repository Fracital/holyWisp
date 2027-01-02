/*
 * src/env/env_overlay.c - Per-env fuse-overlayfs mounts and differential zstd snapshots.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "holywisp/env.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

#define ENV_MANIFEST_MAX_BYTES      (16u * 1024u * 1024u)
#define ENV_MANIFEST_READ_CHUNK     16384u
#define ENV_MANIFEST_DIFF_MAX_BYTES (1024u * 1024u)

static const char ENV_HEX_LOWER[] = "0123456789abcdef";

static const uint8_t ENV_WS_LUT[256] = {
	[' '] = 1, ['\t'] = 1, ['\n'] = 1, ['\r'] = 1,
};

static const int8_t ENV_HEX_VAL_LUT[256] = {
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,-1,-1,-1,-1,-1,-1,
	-1,10,11,12,13,14,15,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,10,11,12,13,14,15,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
};

static int join_path3(char *out, size_t cap, const char *a, const char *sep, const char *b, const char *suf) {
	size_t alen = strlen(a);
	size_t slen = strlen(sep);
	size_t blen = b ? strlen(b) : 0;
	size_t flen = suf ? strlen(suf) : 0;
	if (alen > cap || slen > cap - alen || blen > cap - alen - slen || flen >= cap - alen - slen - blen) return -1;
	memcpy(out, a, alen);
	memcpy(out + alen, sep, slen);
	size_t off = alen + slen;
	if (blen > 0) {
		memcpy(out + off, b, blen);
		off += blen;
	}
	if (flen > 0) {
		memcpy(out + off, suf, flen);
		off += flen;
	}
	out[off] = '\0';
	return 0;
}

static size_t fmt_i64(int64_t val, char out[24]) {
	char rev[24];
	size_t n = 0;
	uint64_t u;
	int neg = 0;
	if (val < 0) {
		neg = 1;
		u = (uint64_t)(-(val + 1)) + 1u;
	} else {
		u = (uint64_t)val;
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

static void set_err(char *err, size_t err_cap, const char *fmt, ...) {
	if (!err || err_cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, err_cap, fmt, ap);
	va_end(ap);
}

static int mkdir_p(const char *path, mode_t mode) {
	if (!path || !path[0]) {
		errno = EINVAL;
		return -1;
	}
	char tmp[HW_ENV_PATH_MAX];
	size_t len = strlen(path);
	if (len >= sizeof(tmp)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(tmp, path, len + 1);
	while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';

	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
	struct stat st;
	if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
		errno = ENOTDIR;
		return -1;
	}
	return 0;
}

static int dir_exists(const char *path) {
	if (!path || !path[0]) return 0;
	struct stat st;
	return (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) ? 1 : 0;
}

typedef struct env_stat_fp {
	uint64_t dev;
	uint64_t ino;
	int64_t mtim_sec;
	int64_t mtim_nsec;
	uint64_t size;
	uint32_t mode;
} env_stat_fp;

static int env_stat_fingerprint(const char *path, env_stat_fp *out) {
	if (!path || !path[0] || !out) return -1;
	struct stat st;
	if (lstat(path, &st) != 0) return -1;
	out->dev = (uint64_t)st.st_dev;
	out->ino = (uint64_t)st.st_ino;
	out->mtim_sec = (int64_t)st.st_mtim.tv_sec;
	out->mtim_nsec = (int64_t)st.st_mtim.tv_nsec;
	out->size = (uint64_t)st.st_size;
	out->mode = (uint32_t)st.st_mode;
	return 0;
}

static int env_stat_fp_equal(const env_stat_fp *a, const env_stat_fp *b) {
	if (!a || !b) return 0;
	return a->dev == b->dev && a->ino == b->ino && a->mtim_sec == b->mtim_sec && a->mtim_nsec == b->mtim_nsec &&
	       a->size == b->size && a->mode == b->mode;
}

static int path_is_mounted(const char *mount_point) {
	if (!mount_point || !mount_point[0]) return 0;
	FILE *f = fopen("/proc/self/mountinfo", "r");
	if (!f) return 0;

	size_t mp_len = strlen(mount_point);
	char line[2048];
	int mounted = 0;
	while (fgets(line, sizeof(line), f) != NULL) {
		// mountinfo fields: id parent major:minor root mount_point ...
		char *p = line;
		for (int field = 0; field < 4 && p; field++) {
			p = strchr(p, ' ');
			if (p) p++;
		}
		if (!p) continue;
		char *end = strchr(p, ' ');
		size_t flen = end ? (size_t)(end - p) : strlen(p);
		if (flen == mp_len && memcmp(p, mount_point, mp_len) == 0) {
			mounted = 1;
			break;
		}
	}
	fclose(f);
	return mounted;
}

static int run_argv(const char *const *argv, char *err, size_t err_cap) {
	int pfd[2];
	if (pipe(pfd) != 0) {
		set_err(err, err_cap, "pipe failed: %s", strerror(errno));
		return -1;
	}
	(void)fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
	(void)fcntl(pfd[1], F_SETFD, FD_CLOEXEC);

	pid_t pid = fork();
	if (pid < 0) {
		set_err(err, err_cap, "fork failed: %s", strerror(errno));
		close(pfd[0]);
		close(pfd[1]);
		return -1;
	}
	if (pid == 0) {
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			close(devnull);
		}
		dup2(pfd[1], STDOUT_FILENO);
		dup2(pfd[1], STDERR_FILENO);
		close(pfd[0]);
		close(pfd[1]);
		// POSIX execvp signature takes non-const char *const *.
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		char eb[256];
		int elen = snprintf(eb, sizeof(eb), "execvp(%s): %s\n", argv[0], strerror(errno));
		if (elen > 0) {
			ssize_t wr = write(STDERR_FILENO, eb, (size_t)(elen < (int)sizeof(eb) ? elen : (int)sizeof(eb) - 1));
			(void)wr;
		}
		_exit(127);
	}

	close(pfd[1]);
	char out_buf[512];
	size_t out_len = 0;
	for (;;) {
		char chunk[256];
		ssize_t r = read(pfd[0], chunk, sizeof(chunk));
		if (r < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (r == 0) break;
		if (out_len + 1 < sizeof(out_buf)) {
			size_t room = sizeof(out_buf) - 1 - out_len;
			size_t take = (size_t)r < room ? (size_t)r : room;
			memcpy(out_buf + out_len, chunk, take);
			out_len += take;
		}
	}
	close(pfd[0]);
	out_buf[out_len] = '\0';
	while (out_len > 0 && (out_buf[out_len - 1] == '\n' || out_buf[out_len - 1] == '\r')) {
		out_buf[--out_len] = '\0';
	}

	int status = 0;
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) {
			set_err(err, err_cap, "waitpid failed: %s", strerror(errno));
			return -1;
		}
	}

	if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 0;

	int code = WIFEXITED(status) ? WEXITSTATUS(status) : (WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1);
	if (out_len > 0) {
		set_err(err, err_cap, "%s exited %d: %s", argv[0], code, out_buf);
	} else {
		set_err(err, err_cap, "%s exited %d", argv[0], code);
	}
	return -1;
}

int hw_env_overlay_prepare_dirs(const hw_env_record *rec, char *err, size_t err_cap) {
	if (!rec) {
		set_err(err, err_cap, "null env record");
		return -1;
	}
	const char *dirs[4] = {rec->upper_dir, rec->work_dir, rec->merged_dir, rec->snapshots_dir};
	for (size_t i = 0; i < 4; i++) {
		if (!dirs[i] || !dirs[i][0]) {
			set_err(err, err_cap, "missing overlay directory path");
			return -1;
		}
		if (mkdir_p(dirs[i], 0755) != 0) {
			set_err(err, err_cap, "mkdir -p %s failed: %s", dirs[i], strerror(errno));
			return -1;
		}
	}
	return 0;
}

int hw_env_overlay_build_mount_argv(const hw_env_record *rec, char *opt_buf, size_t opt_cap, const char *argv_out[16]) {
	if (!rec || !opt_buf || opt_cap == 0 || !argv_out) return -1;
	if (!rec->rootfs_dir[0] || !rec->upper_dir[0] || !rec->work_dir[0] || !rec->merged_dir[0]) return -1;

	static const char p1[] = "lowerdir=";
	static const char p2[] = ",upperdir=";
	static const char p3[] = ",workdir=";
	size_t l1 = strlen(rec->rootfs_dir);
	size_t l2 = strlen(rec->upper_dir);
	size_t l3 = strlen(rec->work_dir);
	size_t fixed = (sizeof(p1) - 1) + (sizeof(p2) - 1) + (sizeof(p3) - 1);
	if (l1 >= opt_cap || l2 >= opt_cap - l1 || l3 >= opt_cap - l1 - l2 || fixed >= opt_cap - l1 - l2 - l3) return -1;
	char *d = opt_buf;
	memcpy(d, p1, sizeof(p1) - 1);
	d += sizeof(p1) - 1;
	memcpy(d, rec->rootfs_dir, l1);
	d += l1;
	memcpy(d, p2, sizeof(p2) - 1);
	d += sizeof(p2) - 1;
	memcpy(d, rec->upper_dir, l2);
	d += l2;
	memcpy(d, p3, sizeof(p3) - 1);
	d += sizeof(p3) - 1;
	memcpy(d, rec->work_dir, l3);
	d += l3;
	*d = '\0';

	argv_out[0] = "fuse-overlayfs";
	argv_out[1] = "-o";
	argv_out[2] = opt_buf;
	argv_out[3] = rec->merged_dir;
	argv_out[4] = NULL;
	return 4;
}

int hw_env_overlay_mount(const hw_env_record *rec, char *err, size_t err_cap) {
	if (!rec) {
		set_err(err, err_cap, "null env record");
		return -1;
	}
	if (!dir_exists(rec->rootfs_dir)) return 0;
	if (path_is_mounted(rec->merged_dir)) return 0;
	if (hw_env_overlay_prepare_dirs(rec, err, err_cap) != 0) return -1;

	char opt_buf[2048];
	const char *argv[16];
	if (hw_env_overlay_build_mount_argv(rec, opt_buf, sizeof(opt_buf), argv) < 0) {
		set_err(err, err_cap, "failed to build fuse-overlayfs argv");
		return -1;
	}
	return run_argv(argv, err, err_cap);
}

int hw_env_overlay_unmount(const hw_env_record *rec, char *err, size_t err_cap) {
	if (!rec) {
		set_err(err, err_cap, "null env record");
		return -1;
	}
	if (!path_is_mounted(rec->merged_dir)) return 0;

	const char *argv[4] = {"fusermount3", "-u", rec->merged_dir, NULL};
	return run_argv(argv, err, err_cap);
}

int hw_env_overlay_snapshot_create(const hw_env_record *rec, const char *snap_name, char *snap_path_out,
                                   size_t snap_path_cap, uint64_t *bytes_out, char *err, size_t err_cap) {
	if (!rec || !hw_env_valid_ident(snap_name, HW_ENV_MAX_SNAPSHOT - 1)) {
		set_err(err, err_cap, "invalid snapshot name");
		return -1;
	}
	if (hw_env_overlay_prepare_dirs(rec, err, err_cap) != 0) return -1;

	char snap_path[HW_ENV_PATH_MAX];
	if (join_path3(snap_path, sizeof(snap_path), rec->snapshots_dir, "/", snap_name, ".tar.zst") != 0) {
		set_err(err, err_cap, "snapshot path too long");
		return -1;
	}

	const char *argv[9] = {"tar", "--zstd", "--numeric-owner", "-cf", snap_path, "-C", rec->upper_dir, ".", NULL};
	if (run_argv(argv, err, err_cap) != 0) return -1;

	char manifest_path[HW_ENV_PATH_MAX];
	if (join_path3(manifest_path, sizeof(manifest_path), rec->snapshots_dir, "/", snap_name, ".manifest.json") != 0) {
		set_err(err, err_cap, "snapshot manifest path too long");
		return -1;
	}
	if (hw_env_overlay_write_manifest(rec, manifest_path, err, err_cap) != 0) return -1;

	env_stat_fp fp;
	if (env_stat_fingerprint(snap_path, &fp) != 0) {
		set_err(err, err_cap, "stat %s failed: %s", snap_path, strerror(errno));
		return -1;
	}
	if (bytes_out) *bytes_out = fp.size;
	if (snap_path_out && snap_path_cap > 0) snprintf(snap_path_out, snap_path_cap, "%s", snap_path);
	return 0;
}

int hw_env_overlay_snapshot_restore(const hw_env_record *rec, const char *snap_name, char *err, size_t err_cap) {
	if (!rec || !hw_env_valid_ident(snap_name, HW_ENV_MAX_SNAPSHOT - 1)) {
		set_err(err, err_cap, "invalid snapshot name");
		return -1;
	}

	char snap_path[HW_ENV_PATH_MAX];
	if (join_path3(snap_path, sizeof(snap_path), rec->snapshots_dir, "/", snap_name, ".tar.zst") != 0) {
		set_err(err, err_cap, "snapshot path too long");
		return -1;
	}

	struct stat st;
	if (stat(snap_path, &st) != 0 || !S_ISREG(st.st_mode)) {
		set_err(err, err_cap, "snapshot '%s' not found at %s", snap_name, snap_path);
		return -1;
	}
	if (mkdir_p(rec->upper_dir, 0755) != 0) {
		set_err(err, err_cap, "mkdir -p %s failed: %s", rec->upper_dir, strerror(errno));
		return -1;
	}

	const char *argv[9] = {"tar", "--zstd", "--numeric-owner", "-p", "-xf", snap_path, "-C", rec->upper_dir, NULL};
	return run_argv(argv, err, err_cap);
}

static void copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t len = strlen(src);
	if (len >= cap) len = cap - 1;
	memcpy(dst, src, len);
	dst[len] = '\0';
}

static void trim_line(char *s) {
	if (!s) return;
	size_t len = strlen(s);
	while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
		s[--len] = '\0';
	}
}

static int read_first_line(const char *path, char *out, size_t cap) {
	if (!path || !out || cap == 0) return -1;
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	if (!fgets(out, (int)cap, f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	trim_line(out);
	return out[0] ? 0 : -1;
}

static int lookup_packed_ref(const char *git_dir, const char *ref, char *commit_out, size_t commit_cap) {
	char packed_path[HW_ENV_PATH_MAX + 32];
	if (join_path3(packed_path, sizeof(packed_path), git_dir, "/packed-refs", NULL, NULL) != 0) return -1;

	FILE *f = fopen(packed_path, "r");
	if (!f) return -1;
	char line[512];
	size_t ref_len = strlen(ref);
	int found = 0;
	while (fgets(line, sizeof(line), f) != NULL) {
		if (line[0] == '#' || line[0] == '^') continue;
		trim_line(line);
		char *sp = strchr(line, ' ');
		if (!sp) continue;
		*sp = '\0';
		const char *entry_ref = sp + 1;
		if (strlen(entry_ref) == ref_len && strcmp(entry_ref, ref) == 0 && line[0]) {
			copy_str(commit_out, commit_cap, line);
			found = 1;
			break;
		}
	}
	fclose(f);
	return found ? 0 : -1;
}

static void read_git_head_info(const char *repo_path, char *branch_out, size_t branch_cap, char *commit_out,
                               size_t commit_cap) {
	copy_str(branch_out, branch_cap, "unknown");
	copy_str(commit_out, commit_cap, "unknown");
	if (!repo_path || !repo_path[0]) return;

	char git_dot[HW_ENV_PATH_MAX + 16];
	if (join_path3(git_dot, sizeof(git_dot), repo_path, "/.git", NULL, NULL) != 0) return;

	char git_dir[HW_ENV_PATH_MAX + 16];
	struct stat st;
	if (stat(git_dot, &st) != 0) return;

	if (S_ISDIR(st.st_mode)) {
		copy_str(git_dir, sizeof(git_dir), git_dot);
	} else if (S_ISREG(st.st_mode)) {
		char line[HW_ENV_PATH_MAX + 32];
		if (read_first_line(git_dot, line, sizeof(line)) != 0) return;
		if (strncmp(line, "gitdir: ", 8) != 0) return;
		const char *gd = line + 8;
		if (gd[0] == '/') {
			copy_str(git_dir, sizeof(git_dir), gd);
		} else if (join_path3(git_dir, sizeof(git_dir), repo_path, "/", gd, NULL) != 0) {
			return;
		}
	} else {
		return;
	}

	char head_path[HW_ENV_PATH_MAX + 32];
	if (join_path3(head_path, sizeof(head_path), git_dir, "/HEAD", NULL, NULL) != 0) return;

	char head_line[256];
	if (read_first_line(head_path, head_line, sizeof(head_line)) != 0) return;

	if (strncmp(head_line, "ref: ", 5) == 0) {
		const char *ref = head_line + 5;
		static const char heads_prefix[] = "refs/heads/";
		if (strncmp(ref, heads_prefix, sizeof(heads_prefix) - 1) == 0) {
			copy_str(branch_out, branch_cap, ref + sizeof(heads_prefix) - 1);
		} else {
			copy_str(branch_out, branch_cap, ref);
		}

		char ref_path[HW_ENV_PATH_MAX + 160];
		if (join_path3(ref_path, sizeof(ref_path), git_dir, "/", ref, NULL) == 0) {
			char sha[128];
			if (read_first_line(ref_path, sha, sizeof(sha)) == 0) {
				copy_str(commit_out, commit_cap, sha);
				return;
			}
		}

		// Fallback for packed-refs or worktree commondir.
		if (lookup_packed_ref(git_dir, ref, commit_out, commit_cap) == 0) return;

		char commondir_file[HW_ENV_PATH_MAX + 32];
		if (join_path3(commondir_file, sizeof(commondir_file), git_dir, "/commondir", NULL, NULL) == 0) {
			char rel_common[HW_ENV_PATH_MAX];
			if (read_first_line(commondir_file, rel_common, sizeof(rel_common)) == 0) {
				char common_dir[HW_ENV_PATH_MAX + 64];
				if (rel_common[0] == '/') {
					copy_str(common_dir, sizeof(common_dir), rel_common);
				} else if (join_path3(common_dir, sizeof(common_dir), git_dir, "/", rel_common, NULL) != 0) {
					return;
				}
				if (join_path3(ref_path, sizeof(ref_path), common_dir, "/", ref, NULL) == 0) {
					char sha[128];
					if (read_first_line(ref_path, sha, sizeof(sha)) == 0) {
						copy_str(commit_out, commit_cap, sha);
						return;
					}
				}
				(void)lookup_packed_ref(common_dir, ref, commit_out, commit_cap);
			}
		}
	} else {
		copy_str(branch_out, branch_cap, "detached");
		copy_str(commit_out, commit_cap, head_line);
	}
}

static void json_append_escaped(hw_buf *out, const char *s) {
	(void)hw_buf_append_u8(out, '"');
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
		while (*p) {
			const unsigned char *run = p;
			while (*p >= 0x20 && *p != '"' && *p != '\\') p++;
			if (p > run) (void)hw_buf_append(out, run, (size_t)(p - run));
			if (!*p) break;
			unsigned char ch = *p++;
			switch (ch) {
			case '"':
				(void)hw_buf_append(out, "\\\"", 2);
				break;
			case '\\':
				(void)hw_buf_append(out, "\\\\", 2);
				break;
			case '\b':
				(void)hw_buf_append(out, "\\b", 2);
				break;
			case '\f':
				(void)hw_buf_append(out, "\\f", 2);
				break;
			case '\n':
				(void)hw_buf_append(out, "\\n", 2);
				break;
			case '\r':
				(void)hw_buf_append(out, "\\r", 2);
				break;
			case '\t':
				(void)hw_buf_append(out, "\\t", 2);
				break;
			default: {
				char esc[6] = {'\\', 'u', '0', '0', ENV_HEX_LOWER[(ch >> 4) & 0xf], ENV_HEX_LOWER[ch & 0xf]};
				(void)hw_buf_append(out, esc, sizeof(esc));
				break;
			}
			}
		}
	}
	(void)hw_buf_append_u8(out, '"');
}

static void json_kv_str(hw_buf *out, const char *key, const char *val, int comma) {
	if (comma) (void)hw_buf_append_u8(out, ',');
	json_append_escaped(out, key);
	(void)hw_buf_append_u8(out, ':');
	json_append_escaped(out, val);
}

static void json_kv_i64(hw_buf *out, const char *key, int64_t val, int comma) {
	if (comma) (void)hw_buf_append_u8(out, ',');
	json_append_escaped(out, key);
	char num[25];
	num[0] = ':';
	size_t n = fmt_i64(val, num + 1);
	(void)hw_buf_append(out, num, n + 1);
}

static int write_all(int fd, const uint8_t *data, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, data + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		off += (size_t)n;
	}
	return 0;
}

static int ensure_parent_dir(const char *path, mode_t mode) {
	const char *slash = strrchr(path, '/');
	if (!slash || slash == path) return 0;
	size_t len = (size_t)(slash - path);
	if (len >= HW_ENV_PATH_MAX) {
		errno = ENAMETOOLONG;
		return -1;
	}
	char parent[HW_ENV_PATH_MAX];
	memcpy(parent, path, len);
	parent[len] = '\0';
	return mkdir_p(parent, mode);
}

static int run_git_diff_readonly(const char *repo_path, hw_buf *out, size_t max_bytes, int *truncated_out) {
	if (truncated_out) *truncated_out = 0;
	if (!repo_path || !repo_path[0] || !out) return -1;

	char git_dot[HW_ENV_PATH_MAX + 16];
	if (join_path3(git_dot, sizeof(git_dot), repo_path, "/.git", NULL, NULL) != 0) return -1;
	struct stat st;
	if (lstat(git_dot, &st) != 0) return -1;

	int pfd[2];
	if (pipe(pfd) != 0) return -1;
	(void)fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
	(void)fcntl(pfd[1], F_SETFD, FD_CLOEXEC);

	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return -1;
	}
	if (pid == 0) {
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			close(devnull);
		}
		int devnull_w = open("/dev/null", O_WRONLY);
		if (devnull_w >= 0) {
			dup2(devnull_w, STDERR_FILENO);
			close(devnull_w);
		}
		dup2(pfd[1], STDOUT_FILENO);
		close(pfd[0]);
		close(pfd[1]);
		(void)setenv("GIT_OPTIONAL_LOCKS", "0", 1);
		const char *argv[] = {"git", "--no-optional-locks", "-C", repo_path, "diff", "--binary", "--full-index", NULL};
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		_exit(127);
	}

	close(pfd[1]);
	uint8_t chunk[ENV_MANIFEST_READ_CHUNK];
	int truncated = 0;
	for (;;) {
		ssize_t r = read(pfd[0], chunk, sizeof(chunk));
		if (r < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (r == 0) break;
		size_t avail = hw_buf_avail(out);
		if (avail < max_bytes) {
			size_t room = max_bytes - avail;
			size_t take = (size_t)r < room ? (size_t)r : room;
			if (hw_buf_append(out, chunk, take) != 0) {
				truncated = 1;
			} else if (take < (size_t)r) {
				truncated = 1;
			}
		} else {
			truncated = 1;
		}
	}
	close(pfd[0]);

	int status = 0;
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) return -1;
	}
	if (!(WIFEXITED(status) && WEXITSTATUS(status) == 0)) return -1;
	if (truncated_out) *truncated_out = truncated;
	return 0;
}

int hw_env_overlay_write_manifest(const hw_env_record *rec, const char *manifest_path, char *err, size_t err_cap) {
	if (!rec || !manifest_path || !manifest_path[0]) {
		set_err(err, err_cap, "invalid manifest arguments");
		return -1;
	}

	if (ensure_parent_dir(manifest_path, 0755) != 0) {
		set_err(err, err_cap, "mkdir parent for %s failed: %s", manifest_path, strerror(errno));
		return -1;
	}

	char branch[128];
	char commit[128];
	read_git_head_info(rec->repo_path, branch, sizeof(branch), commit, sizeof(commit));

	hw_buf diff_buf;
	hw_buf_init(&diff_buf);
	int diff_ok = 0;
	int diff_truncated = 0;
	int diff_changed = 0;
	if (rec->repo_path[0]) {
		env_stat_fp fp_before;
		env_stat_fp fp_after;
		int have_before = (env_stat_fingerprint(rec->repo_path, &fp_before) == 0);
		if (run_git_diff_readonly(rec->repo_path, &diff_buf, ENV_MANIFEST_DIFF_MAX_BYTES, &diff_truncated) == 0) {
			diff_ok = 1;
		}
		if (have_before && env_stat_fingerprint(rec->repo_path, &fp_after) == 0 && !env_stat_fp_equal(&fp_before, &fp_after)) {
			diff_changed = 1;
		}
	}

	hw_buf buf;
	hw_buf_init(&buf);
	(void)hw_buf_append_u8(&buf, '{');
	json_kv_i64(&buf, "version", 1, 0);
	json_kv_str(&buf, "id", rec->id, 1);
	json_kv_str(&buf, "owner", rec->owner, 1);
	json_kv_str(&buf, "device", rec->device, 1);
	json_kv_str(&buf, "repo", rec->repo, 1);
	json_kv_str(&buf, "repoPath", rec->repo_path, 1);
	json_kv_str(&buf, "branch", branch, 1);
	json_kv_str(&buf, "commit", commit, 1);
	if (diff_ok) {
		size_t dlen = hw_buf_avail(&diff_buf);
		json_kv_i64(&buf, "dirty", (dlen > 0 || diff_truncated) ? 1 : 0, 1);
		json_kv_i64(&buf, "diffBytes", (int64_t)dlen, 1);
		json_kv_i64(&buf, "diffTruncated", diff_truncated ? 1 : 0, 1);
		if (diff_changed) json_kv_i64(&buf, "repoChangedDuringRead", 1, 1);
	}
	hw_buf_free(&diff_buf);
	json_kv_str(&buf, "toolchain", rec->toolchain, 1);
	json_kv_str(&buf, "os", rec->os, 1);
	json_kv_str(&buf, "arch", rec->arch, 1);
	json_kv_str(&buf, "preset", rec->preset, 1);
	json_kv_i64(&buf, "slot", rec->slot, 1);
	json_kv_str(&buf, "privateIp", rec->private_ip, 1);
	json_kv_i64(&buf, "sshPort", rec->ssh_port, 1);
	json_kv_i64(&buf, "devPort", rec->dev_port, 1);
	json_kv_str(&buf, "intUrl", rec->int_url, 1);
	json_kv_str(&buf, "vibeosUrl", rec->vibeos_url, 1);
	json_kv_str(&buf, "vibeSessUrl", rec->vibe_sess_url, 1);
	json_kv_i64(&buf, "createdAt", rec->created_at, 1);
	(void)hw_buf_append_u8(&buf, '}');
	(void)hw_buf_append_u8(&buf, '\n');

	char tmp_path[HW_ENV_PATH_MAX + 32];
	int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", manifest_path, (long)getpid());
	if (n < 0 || (size_t)n >= sizeof(tmp_path)) {
		set_err(err, err_cap, "temp manifest path too long");
		hw_buf_free(&buf);
		return -1;
	}

	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) {
		set_err(err, err_cap, "open %s failed: %s", tmp_path, strerror(errno));
		hw_buf_free(&buf);
		return -1;
	}
	if (fchmod(fd, 0600) != 0 || write_all(fd, hw_buf_head(&buf), hw_buf_avail(&buf)) != 0 || fsync(fd) != 0) {
		set_err(err, err_cap, "write %s failed: %s", tmp_path, strerror(errno));
		close(fd);
		unlink(tmp_path);
		hw_buf_free(&buf);
		return -1;
	}
	close(fd);
	hw_buf_free(&buf);

	if (rename(tmp_path, manifest_path) != 0) {
		set_err(err, err_cap, "rename %s -> %s failed: %s", tmp_path, manifest_path, strerror(errno));
		unlink(tmp_path);
		return -1;
	}
	return 0;
}

static int rm_rf(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return (errno == ENOENT) ? 0 : -1;
	if (!S_ISDIR(st.st_mode)) return unlink(path);

	DIR *dir = opendir(path);
	if (!dir) return -1;
	size_t plen = strlen(path);
	int rc = 0;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		const char *name = de->d_name;
		if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) continue;
		size_t nlen = strlen(name);
		char child[HW_ENV_PATH_MAX + 256];
		if (plen + 1 + nlen >= sizeof(child)) {
			rc = -1;
			continue;
		}
		memcpy(child, path, plen);
		child[plen] = '/';
		memcpy(child + plen + 1, name, nlen + 1);
		if (de->d_type != DT_UNKNOWN) {
			if (de->d_type == DT_DIR) {
				if (rm_rf(child) != 0) rc = -1;
			} else {
				if (unlink(child) != 0 && errno != ENOENT) rc = -1;
			}
		} else {
			if (rm_rf(child) != 0) rc = -1;
		}
	}
	closedir(dir);
	if (rmdir(path) != 0) rc = -1;
	return rc;
}

int hw_env_export_bundle(const hw_env_record *rec, const char *out_tar_zst, uint64_t *bytes_out, char *err,
                         size_t err_cap) {
	if (!rec || !out_tar_zst || !out_tar_zst[0] || !rec->upper_dir[0]) {
		set_err(err, err_cap, "invalid export bundle arguments");
		return -1;
	}

	if (mkdir_p(rec->upper_dir, 0755) != 0) {
		set_err(err, err_cap, "mkdir -p %s failed: %s", rec->upper_dir, strerror(errno));
		return -1;
	}
	if (ensure_parent_dir(out_tar_zst, 0755) != 0) {
		set_err(err, err_cap, "mkdir parent for %s failed: %s", out_tar_zst, strerror(errno));
		return -1;
	}

	char stage_dir[HW_ENV_PATH_MAX];
	int n = snprintf(stage_dir, sizeof(stage_dir), "/tmp/hw_env_exp_%ld", (long)getpid());
	if (n < 0 || (size_t)n >= sizeof(stage_dir)) {
		set_err(err, err_cap, "staging path too long");
		return -1;
	}
	(void)rm_rf(stage_dir);
	if (mkdir_p(stage_dir, 0700) != 0) {
		set_err(err, err_cap, "mkdir %s failed: %s", stage_dir, strerror(errno));
		return -1;
	}

	char manifest_path[HW_ENV_PATH_MAX + 32];
	if (join_path3(manifest_path, sizeof(manifest_path), stage_dir, "/env-manifest.json", NULL, NULL) != 0) {
		(void)rm_rf(stage_dir);
		set_err(err, err_cap, "manifest staging path too long");
		return -1;
	}

	if (hw_env_overlay_write_manifest(rec, manifest_path, err, err_cap) != 0) {
		(void)rm_rf(stage_dir);
		return -1;
	}

	// Archive env-manifest.json + upper/ directly using parent of upper_dir when its basename is "upper",
	// or transform "." under upper_dir into "upper/" otherwise.
	char upper_clean[HW_ENV_PATH_MAX];
	copy_str(upper_clean, sizeof(upper_clean), rec->upper_dir);
	size_t ulen = strlen(upper_clean);
	while (ulen > 1 && upper_clean[ulen - 1] == '/') upper_clean[--ulen] = '\0';

	char *slash = strrchr(upper_clean, '/');
	int rc = -1;
	if (slash && strcmp(slash + 1, "upper") == 0) {
		char parent_dir[HW_ENV_PATH_MAX];
		if (slash == upper_clean) {
			parent_dir[0] = '/';
			parent_dir[1] = '\0';
		} else {
			size_t plen = (size_t)(slash - upper_clean);
			memcpy(parent_dir, upper_clean, plen);
			parent_dir[plen] = '\0';
		}
		const char *argv[12] = {
		    "tar",       "--zstd",  "--numeric-owner",   "-cf",  out_tar_zst, "-C",
		    stage_dir,   "env-manifest.json", "-C", parent_dir, "upper",     NULL,
		};
		rc = run_argv(argv, err, err_cap);
	} else {
		const char *argv[13] = {
		    "tar",
		    "--zstd",
		    "--numeric-owner",
		    "-cf",
		    out_tar_zst,
		    "-C",
		    stage_dir,
		    "env-manifest.json",
		    "-C",
		    upper_clean,
		    "--transform=s,^\\.,upper,",
		    ".",
		    NULL,
		};
		rc = run_argv(argv, err, err_cap);
	}

	(void)rm_rf(stage_dir);
	if (rc != 0) return -1;

	env_stat_fp fp;
	if (env_stat_fingerprint(out_tar_zst, &fp) != 0) {
		set_err(err, err_cap, "stat %s failed: %s", out_tar_zst, strerror(errno));
		return -1;
	}
	if (bytes_out) *bytes_out = fp.size;
	return 0;
}

static void skip_ws(const char **pp) {
	const char *p = *pp;
	while (ENV_WS_LUT[(unsigned char)*p]) p++;
	*pp = p;
}

static int parse_hex4(const char *p, unsigned int *val_out) {
	int8_t d0 = ENV_HEX_VAL_LUT[(unsigned char)p[0]];
	int8_t d1 = ENV_HEX_VAL_LUT[(unsigned char)p[1]];
	int8_t d2 = ENV_HEX_VAL_LUT[(unsigned char)p[2]];
	int8_t d3 = ENV_HEX_VAL_LUT[(unsigned char)p[3]];
	if ((d0 | d1 | d2 | d3) < 0) return -1;
	*val_out = ((unsigned int)d0 << 12) | ((unsigned int)d1 << 8) | ((unsigned int)d2 << 4) | (unsigned int)d3;
	return 0;
}

static int parse_json_string(const char **pp, char *dst, size_t dst_cap) {
	const char *p = *pp;
	if (*p != '"') return -1;
	p++;
	size_t w = 0;
	while (*p && *p != '"') {
		unsigned char ch = (unsigned char)*p++;
		if (ch == '\\') {
			char esc = *p++;
			if (!esc) return -1;
			switch (esc) {
			case '"':
				ch = '"';
				break;
			case '\\':
				ch = '\\';
				break;
			case '/':
				ch = '/';
				break;
			case 'b':
				ch = '\b';
				break;
			case 'f':
				ch = '\f';
				break;
			case 'n':
				ch = '\n';
				break;
			case 'r':
				ch = '\r';
				break;
			case 't':
				ch = '\t';
				break;
			case 'u': {
				unsigned int code = 0;
				if (parse_hex4(p, &code) != 0) return -1;
				p += 4;
				ch = (code < 0x80) ? (unsigned char)code : '?';
				break;
			}
			default:
				return -1;
			}
		}
		if (dst && dst_cap > 0 && w + 1 < dst_cap) dst[w++] = (char)ch;
	}
	if (*p != '"') return -1;
	if (dst && dst_cap > 0) dst[w] = '\0';
	*pp = p + 1;
	return 0;
}

static int skip_json_value(const char **pp) {
	skip_ws(pp);
	const char *p = *pp;
	if (*p == '"') return parse_json_string(pp, NULL, 0);
	if (*p == '-' || (*p >= '0' && *p <= '9')) {
		if (*p == '-') p++;
		if (!(*p >= '0' && *p <= '9')) return -1;
		while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
		*pp = p;
		return 0;
	}
	if (strncmp(p, "true", 4) == 0) {
		*pp = p + 4;
		return 0;
	}
	if (strncmp(p, "false", 5) == 0) {
		*pp = p + 5;
		return 0;
	}
	if (strncmp(p, "null", 4) == 0) {
		*pp = p + 4;
		return 0;
	}
	return -1;
}

typedef struct env_manifest_fields {
	char id[HW_ENV_ID_MAX];
	char owner[HW_ENV_USER_MAX];
	char device[HW_ENV_DEVICE_MAX];
	char repo[HW_ENV_REPO_MAX];
	char repo_path[HW_ENV_PATH_MAX];
	char toolchain[HW_ENV_TOOLCHAIN_MAX];
	char os[HW_ENV_OS_MAX];
	char arch[HW_ENV_ARCH_MAX];
	char preset[64];
} env_manifest_fields;

static int parse_manifest_json(const char *json, env_manifest_fields *out) {
	if (!json || !out) return -1;
	memset(out, 0, sizeof(*out));
	const char *p = json;
	skip_ws(&p);
	if (*p != '{') return -1;
	p++;

	for (;;) {
		skip_ws(&p);
		if (*p == '}') return 0;

		char key[64];
		if (parse_json_string(&p, key, sizeof(key)) != 0) return -1;
		skip_ws(&p);
		if (*p != ':') return -1;
		p++;
		skip_ws(&p);

		switch (key[0]) {
		case 'i':
			if (strcmp(key, "id") == 0) {
				if (parse_json_string(&p, out->id, sizeof(out->id)) != 0) return -1;
			} else if (skip_json_value(&p) != 0) {
				return -1;
			}
			break;
		case 'o':
			if (strcmp(key, "owner") == 0) {
				if (parse_json_string(&p, out->owner, sizeof(out->owner)) != 0) return -1;
			} else if (strcmp(key, "os") == 0) {
				if (parse_json_string(&p, out->os, sizeof(out->os)) != 0) return -1;
			} else if (skip_json_value(&p) != 0) {
				return -1;
			}
			break;
		case 'd':
			if (strcmp(key, "device") == 0) {
				if (parse_json_string(&p, out->device, sizeof(out->device)) != 0) return -1;
			} else if (skip_json_value(&p) != 0) {
				return -1;
			}
			break;
		case 'r':
			if (strcmp(key, "repo") == 0) {
				if (parse_json_string(&p, out->repo, sizeof(out->repo)) != 0) return -1;
			} else if (strcmp(key, "repoPath") == 0) {
				if (parse_json_string(&p, out->repo_path, sizeof(out->repo_path)) != 0) return -1;
			} else if (skip_json_value(&p) != 0) {
				return -1;
			}
			break;
		case 't':
			if (strcmp(key, "toolchain") == 0) {
				if (parse_json_string(&p, out->toolchain, sizeof(out->toolchain)) != 0) return -1;
			} else if (skip_json_value(&p) != 0) {
				return -1;
			}
			break;
		case 'a':
			if (strcmp(key, "arch") == 0) {
				if (parse_json_string(&p, out->arch, sizeof(out->arch)) != 0) return -1;
			} else if (skip_json_value(&p) != 0) {
				return -1;
			}
			break;
		case 'p':
			if (strcmp(key, "preset") == 0) {
				if (parse_json_string(&p, out->preset, sizeof(out->preset)) != 0) return -1;
			} else if (skip_json_value(&p) != 0) {
				return -1;
			}
			break;
		default:
			if (skip_json_value(&p) != 0) return -1;
			break;
		}

		skip_ws(&p);
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '}') return 0;
		return -1;
	}
}

int hw_env_import_bundle(const char *in_tar_zst, const char *override_id, hw_env_record *out, char *err,
                         size_t err_cap) {
	if (!in_tar_zst || !in_tar_zst[0]) {
		set_err(err, err_cap, "invalid import bundle path");
		return -1;
	}
	struct stat st;
	if (stat(in_tar_zst, &st) != 0 || !S_ISREG(st.st_mode)) {
		set_err(err, err_cap, "bundle '%s' not found", in_tar_zst);
		return -1;
	}

	char imp_dir[HW_ENV_PATH_MAX];
	int n = snprintf(imp_dir, sizeof(imp_dir), "/tmp/hw_env_imp_%ld", (long)getpid());
	if (n < 0 || (size_t)n >= sizeof(imp_dir)) {
		set_err(err, err_cap, "import staging path too long");
		return -1;
	}
	(void)rm_rf(imp_dir);
	if (mkdir_p(imp_dir, 0700) != 0) {
		set_err(err, err_cap, "mkdir %s failed: %s", imp_dir, strerror(errno));
		return -1;
	}

	const char *tar_argv[9] = {"tar", "--zstd", "--numeric-owner", "-p", "-xf", in_tar_zst, "-C", imp_dir, NULL};
	if (run_argv(tar_argv, err, err_cap) != 0) {
		(void)rm_rf(imp_dir);
		return -1;
	}

	char manifest_path[HW_ENV_PATH_MAX + 32];
	if (join_path3(manifest_path, sizeof(manifest_path), imp_dir, "/env-manifest.json", NULL, NULL) != 0) {
		(void)rm_rf(imp_dir);
		set_err(err, err_cap, "manifest path too long");
		return -1;
	}

	int fd = open(manifest_path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		set_err(err, err_cap, "bundle missing env-manifest.json: %s", strerror(errno));
		(void)rm_rf(imp_dir);
		return -1;
	}

	hw_buf raw;
	hw_buf_init(&raw);
	struct stat fst;
	if (fstat(fd, &fst) == 0 && S_ISREG(fst.st_mode) && fst.st_size > 0) {
		if ((uint64_t)fst.st_size > ENV_MANIFEST_MAX_BYTES) {
			set_err(err, err_cap, "env-manifest.json exceeds %u byte limit", (unsigned int)ENV_MANIFEST_MAX_BYTES);
			hw_buf_free(&raw);
			close(fd);
			(void)rm_rf(imp_dir);
			return -1;
		}
		(void)hw_buf_reserve(&raw, (size_t)fst.st_size + 1u);
	}
	for (;;) {
		size_t avail = hw_buf_avail(&raw);
		if (avail >= ENV_MANIFEST_MAX_BYTES) {
			uint8_t probe;
			ssize_t pr = read(fd, &probe, 1);
			if (pr < 0) {
				if (errno == EINTR) continue;
				set_err(err, err_cap, "read %s failed: %s", manifest_path, strerror(errno));
				hw_buf_free(&raw);
				close(fd);
				(void)rm_rf(imp_dir);
				return -1;
			}
			if (pr > 0) {
				set_err(err, err_cap, "env-manifest.json exceeds %u byte limit", (unsigned int)ENV_MANIFEST_MAX_BYTES);
				hw_buf_free(&raw);
				close(fd);
				(void)rm_rf(imp_dir);
				return -1;
			}
			break;
		}
		size_t want = ENV_MANIFEST_MAX_BYTES - avail;
		if (want > ENV_MANIFEST_READ_CHUNK) want = ENV_MANIFEST_READ_CHUNK;
		if (hw_buf_reserve(&raw, want) != 0) {
			hw_buf_free(&raw);
			close(fd);
			(void)rm_rf(imp_dir);
			set_err(err, err_cap, "out of memory");
			return -1;
		}
		ssize_t r = read(fd, hw_buf_tail(&raw), want);
		if (r < 0) {
			if (errno == EINTR) continue;
			set_err(err, err_cap, "read %s failed: %s", manifest_path, strerror(errno));
			hw_buf_free(&raw);
			close(fd);
			(void)rm_rf(imp_dir);
			return -1;
		}
		if (r == 0) break;
		hw_buf_commit(&raw, (size_t)r);
	}
	close(fd);
	if (hw_buf_append_u8(&raw, '\0') != 0) {
		hw_buf_free(&raw);
		(void)rm_rf(imp_dir);
		set_err(err, err_cap, "out of memory");
		return -1;
	}

	env_manifest_fields mf;
	int prc = parse_manifest_json((const char *)hw_buf_head(&raw), &mf);
	hw_buf_free(&raw);
	if (prc != 0) {
		set_err(err, err_cap, "invalid env-manifest.json in bundle");
		(void)rm_rf(imp_dir);
		return -1;
	}

	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	req.id = (override_id && override_id[0]) ? override_id : (mf.id[0] ? mf.id : NULL);
	req.owner = mf.owner[0] ? mf.owner : NULL;
	req.device = mf.device[0] ? mf.device : NULL;
	req.os = mf.os[0] ? mf.os : NULL;
	req.arch = mf.arch[0] ? mf.arch : NULL;
	req.preset = mf.preset[0] ? mf.preset : NULL;
	req.repo = mf.repo[0] ? mf.repo : NULL;
	req.repo_path = mf.repo_path[0] ? mf.repo_path : NULL;
	req.toolchain = mf.toolchain[0] ? mf.toolchain : NULL;

	hw_env_record rec;
	if (hw_env_registry_create(&req, &rec, err, err_cap) != 0) {
		(void)rm_rf(imp_dir);
		return -1;
	}
	if (hw_env_overlay_prepare_dirs(&rec, err, err_cap) != 0) {
		(void)rm_rf(imp_dir);
		return -1;
	}

	char src_upper[HW_ENV_PATH_MAX + 32];
	if (join_path3(src_upper, sizeof(src_upper), imp_dir, "/upper", NULL, NULL) == 0 && dir_exists(src_upper)) {
		char src_dot[HW_ENV_PATH_MAX + 40];
		if (join_path3(src_dot, sizeof(src_dot), src_upper, "/.", NULL, NULL) != 0) {
			(void)rm_rf(imp_dir);
			set_err(err, err_cap, "import upper path too long");
			return -1;
		}
		const char *cp_argv[5] = {"cp", "-a", src_dot, rec.upper_dir, NULL};
		if (run_argv(cp_argv, err, err_cap) != 0) {
			(void)rm_rf(imp_dir);
			return -1;
		}
	}

	(void)rm_rf(imp_dir);
	if (out) *out = rec;
	return 0;
}
