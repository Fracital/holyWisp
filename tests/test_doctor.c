/*
 * tests/test_doctor.c - Unit tests for pure-C11 `holywisp doctor` and `holywisp setup`.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "npm/doctor.h"
#include "test.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <utime.h>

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

	/* A Node-era ~/.holywisp/mcp tree and a Node holywisp shim, as the old installer left them. */
	char mcp_dir[PATH_MAX], mcp_lib[PATH_MAX], mcp_cli[PATH_MAX], mcp_deep[PATH_MAX], main_shim[PATH_MAX];
	join_path(mcp_dir, sizeof(mcp_dir), home_dir, "mcp");
	join_path(mcp_lib, sizeof(mcp_lib), home_dir, "mcp/lib");
	join_path(mcp_cli, sizeof(mcp_cli), home_dir, "mcp/cli.mjs");
	join_path(mcp_deep, sizeof(mcp_deep), home_dir, "mcp/lib/updater.mjs");
	join_path(main_shim, sizeof(main_shim), bin_dir, "holywisp");
	CHECK(mkdir(mcp_dir, 0755) == 0, "mkdir mcp");
	CHECK(mkdir(mcp_lib, 0755) == 0, "mkdir mcp/lib");
	write_file(mcp_cli, "x\n", 2, 0644);
	write_file(mcp_deep, "x\n", 2, 0644);
	const char *node_main = "#!/bin/sh\nexec \"${HOLYWISP_NODE_BIN:-node}\" '/home/u/.holywisp/mcp/cli.mjs' \"$@\"\n";
	write_file(main_shim, node_main, strlen(node_main), 0755);

	hw_doctor_report r5;
	CHECK_EQ(hw_doctor_run(&opts, &r5), 1);
	CHECK_EQ(find_check(&r5, "mcp-shim")->status, HW_CHECK_FAIL);
	CHECK_EQ(find_check(&r5, "node-tree")->status, HW_CHECK_FAIL);
	CHECK(stat(mcp_cli, &st) == 0, "doctor must not remove the stale tree");

	hw_doctor_report r6;
	CHECK_EQ(hw_setup_run(&opts, &r6), 0);
	CHECK_EQ(find_check(&r6, "mcp-shim")->status, HW_CHECK_FIXED);
	CHECK_EQ(find_check(&r6, "node-tree")->status, HW_CHECK_FIXED);
	CHECK(stat(mcp_dir, &st) != 0, "setup must remove the stale Node tree");

	/* Neither generated shim may mention node, npm, cli.mjs or HOLYWISP_NODE_BIN; both exec the native binary. */
	const char *shims[2] = {main_shim, shim_path};
	for (int i = 0; i < 2; i++) {
		char body[4096];
		int fd = open(shims[i], O_RDONLY);
		CHECK(fd >= 0, "open %s", shims[i]);
		ssize_t n = read(fd, body, sizeof(body) - 1);
		CHECK(n > 0, "read %s", shims[i]);
		close(fd);
		body[n] = '\0';
		CHECK(strstr(body, "node") == NULL, "shim %s mentions node: %s", shims[i], body);
		CHECK(strstr(body, "npm") == NULL, "shim %s mentions npm: %s", shims[i], body);
		CHECK(strstr(body, "cli.mjs") == NULL, "shim %s mentions cli.mjs: %s", shims[i], body);
		CHECK(strstr(body, "HOLYWISP_NODE_BIN") == NULL, "shim %s mentions HOLYWISP_NODE_BIN", shims[i]);
		CHECK(strstr(body, "/bin/holywisp-bin'") != NULL, "shim %s must exec the native holywisp-bin: %s", shims[i],
		      body);
	}

	/* A holywisp-bin from an older release: doctor fails and names the fix, setup replaces it. */
	char native_path[PATH_MAX];
	join_path(native_path, sizeof(native_path), home_dir, "bin/holywisp-bin");
	const char *stale_bin = "#!/bin/sh\necho 'holywisp version 0.0.1'\n";
	write_file(native_path, stale_bin, strlen(stale_bin), 0755);
	struct utimbuf stale_tb;
	stale_tb.actime = 1700000000;
	stale_tb.modtime = 1700000000;
	CHECK_EQ(utime(native_path, &stale_tb), 0);
	hw_doctor_report r8;
	CHECK_EQ(hw_doctor_run(&opts, &r8), 1);
	CHECK_EQ(find_check(&r8, "installed-binary")->status, HW_CHECK_FAIL);
	CHECK(strstr(find_check(&r8, "installed-binary")->detail, "install.sh") != NULL, "fix instruction missing: %s",
	      find_check(&r8, "installed-binary")->detail);
	hw_doctor_report r9;
	CHECK_EQ(hw_setup_run(&opts, &r9), 0);
	CHECK_EQ(find_check(&r9, "binary")->status, HW_CHECK_FIXED);
	hw_doctor_report r10;
	CHECK_EQ(hw_doctor_run(&opts, &r10), 0);

	/* A holywisp earlier on PATH than the installed shim is reported. */
	char shadow_dir[PATH_MAX], shadow_bin[PATH_MAX], shadow_path[PATH_MAX * 2 + 2];
	join_path(shadow_dir, sizeof(shadow_dir), root, "shadow");
	join_path(shadow_bin, sizeof(shadow_bin), shadow_dir, "holywisp");
	CHECK(mkdir(shadow_dir, 0755) == 0, "mkdir shadow");
	write_file(shadow_bin, "#!/bin/sh\n", 10, 0755);
	snprintf(shadow_path, sizeof(shadow_path), "%s:%s", shadow_dir, bin_dir);
	const char *saved_path = opts.path_env;
	opts.path_env = shadow_path;
	hw_doctor_report r11;
	CHECK_EQ(hw_doctor_run(&opts, &r11), 1);
	CHECK_EQ(find_check(&r11, "path-shadow")->status, HW_CHECK_FAIL);
	CHECK(strstr(find_check(&r11, "path-shadow")->detail, shadow_bin) != NULL, "names the shadow: %s",
	      find_check(&r11, "path-shadow")->detail);
	opts.path_env = saved_path;
	hw_doctor_report r12;
	CHECK_EQ(hw_doctor_run(&opts, &r12), 0);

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

