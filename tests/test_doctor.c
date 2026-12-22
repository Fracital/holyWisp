/*
 * tests/test_doctor.c - Unit tests for pure-C11 `holywisp doctor` and `holywisp setup`.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "npm/doctor.h"
#include "test.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static void write_file(const char *path, const void *data, size_t len, mode_t mode) {
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
	CHECK(fd >= 0, "open(%s) failed: %s", path, strerror(errno));
	ssize_t w = write(fd, data, len);
	CHECK(w == (ssize_t)len, "short write to %s", path);
	CHECK(fchmod(fd, mode) == 0, "fchmod(%s) failed", path);
	CHECK(close(fd) == 0, "close(%s) failed", path);
}

static const hw_doctor_check *find_check(const hw_doctor_report *r, const char *name) {
	for (size_t i = 0; i < r->count; i++) {
		if (strcmp(r->checks[i].name, name) == 0) return &r->checks[i];
	}
	return NULL;
}

static void join_path(char *dst, size_t cap, const char *dir, const char *rel) {
	int n = snprintf(dst, cap, "%s/%s", dir, rel);
	CHECK(n > 0 && (size_t)n < cap, "path truncated: %s/%s", dir, rel);
}

static void rm_rf_simple(const char *dir) {
	char cmd[PATH_MAX + 32];
	int n = snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
	if (n > 0 && (size_t)n < sizeof(cmd)) {
		int rc = system(cmd);
		(void)rc;
	}
}

static void test_sha256_file_known(void) {
	char tmpl[PATH_MAX];
	hw_test_tmp(tmpl, sizeof(tmpl), "hw-doc-sha");
	int fd = mkstemp(tmpl);
	CHECK(fd >= 0, "mkstemp failed");
	CHECK(write(fd, "abc", 3) == 3, "write failed");
	close(fd);

	char hex[65];
	CHECK_EQ(hw_doctor_sha256_file(tmpl, hex), 0);
	CHECK_STR(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	unlink(tmpl);
}

static void test_doctor_detects_and_setup_repairs(void) {
	char root[PATH_MAX];
	hw_test_tmp(root, sizeof(root), "hw-doctor");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");

	char user_home[PATH_MAX], home_dir[PATH_MAX], bin_dir[PATH_MAX];
	char etc_dir[PATH_MAX], shm_dir[PATH_MAX], self_bin[PATH_MAX];
	char npmrc[PATH_MAX], bad_shm[PATH_MAX], fake_pid[PATH_MAX];
	join_path(user_home, sizeof(user_home), root, "user");
	join_path(home_dir, sizeof(home_dir), root, "user/.holywisp");
	join_path(bin_dir, sizeof(bin_dir), root, "user/.local/bin");
	join_path(etc_dir, sizeof(etc_dir), root, "etc");
	join_path(shm_dir, sizeof(shm_dir), root, "shm");
	join_path(self_bin, sizeof(self_bin), root, "self-holywisp");
	join_path(npmrc, sizeof(npmrc), user_home, ".npmrc");
	join_path(bad_shm, sizeof(bad_shm), shm_dir, "holywisp-test-stale");
	join_path(fake_pid, sizeof(fake_pid), root, "holywisp.pid");

	CHECK(mkdir(user_home, 0755) == 0, "mkdir user_home");
	CHECK(mkdir(etc_dir, 0755) == 0, "mkdir etc_dir");
	CHECK(mkdir(shm_dir, 0755) == 0, "mkdir shm_dir");

	const char *bin_payload = "#!/bin/sh\necho fake\n";
	write_file(self_bin, bin_payload, strlen(bin_payload), 0755);

	const char *tok = "//pm.eli.gift/:_authToken=secret-test-token\n";
	write_file(npmrc, tok, strlen(tok), 0644);

	const char *garbage = "BAD!MAGIC!HEADER";
	write_file(bad_shm, garbage, strlen(garbage), 0600);

	hw_doctor_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.user_home = user_home;
	opts.home_dir = home_dir;
	opts.bin_dir = bin_dir;
	opts.etc_dir = etc_dir;
	opts.shm_dir = shm_dir;
	opts.self_bin = self_bin;
	opts.path_env = bin_dir;
	opts.pid_file = fake_pid;
	opts.offline = 1;
	opts.skip_system_probes = 1;
	opts.is_server_override = 0;

	/* 1. doctor detects broken items without changing anything. */
	hw_doctor_report r1;
	CHECK_EQ(hw_doctor_run(&opts, &r1), 1);
	CHECK(r1.failed >= 4, "expected at least 4 failures, got %d", r1.failed);
	CHECK_EQ(find_check(&r1, "binary")->status, HW_CHECK_FAIL);
	CHECK_EQ(find_check(&r1, "mcp-shim")->status, HW_CHECK_FAIL);
	CHECK_EQ(find_check(&r1, "npmrc")->status, HW_CHECK_FAIL);
	CHECK_EQ(find_check(&r1, "config")->status, HW_CHECK_FAIL);
	CHECK_EQ(find_check(&r1, "shm-arena")->status, HW_CHECK_FAIL);
	CHECK_EQ(find_check(&r1, "registry")->status, HW_CHECK_SKIP);

	/* Verify doctor did NOT modify .npmrc mode or remove stale shm. */
	struct stat st;
	CHECK(stat(npmrc, &st) == 0, "stat npmrc");
	CHECK_EQ(st.st_mode & 0777, 0644);
	CHECK(stat(bad_shm, &st) == 0, "doctor must not remove bad_shm");

	/* 2. setup repairs everything safely. */
	hw_doctor_report r2;
	CHECK_EQ(hw_setup_run(&opts, &r2), 0);
	CHECK_EQ(r2.failed, 0);
	CHECK_EQ(find_check(&r2, "binary")->status, HW_CHECK_FIXED);
	CHECK_EQ(find_check(&r2, "mcp-shim")->status, HW_CHECK_FIXED);
	CHECK_EQ(find_check(&r2, "npmrc")->status, HW_CHECK_FIXED);
	CHECK_EQ(find_check(&r2, "config")->status, HW_CHECK_FIXED);
	CHECK_EQ(find_check(&r2, "shm-arena")->status, HW_CHECK_FIXED);

	CHECK(stat(npmrc, &st) == 0, "stat npmrc after setup");
	CHECK_EQ(st.st_mode & 0777, 0600);
	CHECK(stat(bad_shm, &st) != 0, "stale shm should be removed");

	/* 3. Second setup is an exact no-op. */
	hw_doctor_report r3;
	CHECK_EQ(hw_setup_run(&opts, &r3), 0);
	CHECK_EQ(r3.failed, 0);
	CHECK_EQ(r3.fixed, 0);

	/* 4. doctor now passes completely and emits valid JSON. */
	hw_doctor_report r4;
	CHECK_EQ(hw_doctor_run(&opts, &r4), 0);
	CHECK_EQ(r4.failed, 0);

	char json_buf[8192];
	FILE *mem = fmemopen(json_buf, sizeof(json_buf), "w");
	CHECK(mem != NULL, "fmemopen failed");
	hw_doctor_print(&r4, "doctor", 1, mem);
	fclose(mem);
	CHECK(hw_test_json_valid(json_buf), "invalid JSON: %s", json_buf);

	/* 5. Replace mcp-shim with a legacy Node shim; doctor flags it, setup replaces it. */
	char shim_path[PATH_MAX];
	join_path(shim_path, sizeof(shim_path), bin_dir, "holywisp-mcp");
	const char *node_shim = "#!/bin/sh\nexec node /opt/holyWisp/mcp/server.mjs \"$@\"\n";
	write_file(shim_path, node_shim, strlen(node_shim), 0755);

	hw_doctor_report r5;
	CHECK_EQ(hw_doctor_run(&opts, &r5), 1);
	CHECK_EQ(find_check(&r5, "mcp-shim")->status, HW_CHECK_FAIL);

	hw_doctor_report r6;
	CHECK_EQ(hw_setup_run(&opts, &r6), 0);
	CHECK_EQ(find_check(&r6, "mcp-shim")->status, HW_CHECK_FIXED);

	/* 6. Valid HWSM ABI-1 shm header passes doctor. */
	uint8_t valid_hdr[16];
	memset(valid_hdr, 0, sizeof(valid_hdr));
	valid_hdr[0] = 'M';
	valid_hdr[1] = 'S';
	valid_hdr[2] = 'W';
	valid_hdr[3] = 'H'; /* LE 0x4857534D */
	valid_hdr[4] = 1;
	char good_shm[PATH_MAX];
	join_path(good_shm, sizeof(good_shm), shm_dir, "holywisp-test-good");
	write_file(good_shm, valid_hdr, sizeof(valid_hdr), 0600);

	hw_doctor_report r7;
	CHECK_EQ(hw_doctor_run(&opts, &r7), 0);
	CHECK_EQ(find_check(&r7, "shm-arena")->status, HW_CHECK_PASS);

	rm_rf_simple(root);
}

int main(void) {
	RUN(test_sha256_file_known);
	RUN(test_doctor_detects_and_setup_repairs);
	return 0;
}
