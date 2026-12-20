/*
 * tests/test_sandbox.c - verify hw_sys_clone_file and hw_sandbox_run_cmd hardening.
 */
#include "holywisp/sandbox.h"
#include "holywisp/sys.h"

#include "test.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/mount.h>
#include <sys/ptrace.h>
#include <sys/stat.h>

static const char *g_self_exe;

static void write_file_str(const char *path, const char *s, mode_t mode) {
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
	CHECK(fd >= 0, "open(%s): %s", path, strerror(errno));
	size_t len = strlen(s);
	ssize_t n = write(fd, s, len);
	CHECK_EQ(n, (ssize_t)len);
	CHECK_EQ(close(fd), 0);
}

static void read_file_str(const char *path, char *buf, size_t cap) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	CHECK(fd >= 0, "open(%s): %s", path, strerror(errno));
	ssize_t n = read(fd, buf, cap - 1);
	CHECK(n >= 0, "read(%s): %s", path, strerror(errno));
	buf[n] = '\0';
	close(fd);
}

static int count_sandbox_tmp_dirs(void) {
	DIR *d = opendir("/tmp");
	if (!d) return -1;
	int count = 0;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (strncmp(ent->d_name, "hw-sandbox-", 11) == 0) count++;
	}
	closedir(d);
	return count;
}

static void test_clone_file_ext4_and_independence(void) {
	// Test on current working directory's filesystem (ext4 on standard Linux checkouts).
	char dir_tmpl[] = ".hw-clone-test-XXXXXX";
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp in cwd: %s", strerror(errno));

	char src[PATH_MAX], dst_same[PATH_MAX], dst_diff_mode[PATH_MAX], dst_xdev[PATH_MAX];
	snprintf(src, sizeof(src), "%s/src.txt", dir);
	snprintf(dst_same, sizeof(dst_same), "%s/dst_same.txt", dir);
	snprintf(dst_diff_mode, sizeof(dst_diff_mode), "%s/dst_mode.txt", dir);

	const char *orig_data = "holywisp-clone-test-payload-0123456789";
	write_file_str(src, orig_data, 0644);

	// Clone with matching mode (0 = preserve src mode): succeeds and content matches.
	CHECK_EQ(hw_sys_clone_file(src, dst_same, 0), 0);
	char buf[128];
	read_file_str(dst_same, buf, sizeof(buf));
	CHECK_STR(buf, orig_data);

	// Existing destination must fail with EEXIST.
	errno = 0;
	CHECK_EQ(hw_sys_clone_file(src, dst_same, 0), -1);
	CHECK_EQ(errno, EEXIST);

	// Clone with DIFFERENT mode: must NOT chmod the shared src inode in place, and
	// must produce an independent copy so modifying dst leaves src intact.
	CHECK_EQ(hw_sys_clone_file(src, dst_diff_mode, 0600), 0);
	struct stat st_src, st_dst;
	CHECK_EQ(stat(src, &st_src), 0);
	CHECK_EQ(stat(dst_diff_mode, &st_dst), 0);
	CHECK_EQ(st_src.st_mode & 0777, 0644);
	CHECK_EQ(st_dst.st_mode & 0777, 0600);
	CHECK(st_src.st_ino != st_dst.st_ino, "mode-changed clone must not share inode");

	// Overwrite dst_diff_mode and verify src is completely unaffected.
	write_file_str(dst_diff_mode, "mutated-destination", 0600);
	read_file_str(src, buf, sizeof(buf));
	CHECK_STR(buf, orig_data);
	read_file_str(dst_diff_mode, buf, sizeof(buf));
	CHECK_STR(buf, "mutated-destination");

	// Cross-device / /tmp fallback clone.
	char tmp_tmpl[PATH_MAX];
	hw_test_tmp(tmp_tmpl, sizeof(tmp_tmpl), "hw-clone-xdev");
	int tfd = mkstemp(tmp_tmpl);
	CHECK(tfd >= 0, "mkstemp: %s", strerror(errno));
	close(tfd);
	unlink(tmp_tmpl);
	snprintf(dst_xdev, sizeof(dst_xdev), "%s", tmp_tmpl);

	CHECK_EQ(hw_sys_clone_file(src, dst_xdev, 0644), 0);
	read_file_str(dst_xdev, buf, sizeof(buf));
	CHECK_STR(buf, orig_data);

	// Cleanup.
	unlink(dst_xdev);
	unlink(dst_same);
	unlink(dst_diff_mode);
	unlink(src);
	rmdir(dir);
}

static void test_sandbox_available(void) {
#if defined(__linux__)
	CHECK_EQ(hw_sys_sandbox_available(), 1);
#else
	CHECK_EQ(hw_sys_sandbox_available(), 0);
#endif
}