static void test_elf_needed_check_and_text(void) {
	char missing[256], hint[160];
#if defined(__linux__)
	/* This test binary is a dynamic ELF whose libraries all resolve here. */
	CHECK_EQ(hw_doctor_elf_needed_check("/proc/self/exe", missing, sizeof(missing), hint, sizeof(hint)), 0);
	CHECK_STR(missing, "");
#endif
	/* A shell script is not an ELF. */
	char tmpl[PATH_MAX];
	hw_test_tmp(tmpl, sizeof(tmpl), "hw-doc-elf");
	int fd = mkstemp(tmpl);
	CHECK(fd >= 0, "mkstemp failed");
	CHECK(write(fd, "#!/bin/sh\n", 10) == 10, "write failed");
	close(fd);
	CHECK_EQ(hw_doctor_elf_needed_check(tmpl, missing, sizeof(missing), hint, sizeof(hint)), -1);
	unlink(tmpl);
	CHECK_EQ(hw_doctor_elf_needed_check("/nonexistent/holywisp", missing, sizeof(missing), hint, sizeof(hint)), -1);

	char text[512];
	hw_doctor_missing_text("libcrypt.so.1", "libcrypt.so.2", text, sizeof(text));
	CHECK(strstr(text, "libcrypt.so.1 is not available on this system") != NULL, "text: %s", text);
	CHECK(strstr(text, "libxcrypt-compat is not installed") != NULL, "text: %s", text);
	CHECK(strstr(text, "this system provides libcrypt.so.2, your binary needs libcrypt.so.1") != NULL, "text: %s",
	      text);
	hw_doctor_missing_text("libfoo.so.3", "", text, sizeof(text));
	CHECK(strstr(text, "libfoo.so.3 is not available on this system") != NULL, "text: %s", text);
	CHECK(strstr(text, "provides") == NULL, "text: %s", text);
}

static void test_shim_with_missing_target_fails(void) {
	char root[PATH_MAX];
	hw_test_tmp(root, sizeof(root), "hw-doc-shim");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");
	char user_home[PATH_MAX], home_dir[PATH_MAX], bin_dir[PATH_MAX], shim[PATH_MAX], target[PATH_MAX];
	join_path(user_home, sizeof(user_home), root, "user");
	join_path(home_dir, sizeof(home_dir), root, "user/.holywisp");
	join_path(bin_dir, sizeof(bin_dir), root, "user/.local/bin");
	join_path(shim, sizeof(shim), bin_dir, "holywisp");
	join_path(target, sizeof(target), home_dir, "bin/holywisp-bin");
	CHECK(mkdir(user_home, 0755) == 0, "mkdir user_home");
	CHECK(mkdir(home_dir, 0755) == 0, "mkdir home_dir");
	char d1[PATH_MAX];
	join_path(d1, sizeof(d1), user_home, ".local");
	CHECK(mkdir(d1, 0755) == 0, "mkdir .local");
	join_path(d1, sizeof(d1), user_home, ".local/bin");
	CHECK(mkdir(d1, 0755) == 0, "mkdir .local/bin");

	char content[PATH_MAX * 2];
	int n = snprintf(content, sizeof(content), "#!/bin/sh\nexec '%s' \"$@\"\n", target);
	CHECK(n > 0 && (size_t)n < sizeof(content), "shim text");
	write_file(shim, content, (size_t)n, 0755);

	char mcp_shim[PATH_MAX];
	join_path(mcp_shim, sizeof(mcp_shim), bin_dir, "holywisp-mcp");
	int mn = snprintf(content, sizeof(content), "#!/bin/sh\nexec '%s' mcp \"$@\"\n", target);
	CHECK(mn > 0 && (size_t)mn < sizeof(content), "mcp shim text");
	write_file(mcp_shim, content, (size_t)mn, 0755);

	hw_doctor_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.user_home = user_home;
	opts.home_dir = home_dir;
	opts.bin_dir = bin_dir;
	opts.path_env = bin_dir;
	opts.offline = 1;
	opts.skip_system_probes = 1;
	opts.is_server_override = 0;
	hw_doctor_report r;
	CHECK_EQ(hw_doctor_run(&opts, &r), 1);
	const hw_doctor_check *c = find_check(&r, "binary");
	CHECK(c != NULL, "binary check missing");
	CHECK_EQ(c->status, HW_CHECK_FAIL);
	CHECK(strstr(c->detail, target) != NULL, "target path not named: %s", c->detail);
	CHECK(strstr(c->detail, "does not exist") != NULL, "reason not given: %s", c->detail);
	const hw_doctor_check *mc = find_check(&r, "mcp-shim");
	CHECK(mc != NULL, "mcp-shim check missing");
	CHECK_EQ(mc->status, HW_CHECK_FAIL);
	CHECK(strstr(mc->detail, target) != NULL, "mcp target path not named: %s", mc->detail);
	CHECK(strstr(mc->detail, "does not exist") != NULL, "mcp reason not given: %s", mc->detail);
	rm_rf_simple(root);
}

static int count_backups(const char *dir, const char *prefix) {
	DIR *d = opendir(dir);
	CHECK(d != NULL, "opendir(%s) failed", dir);
	int count = 0;
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (strncmp(e->d_name, prefix, strlen(prefix)) == 0) count++;
	}
	closedir(d);
	return count;
}

static void test_setup_backs_up_stale_binary(void) {
	char root[PATH_MAX];
	hw_test_tmp(root, sizeof(root), "hw-doc-bak");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");
	char user_home[PATH_MAX], home_dir[PATH_MAX], bin_dir[PATH_MAX], native_dir[PATH_MAX], native[PATH_MAX];
	char self_bin[PATH_MAX];
	join_path(user_home, sizeof(user_home), root, "user");
	join_path(home_dir, sizeof(home_dir), root, "user/.holywisp");
	join_path(native_dir, sizeof(native_dir), home_dir, "bin");
	join_path(bin_dir, sizeof(bin_dir), root, "user/.local/bin");
	join_path(native, sizeof(native), native_dir, "holywisp-bin");
	join_path(self_bin, sizeof(self_bin), root, "self-holywisp");
	CHECK(mkdir(user_home, 0755) == 0, "mkdir user_home");
	CHECK(mkdir(home_dir, 0755) == 0, "mkdir home_dir");
	CHECK(mkdir(native_dir, 0755) == 0, "mkdir native_dir");
	write_file(native, "#!/bin/sh\necho OLD\n", 19, 0755);
	write_file(self_bin, "#!/bin/sh\necho NEW\n", 19, 0755);

	hw_doctor_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.user_home = user_home;
	opts.home_dir = home_dir;
	opts.bin_dir = bin_dir;
	opts.self_bin = self_bin;
	opts.path_env = bin_dir;
	opts.offline = 1;
	opts.skip_system_probes = 1;
	opts.is_server_override = 0;
	hw_doctor_report r;
	(void)hw_setup_run(&opts, &r);
	CHECK_EQ(count_backups(native_dir, "holywisp-bin.bak-"), 1);
	char sha_a[65], sha_b[65];
	CHECK_EQ(hw_doctor_sha256_file(native, sha_a), 0);
	CHECK_EQ(hw_doctor_sha256_file(self_bin, sha_b), 0);
	CHECK_STR(sha_a, sha_b);
	rm_rf_simple(root);
}