static void test_sandbox_blocks_secret_and_cleans_up(void) {
	if (!hw_sys_sandbox_available()) return;

	char base_tmpl[] = "/tmp/hw-sbtest-XXXXXX";
	char *base = mkdtemp(base_tmpl);
	CHECK(base != NULL, "mkdtemp: %s", strerror(errno));

	char workdir[PATH_MAX], secret[PATH_MAX];
	snprintf(workdir, sizeof(workdir), "%s/work", base);
	snprintf(secret, sizeof(secret), "%s/secret.txt", base);
	CHECK_EQ(mkdir(workdir, 0755), 0);
	write_file_str(secret, "TOP_SECRET_DATA", 0600);

	int tmp_before = count_sandbox_tmp_dirs();

	hw_sandbox_opts opts;
	hw_sandbox_opts_defaults(&opts, HW_SANDBOX_STRICT);
	opts.work_dir = workdir;

	char exe_copy[PATH_MAX], secret_copy[PATH_MAX];
	snprintf(exe_copy, sizeof(exe_copy), "%s", g_self_exe);
	snprintf(secret_copy, sizeof(secret_copy), "%s", secret);
	char flag[] = "--probe-read";
	char *argv[] = {exe_copy, flag, secret_copy, NULL};

	char out[256], err_out[256], err[256];
	hw_sandbox_result res;
	int rc = hw_sandbox_run_cmd(&opts, argv, out, sizeof(out), err_out, sizeof(err_out), &res, err, sizeof(err));

	if (res.used_landlock) {
		CHECK(rc == HW_SANDBOX_ERR, "expected secret read to be denied by Landlock");
		CHECK(res.exit_code != 0, "expected non-zero exit when reading disallowed secret");
	} else {
		// Kernel lacks Landlock; still verify execution & cleanup happened cleanly.
		CHECK(rc == HW_SANDBOX_OK || rc == HW_SANDBOX_ERR, "valid return code");
	}

	int tmp_after = count_sandbox_tmp_dirs();
	CHECK_EQ(tmp_after, tmp_before);

	unlink(secret);
	rmdir(workdir);
	rmdir(base);
}

static void test_sandbox_no_fd_leak(void) {
	if (!hw_sys_sandbox_available()) return;

	char workdir_tmpl[] = "/tmp/hw-sbwork-XXXXXX";
	char *workdir = mkdtemp(workdir_tmpl);
	CHECK(workdir != NULL, "mkdtemp: %s", strerror(errno));

	// Deliberately open a descriptor WITHOUT O_CLOEXEC to verify close_range blocks inheritance.
	int pfd[2];
	CHECK_EQ(pipe(pfd), 0);
	CHECK(pfd[0] >= 3 && pfd[1] >= 3, "pipe fds >= 3");

	hw_sandbox_opts opts;
	hw_sandbox_opts_defaults(&opts, HW_SANDBOX_BUILDER);
	opts.work_dir = workdir;

	char exe_copy[PATH_MAX], fd_arg[32];
	snprintf(exe_copy, sizeof(exe_copy), "%s", g_self_exe);
	snprintf(fd_arg, sizeof(fd_arg), "%d", pfd[1]);
	char flag[] = "--probe-fd";
	char *argv[] = {exe_copy, flag, fd_arg, NULL};

	char out[256], err_out[256], err[256];
	hw_sandbox_result res;
	int rc = hw_sandbox_run_cmd(&opts, argv, out, sizeof(out), err_out, sizeof(err_out), &res, err, sizeof(err));
	CHECK(rc == HW_SANDBOX_OK, "probe-fd should exit 0 (no fd leak): err=%s stderr=%s", err, err_out);
	CHECK_EQ(res.exit_code, 0);

	close(pfd[0]);
	close(pfd[1]);
	rmdir(workdir);
}

static void test_sandbox_blocks_forbidden_syscalls(void) {
	if (!hw_sys_sandbox_available()) return;

	char workdir_tmpl[] = "/tmp/hw-sbsys-XXXXXX";
	char *workdir = mkdtemp(workdir_tmpl);
	CHECK(workdir != NULL, "mkdtemp: %s", strerror(errno));

	hw_sandbox_opts opts;
	hw_sandbox_opts_defaults(&opts, HW_SANDBOX_BUILDER);
	opts.work_dir = workdir;

	char exe_copy[PATH_MAX];
	snprintf(exe_copy, sizeof(exe_copy), "%s", g_self_exe);
	char flag[] = "--probe-syscalls";
	char *argv[] = {exe_copy, flag, NULL};

	char out[256], err_out[256], err[256];
	hw_sandbox_result res;
	int rc = hw_sandbox_run_cmd(&opts, argv, out, sizeof(out), err_out, sizeof(err_out), &res, err, sizeof(err));
	CHECK(res.used_seccomp == 1, "expected seccomp-bpf filter to be installed on Linux");
	CHECK(rc == HW_SANDBOX_OK, "forbidden syscalls must fail with EPERM: err=%s stderr=%s", err, err_out);
	CHECK_EQ(res.exit_code, 0);

	rmdir(workdir);
}