static void test_setup_refuses_worktree_binary(void) {
	char root[PATH_MAX];
	hw_test_tmp(root, sizeof(root), "hw-doctor-wt");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");
	char user_home[PATH_MAX], home_dir[PATH_MAX], native_dir[PATH_MAX], bin_dir[PATH_MAX];
	char native[PATH_MAX], wt_root[PATH_MAX], wt_sub[PATH_MAX], self_bin[PATH_MAX];
	join_path(user_home, sizeof(user_home), root, "user");
	join_path(home_dir, sizeof(home_dir), root, "user/.holywisp");
	join_path(native_dir, sizeof(native_dir), home_dir, "bin");
	join_path(bin_dir, sizeof(bin_dir), root, "user/.local/bin");
	join_path(native, sizeof(native), native_dir, "holywisp-bin");
	join_path(wt_root, sizeof(wt_root), root, ".worktrees");
	join_path(wt_sub, sizeof(wt_sub), wt_root, "feature-x");
	join_path(self_bin, sizeof(self_bin), wt_sub, "holywisp");
	CHECK(mkdir(user_home, 0755) == 0, "mkdir user_home");
	CHECK(mkdir(home_dir, 0755) == 0, "mkdir home_dir");
	CHECK(mkdir(native_dir, 0755) == 0, "mkdir native_dir");
	CHECK(mkdir(wt_root, 0755) == 0, "mkdir .worktrees");
	CHECK(mkdir(wt_sub, 0755) == 0, "mkdir wt_sub");
	write_file(native, "#!/bin/sh\necho MAIN\n", 20, 0755);
	write_file(self_bin, "#!/bin/sh\necho STALE_WT\n", 24, 0755);

	char sha_before[65], sha_after[65];
	CHECK_EQ(hw_doctor_sha256_file(native, sha_before), 0);

	hw_doctor_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.user_home = user_home;
	opts.home_dir = home_dir;
	opts.bin_dir = bin_dir;
	opts.self_bin = self_bin;
	opts.path_env = bin_dir;
	opts.offline = 1;
	opts.skip_system_probes = 1;
	opts.is_server_override = 0;
	hw_doctor_report r;
	(void)hw_setup_run(&opts, &r);
	CHECK_EQ(hw_doctor_sha256_file(native, sha_after), 0);
	CHECK_STR(sha_before, sha_after);
	CHECK_EQ(count_backups(native_dir, "holywisp-bin.bak-"), 0);
	rm_rf_simple(root);
}

static void test_setup_refuses_sibling_checkout_binary(void) {
	char root[PATH_MAX];
	hw_test_tmp(root, sizeof(root), "hw-doctor-sib");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");
	char user_home[PATH_MAX], home_dir[PATH_MAX], native_dir[PATH_MAX], bin_dir[PATH_MAX];
	char native[PATH_MAX], src_dir[PATH_MAX], sib_dir[PATH_MAX], self_bin[PATH_MAX];
	join_path(user_home, sizeof(user_home), root, "user");
	join_path(home_dir, sizeof(home_dir), root, "user/.holywisp");
	join_path(native_dir, sizeof(native_dir), home_dir, "bin");
	join_path(bin_dir, sizeof(bin_dir), root, "user/.local/bin");
	join_path(native, sizeof(native), native_dir, "holywisp-bin");
	join_path(src_dir, sizeof(src_dir), root, "src");
	join_path(sib_dir, sizeof(sib_dir), src_dir, "holyWisp-copy");
	join_path(self_bin, sizeof(self_bin), sib_dir, "holywisp");
	CHECK(mkdir(user_home, 0755) == 0, "mkdir user_home");
	CHECK(mkdir(home_dir, 0755) == 0, "mkdir home_dir");
	CHECK(mkdir(native_dir, 0755) == 0, "mkdir native_dir");
	CHECK(mkdir(src_dir, 0755) == 0, "mkdir src_dir");
	CHECK(mkdir(sib_dir, 0755) == 0, "mkdir sib_dir");
	write_file(native, "#!/bin/sh\necho MAIN\n", 20, 0755);
	write_file(self_bin, "#!/bin/sh\necho SIBLING\n", 23, 0755);

	char sha_before[65], sha_after[65];
	CHECK_EQ(hw_doctor_sha256_file(native, sha_before), 0);

	hw_doctor_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.user_home = user_home;
	opts.home_dir = home_dir;
	opts.bin_dir = bin_dir;
	opts.self_bin = self_bin;
	opts.path_env = bin_dir;
	opts.offline = 1;
	opts.skip_system_probes = 1;
	opts.is_server_override = 0;
	hw_doctor_report r;
	(void)hw_setup_run(&opts, &r);
	CHECK_EQ(hw_doctor_sha256_file(native, sha_after), 0);
	CHECK_STR(sha_before, sha_after);
	CHECK_EQ(count_backups(native_dir, "holywisp-bin.bak-"), 0);
	rm_rf_simple(root);
}