static void test_sandbox_env_scrub_and_overlay(void) {
	if (!hw_sys_sandbox_available()) return;

	char base_tmpl[] = "/tmp/hw-sbov-XXXXXX";
	char *base = mkdtemp(base_tmpl);
	CHECK(base != NULL, "mkdtemp: %s", strerror(errno));

	char lower[256], marker[PATH_MAX];
	snprintf(lower, sizeof(lower), "%s/lower", base);
	snprintf(marker, sizeof(marker), "%s/hello.txt", lower);
	CHECK_EQ(mkdir(lower, 0755), 0);
	write_file_str(marker, "overlay-ok", 0644);

	CHECK_EQ(setenv("HW_PARENT_SECRET_ENV", "should-not-leak", 1), 0);

	int tmp_before = count_sandbox_tmp_dirs();

	hw_sandbox_opts opts;
	hw_sandbox_opts_defaults(&opts, HW_SANDBOX_BUILDER);
	opts.work_dir = lower;
	opts.lower_dir = lower;

	char exe_copy[PATH_MAX];
	snprintf(exe_copy, sizeof(exe_copy), "%s", g_self_exe);
	char flag[] = "--probe-env";
	char *argv[] = {exe_copy, flag, NULL};

	char out[256], err_out[256], err[256];
	hw_sandbox_result res;
	int rc = hw_sandbox_run_cmd(&opts, argv, out, sizeof(out), err_out, sizeof(err_out), &res, err, sizeof(err));
	CHECK(rc == HW_SANDBOX_OK, "probe-env failed: err=%s stderr=%s", err, err_out);
	CHECK_EQ(res.exit_code, 0);

	int tmp_after = count_sandbox_tmp_dirs();
	CHECK_EQ(tmp_after, tmp_before);

	unsetenv("HW_PARENT_SECRET_ENV");
	unlink(marker);
	rmdir(lower);
	rmdir(base);
}

static int run_probe(int argc, char **argv) {
	if (argc >= 3 && strcmp(argv[1], "--probe-read") == 0) {
		int fd = open(argv[2], O_RDONLY);
		if (fd >= 0) {
			close(fd);
			return 0; // Bad: secret was readable!
		}
		return 42; // Good: blocked.
	}
	if (argc >= 3 && strcmp(argv[1], "--probe-fd") == 0) {
		int leaked = atoi(argv[2]);
		if (leaked >= 3 && fcntl(leaked, F_GETFD, 0) != -1) {
			fprintf(stderr, "parent fd %d leaked into child\n", leaked);
			return 1;
		}
		return 0;
	}
	if (argc >= 2 && strcmp(argv[1], "--probe-syscalls") == 0) {
		errno = 0;
		long pr = ptrace(PTRACE_TRACEME, 0, NULL, NULL);
		if (pr == 0 || errno != EPERM) {
			fprintf(stderr, "ptrace not blocked with EPERM (pr=%ld errno=%d)\n", pr, errno);
			return 1;
		}
		errno = 0;
		int mr = mount("none", "/tmp", "tmpfs", 0, NULL);
		if (mr == 0 || errno != EPERM) {
			fprintf(stderr, "mount not blocked with EPERM (mr=%d errno=%d)\n", mr, errno);
			return 2;
		}
		return 0;
	}
	if (argc >= 2 && strcmp(argv[1], "--probe-env") == 0) {
		if (getenv("HW_PARENT_SECRET_ENV") != NULL) {
			fprintf(stderr, "HW_PARENT_SECRET_ENV leaked\n");
			return 1;
		}
		if (!getenv("PATH") || !getenv("HOME") || !getenv("TMPDIR")) {
			fprintf(stderr, "required minimal env missing\n");
			return 2;
		}
		const char *lang = getenv("LANG");
		if (!lang || strcmp(lang, "C") != 0) {
			fprintf(stderr, "LANG != C\n");
			return 3;
		}
		return 0;
	}
	return -1;
}

int main(int argc, char **argv) {
	if (argc >= 2 && strncmp(argv[1], "--probe-", 8) == 0) {
		int prc = run_probe(argc, argv);
		if (prc >= 0) return prc;
	}
	g_self_exe = argv[0];
	RUN(test_clone_file_ext4_and_independence);
	RUN(test_sandbox_available);
	RUN(test_sandbox_blocks_secret_and_cleans_up);
	RUN(test_sandbox_no_fd_leak);
	RUN(test_sandbox_blocks_forbidden_syscalls);
	RUN(test_sandbox_env_scrub_and_overlay);
	return 0;
}