static void test_setup_refuses_older_binary(void) {
	char root[PATH_MAX];
	hw_test_tmp(root, sizeof(root), "hw-doctor-old");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");
	char user_home[PATH_MAX], home_dir[PATH_MAX], native_dir[PATH_MAX], bin_dir[PATH_MAX];
	char native[PATH_MAX], self_bin[PATH_MAX];
	join_path(user_home, sizeof(user_home), root, "user");
	join_path(home_dir, sizeof(home_dir), root, "user/.holywisp");
	join_path(native_dir, sizeof(native_dir), home_dir, "bin");
	join_path(bin_dir, sizeof(bin_dir), root, "user/.local/bin");
	join_path(native, sizeof(native), native_dir, "holywisp-bin");
	join_path(self_bin, sizeof(self_bin), root, "self-holywisp");
	CHECK(mkdir(user_home, 0755) == 0, "mkdir user_home");
	CHECK(mkdir(home_dir, 0755) == 0, "mkdir home_dir");
	CHECK(mkdir(native_dir, 0755) == 0, "mkdir native_dir");
	write_file(native, "#!/bin/sh\necho NEWER\n", 21, 0755);
	write_file(self_bin, "#!/bin/sh\necho OLDER\n", 21, 0755);

	struct utimbuf tb;
	tb.actime = 1700000000;
	tb.modtime = 1700000000;
	CHECK_EQ(utime(self_bin, &tb), 0);

	char sha_before[65], sha_after[65];
	CHECK_EQ(hw_doctor_sha256_file(native, sha_before), 0);

	hw_doctor_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.user_home = user_home;
	opts.home_dir = home_dir;
	opts.bin_dir = bin_dir;
	opts.self_bin = self_bin;
	opts.path_env = bin_dir;
	opts.offline = 1;
	opts.skip_system_probes = 1;
	opts.is_server_override = 0;
	hw_doctor_report r;
	(void)hw_setup_run(&opts, &r);
	CHECK_EQ(hw_doctor_sha256_file(native, sha_after), 0);
	CHECK_STR(sha_before, sha_after);
	CHECK_EQ(count_backups(native_dir, "holywisp-bin.bak-"), 0);
	rm_rf_simple(root);
}

#if defined(__linux__)
#include <elf.h>
static void test_doctor_fails_on_broken_elf_soname(void) {
	char root[PATH_MAX];
	hw_test_tmp(root, sizeof(root), "hw-doc-so");
	CHECK(mkdtemp(root) != NULL, "mkdtemp failed");
	char user_home[PATH_MAX], home_dir[PATH_MAX], bin_dir[PATH_MAX], native_dir[PATH_MAX], native[PATH_MAX];
	char shim[PATH_MAX], mcp_shim[PATH_MAX];
	join_path(user_home, sizeof(user_home), root, "user");
	join_path(home_dir, sizeof(home_dir), root, "user/.holywisp");
	join_path(native_dir, sizeof(native_dir), home_dir, "bin");
	join_path(bin_dir, sizeof(bin_dir), root, "user/.local/bin");
	join_path(native, sizeof(native), native_dir, "holywisp-bin");
	join_path(shim, sizeof(shim), bin_dir, "holywisp");
	join_path(mcp_shim, sizeof(mcp_shim), bin_dir, "holywisp-mcp");
	CHECK(mkdir(user_home, 0755) == 0, "mkdir user_home");
	CHECK(mkdir(home_dir, 0700) == 0, "mkdir home_dir");
	CHECK(mkdir(native_dir, 0755) == 0, "mkdir native_dir");
	char d1[PATH_MAX];
	join_path(d1, sizeof(d1), user_home, ".local");
	CHECK(mkdir(d1, 0755) == 0, "mkdir .local");
	CHECK(mkdir(bin_dir, 0755) == 0, "mkdir bin_dir");

	/* Copy /proc/self/exe into native, then mutate the first DT_NEEDED string in-place so it cannot resolve. */
	int sfd = open("/proc/self/exe", O_RDONLY);
	CHECK(sfd >= 0, "open /proc/self/exe");
	struct stat st;
	CHECK_EQ(fstat(sfd, &st), 0);
	size_t sz = (size_t)st.st_size;
	uint8_t *buf = malloc(sz);
	CHECK(buf != NULL, "malloc");
	size_t off = 0;
	while (off < sz) {
		ssize_t r = read(sfd, buf + off, sz - off);
		CHECK(r > 0, "read /proc/self/exe");
		off += (size_t)r;
	}
	close(sfd);

	Elf64_Ehdr *eh = (Elf64_Ehdr *)buf;
	Elf64_Phdr *ph = (Elf64_Phdr *)(buf + eh->e_phoff);
	const Elf64_Phdr *pdyn = NULL;
	for (size_t i = 0; i < eh->e_phnum; i++) {
		if (ph[i].p_type == PT_DYNAMIC) pdyn = &ph[i];
	}
	CHECK(pdyn != NULL, "test binary must have PT_DYNAMIC");
	Elf64_Dyn *dyn = (Elf64_Dyn *)(buf + pdyn->p_offset);
	size_t ndyn = (size_t)(pdyn->p_filesz / sizeof(Elf64_Dyn));
	uint64_t strtab_va = 0, strsz = 0;
	for (size_t i = 0; i < ndyn && dyn[i].d_tag != DT_NULL; i++) {
		if (dyn[i].d_tag == DT_STRTAB) strtab_va = dyn[i].d_un.d_ptr;
		if (dyn[i].d_tag == DT_STRSZ) strsz = dyn[i].d_un.d_val;
	}
	size_t strtab_off = 0;
	for (size_t i = 0; i < eh->e_phnum; i++) {
		if (ph[i].p_type == PT_LOAD && strtab_va >= ph[i].p_vaddr && strtab_va < ph[i].p_vaddr + ph[i].p_filesz) {
			strtab_off = (size_t)(ph[i].p_offset + (strtab_va - ph[i].p_vaddr));
			break;
		}
	}
	CHECK(strtab_off > 0 && strtab_off + strsz <= sz, "strtab_off");
	int patched = 0;
	for (size_t i = 0; i < ndyn && dyn[i].d_tag != DT_NULL; i++) {
		if (dyn[i].d_tag == DT_NEEDED && dyn[i].d_un.d_val < strsz) {
			char *name = (char *)(buf + strtab_off + dyn[i].d_un.d_val);
			if (strlen(name) >= 6) {
				memcpy(name, "libzz!", 6);
				patched = 1;
				break;
			}
		}
	}
	CHECK(patched == 1, "patched DT_NEEDED");
	write_file(native, buf, sz, 0755);
	free(buf);

	char content[PATH_MAX * 2];
	int n = snprintf(content, sizeof(content), "#!/bin/sh\nexec '%s' \"$@\"\n", native);
	write_file(shim, content, (size_t)n, 0755);
	n = snprintf(content, sizeof(content), "#!/bin/sh\nexec '%s' mcp \"$@\"\n", native);
	write_file(mcp_shim, content, (size_t)n, 0755);

	hw_doctor_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.user_home = user_home;
	opts.home_dir = home_dir;
	opts.bin_dir = bin_dir;
	opts.path_env = bin_dir;
	opts.self_bin = native;
	opts.offline = 1;
	opts.skip_system_probes = 1;
	opts.is_server_override = 0;

	hw_doctor_report r;
	CHECK_EQ(hw_doctor_run(&opts, &r), 1);
	const hw_doctor_check *c = find_check(&r, "shared-libs");
	CHECK(c != NULL, "shared-libs check missing");
	CHECK_EQ(c->status, HW_CHECK_FAIL);
	CHECK(strstr(c->detail, "is not available on this system") != NULL, "plain-words message missing: %s", c->detail);
	rm_rf_simple(root);
}
#endif

int main(void) {
	RUN(test_sha256_file_known);
	RUN(test_doctor_detects_and_setup_repairs);
	RUN(test_elf_needed_check_and_text);
	RUN(test_shim_with_missing_target_fails);
	RUN(test_setup_backs_up_stale_binary);
	RUN(test_setup_refuses_worktree_binary);
	RUN(test_setup_refuses_sibling_checkout_binary);
	RUN(test_setup_refuses_older_binary);
#if defined(__linux__)
	RUN(test_doctor_fails_on_broken_elf_soname);
#endif
	return 0;
}
