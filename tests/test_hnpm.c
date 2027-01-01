/*
 * tests/test_hnpm.c - Unit tests for the zero-Node.js holywisp npm engine:
 *   lock_v3 streaming scanner + hnpm.lock.bin round-trip + byte-drift invalidation,
 *   semver resolver + overrides + GitHub codeload URLs,
 *   hardened materialize (tar-slip, dev/FIFO, escaping links, dupes, setuid strip, CAS != /tmp),
 *   fail-closed --allow-scripts,
 *   self-update Ed25519 verification + tamper/privilege rejection,
 *   audit user:device table formatting.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/ed25519_verify.h"
#include "holywisp/npm_core.h"
#include "holywisp/sha256.h"
#include "holywisp/sha512.h"

#include "../src/npm/workspace.h"
#include "test.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

/* Declarations for sibling src/npm modules */
typedef struct {
	char *path;
	char *name;
	char *version;
	char *resolved;
	char *integrity;
	uint32_t flags;
} hw_hnpm_lock_entry;

typedef struct {
	uint8_t lock_sha256[HW_SHA256_LEN];
	uint8_t pkg_sha256[HW_SHA256_LEN];
	char *root_name;
	char *root_version;
	uint32_t lockfile_version;
	hw_hnpm_lock_entry *entries;
	size_t count;
	size_t cap;
} hw_hnpm_lock;

typedef struct {
	char target[64];
	char version[64];
	char url[512];
	uint8_t sha512[HW_SHA512_LEN];
	uint8_t sig[HW_ED25519_SIG_LEN];
} hw_update_manifest;

extern void hw_hnpm_lock_free(hw_hnpm_lock *lk);
extern int hw_hnpm_lock_scan_buf(const char *json, size_t len, hw_hnpm_lock *out);
extern int hw_hnpm_lock_scan_file(const char *lock_path, const char *pkg_path, hw_hnpm_lock *out);
extern int hw_hnpm_lock_write_bin(const char *bin_path, const hw_hnpm_lock *lk);
extern int hw_hnpm_lock_read_bin(const char *bin_path, const uint8_t lock_sha[HW_SHA256_LEN],
                                 const uint8_t pkg_sha[HW_SHA256_LEN], hw_hnpm_lock *out);
extern int hw_hnpm_lock_load_cached(const char *lock_path, const char *pkg_path, const char *bin_path,
                                    hw_hnpm_lock *out, int *out_cache_hit);
extern int hw_hnpm_lock_write_v3(const char *lock_path, const hw_hnpm_lock *lk);

extern int hw_hnpm_resolve_github_spec(const char *spec, char *out_url, size_t out_cap);
extern int hw_hnpm_pick_version(const char *pkg_name, const char *req_range, const hw_semver_override *overrides,
                                size_t noverrides, const char *const *versions, size_t nversions, size_t *out_idx);
extern int hw_hnpm_build_packument_url(const char *registry, const char *pkg_name, char *out_url, size_t out_cap);
extern int hw_hnpm_parse_pkg_spec(const char *spec, const char *default_registry, char *out_name, size_t name_cap,
                                  char *out_version, size_t version_cap, char *out_registry, size_t reg_cap,
                                  int *out_explicit_reg);
extern int hw_hnpm_resolve_packument_version(const char *packument_json, const char *requested_version,
                                             char *out_resolved, size_t out_resolved_cap, char **out_ver_json,
                                             size_t *out_ver_json_len);
extern int hw_hnpm_build_search_url(const char *registry, const char *query, char *out_url, size_t out_cap);

extern int hw_hnpm_cas_root(char *out, size_t out_cap);
extern int hw_hnpm_extract_tar_gz(const uint8_t *gz, size_t gz_len, const char *dest_dir, int readonly_mode);

extern int hw_hnpm_script_allowed(const char *pkg_name, const char *const *allowlist, size_t allow_count);
extern int hw_hnpm_run_lifecycle_script(const char *pkg_name, const char *pkg_dir, const char *cmd,
                                        const char *const *allowlist, size_t allow_count, int *out_skipped);
extern int hw_hnpm_parse_allowlist(const char *csv, char **out_items, size_t max_items, size_t *out_count);

extern int hw_hnpm_update_target_valid(const char *target);
extern int hw_hnpm_update_format_msg(const hw_update_manifest *m, char *out, size_t out_cap);
extern int hw_hnpm_update_verify_artifact(const hw_update_manifest *m, const uint8_t *artifact, size_t artifact_len,
                                          const uint8_t pubkey[HW_ED25519_PUB_LEN]);
extern int hw_hnpm_update_apply_staged(const char *staged_path, const char *dest_path);

extern int hw_hnpm_format_audit_table(const char *jsonl, size_t len, FILE *out);
extern void hw_blake3_hex32(const uint8_t *data, size_t len, char out_hex[33]);
extern int hw_pm_packument_upsert_member(const char *doc, const char *section_key, const char *member_key,
                                         const char *raw_value_json, char **out_json, size_t *out_len);
extern int hw_hnpm_rewrite_pkg_json_version(const char *json, size_t len, const char *new_ver, uint8_t **out,
                                            size_t *out_len);

typedef struct {
	char registry[256];
	char auth_type[16];
	char token[512];
	char header_value[600];
	int always_auth;
	char source[128];
} hw_hnpm_auth;

extern int hw_hnpm_normalize_registry_url(const char *raw, char *out, size_t out_cap);
extern int hw_hnpm_registry_host_key(const char *registry, char *out, size_t out_cap);
extern int hw_hnpm_resolve_auth(const char *registry, const char *pkg_name, hw_hnpm_auth *out);
extern int hw_hnpm_load_token_for_registry(const char *registry, char *out, size_t out_cap);
extern int hw_hnpm_write_npmrc_auth(const char *registry, const char *token);
extern int hw_hnpm_remove_npmrc_auth(const char *registry);
extern int hw_hnpm_format_nightly_version(const char *base_ver, time_t now, const char *short_sha, char *out,
                                          size_t out_cap);
extern int hw_hnpm_pack_filter_matches(const char *pkg_json, const char *rel_path);
extern int hw_hnpm_format_publish_json(const char *registry, const char *name, const char *ver, const char *tag,
                                       int is_public, const char *sri, const char *sha1_hex, const char *tree_hex,
                                       const char *extra_json, size_t extra_len, const char *b64, size_t b64_len,
                                       size_t tgz_len, int for_npmjs, char **out_body, size_t *out_len);

static void write_tar_hdr(uint8_t *hdr, const char *name, char type, uint64_t mode, uint64_t size,
                          const char *linkname) {
	/* The tar size field is 12 bytes: 11 octal digits and a NUL, so 8 GiB - 1 at most. A larger size
	 * is a bug in the test, never a wrapped header. */
	CHECK(size <= 077777777777ULL, "tar size %llu does not fit an 11 digit octal field", (unsigned long long)size);
	memset(hdr, 0, 512);
	snprintf((char *)hdr, 100, "%s", name);
	snprintf((char *)(hdr + 100), 8, "%07llo", (unsigned long long)mode);
	snprintf((char *)(hdr + 108), 8, "0000000");
	snprintf((char *)(hdr + 116), 8, "0000000");
	snprintf((char *)(hdr + 124), 12, "%011llo", (unsigned long long)(size & 077777777777ULL));
	snprintf((char *)(hdr + 136), 12, "00000000000");
	memset(hdr + 148, ' ', 8);
	hdr[156] = (uint8_t)type;
	if (linkname) snprintf((char *)(hdr + 157), 100, "%s", linkname);
	memcpy(hdr + 257, "ustar", 5);
	hdr[263] = '0';
	hdr[264] = '0';
	unsigned int sum = 0;
	for (size_t i = 0; i < 512; i++) sum += hdr[i];
	snprintf((char *)(hdr + 148), 8, "%06o", sum);
}

static int build_single_tar_gz(const char *name, char type, uint64_t mode, const char *body, const char *linkname,
                               uint8_t **out_gz, size_t *out_len) {
	size_t blen = body ? strlen(body) : 0;
	size_t padded = (blen + 511u) & ~(size_t)511u;
	size_t tar_len = 512u + padded + 1024u;
	uint8_t *tar = calloc(1, tar_len);
	if (!tar) return -1;
	write_tar_hdr(tar, name, type, mode, blen, linkname);
	if (blen > 0) memcpy(tar + 512, body, blen);
	int rc = hw_gz_write_member(tar, tar_len, 0, out_gz, out_len);
	free(tar);
	return rc;
}

static int build_dup_tar_gz(const char *name, uint8_t **out_gz, size_t *out_len) {
	size_t tar_len = 512u * 4u + 1024u;
	uint8_t *tar = calloc(1, tar_len);
	if (!tar) return -1;
	write_tar_hdr(tar, name, '0', 0644, 1, NULL);
	tar[512] = 'a';
	write_tar_hdr(tar + 1024, name, '0', 0644, 1, NULL);
	tar[1536] = 'b';
	int rc = hw_gz_write_member(tar, tar_len, 0, out_gz, out_len);
	free(tar);
	return rc;
}

static void test_lock_v3_roundtrip_and_invalidation(void) {
	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hnpm-lk");
	CHECK(mkdtemp(dir_tmpl) != NULL, "mkdtemp");

	char lock_path[256], pkg_path[256], bin_path[256], canon_path[256];
	snprintf(lock_path, sizeof(lock_path), "%s/package-lock.json", dir_tmpl);
	snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", dir_tmpl);
	snprintf(bin_path, sizeof(bin_path), "%s/hnpm.lock.bin", dir_tmpl);
	snprintf(canon_path, sizeof(canon_path), "%s/canon.json", dir_tmpl);

	const char *sample_lock = "{\n"
	                          "  \"name\": \"demo-app\",\n"
	                          "  \"version\": \"1.2.3\",\n"
	                          "  \"lockfileVersion\": 3,\n"
	                          "  \"requires\": true,\n"
	                          "  \"packages\": {\n"
	                          "    \"\": { \"name\": \"demo-app\", \"version\": \"1.2.3\" },\n"
	                          "    \"node_modules/@scope/foo\": {\n"
	                          "      \"version\": \"2.0.0\",\n"
	                          "      \"resolved\": \"https://pm.eli.gift/@scope/foo/-/foo-2.0.0.tgz\",\n"
	                          "      \"integrity\": \"sha512-abc==\",\n"
	                          "      \"dev\": true,\n"
	                          "      \"hasInstallScript\": true\n"
	                          "    },\n"
	                          "    \"node_modules/bar\": { \"version\": \"0.9.1\" }\n"
	                          "  }\n"
	                          "}\n";
	const char *sample_pkg = "{\"name\":\"demo-app\",\"version\":\"1.2.3\"}\n";

	FILE *f = fopen(lock_path, "w");
	CHECK(f != NULL, "open lock");
	fputs(sample_lock, f);
	fclose(f);
	f = fopen(pkg_path, "w");
	CHECK(f != NULL, "open pkg");
	fputs(sample_pkg, f);
	fclose(f);

	hw_hnpm_lock lk;
	int hit = -1;
	CHECK_EQ(hw_hnpm_lock_load_cached(lock_path, pkg_path, bin_path, &lk, &hit), 0);
	CHECK_EQ(hit, 0);
	CHECK_EQ(lk.count, 2);
	CHECK_STR(lk.root_name, "demo-app");
	CHECK_STR(lk.entries[0].name, "@scope/foo");
	CHECK_STR(lk.entries[0].version, "2.0.0");
	CHECK_EQ(hw_hnpm_lock_write_v3(canon_path, &lk), 0);
	hw_hnpm_lock_free(&lk);

	/* Second load must hit hnpm.lock.bin cache. */
	CHECK_EQ(hw_hnpm_lock_load_cached(lock_path, pkg_path, bin_path, &lk, &hit), 0);
	CHECK_EQ(hit, 1);
	CHECK_EQ(lk.count, 2);
	hw_hnpm_lock_free(&lk);

	/* Single-byte drift in package.json must auto-invalidate hnpm.lock.bin. */
	f = fopen(pkg_path, "w");
	CHECK(f != NULL, "open pkg2");
	fputs("{\"name\":\"demo-app\",\"version\":\"1.2.4\"}\n", f);
	fclose(f);
	CHECK_EQ(hw_hnpm_lock_load_cached(lock_path, pkg_path, bin_path, &lk, &hit), 0);
	CHECK_EQ(hit, 0);
	hw_hnpm_lock_free(&lk);

	/* Verify canonical writer output re-scans cleanly. */
	CHECK_EQ(hw_hnpm_lock_scan_file(canon_path, pkg_path, &lk), 0);
	CHECK_EQ(lk.count, 2);
	CHECK_STR(lk.entries[0].path, "node_modules/@scope/foo");
	CHECK_STR(lk.entries[1].path, "node_modules/bar");
	hw_hnpm_lock_free(&lk);

	/* Also smoke-scan real lockfiles if present on this dev machine. */
	const char *real_locks[] = {
	    "/home/dev/src/powermouse/package-lock.json",
	    "/home/dev/src/Fracital/package-lock.json",
	    "/home/dev/src/SystemYA/package-lock.json",
	};
	for (size_t i = 0; i < 3; i++) {
		if (access(real_locks[i], R_OK) == 0) {
			CHECK_EQ(hw_hnpm_lock_scan_file(real_locks[i], NULL, &lk), 0);
			CHECK(lk.count > 10, "real lock %s should have packages", real_locks[i]);
			hw_hnpm_lock_free(&lk);
		}
	}

	unlink(lock_path);
	unlink(pkg_path);
	unlink(bin_path);
	unlink(canon_path);
	rmdir(dir_tmpl);
	printf("ok lock_v3_roundtrip_and_invalidation\n");
	fflush(stdout);
}

static void test_resolver_semver_overrides_and_github(void) {
	char url[256];
	CHECK_EQ(hw_hnpm_resolve_github_spec("github:Fracital/EpoxyTransport#75741326", url, sizeof(url)), 0);
	CHECK_STR(url, "https://codeload.github.com/Fracital/EpoxyTransport/tar.gz/75741326");

	CHECK_EQ(hw_hnpm_resolve_github_spec("git+https://github.com/Fracital/EpoxyTransport.git#abc123", url, sizeof(url)),
	         0);
	CHECK_STR(url, "https://codeload.github.com/Fracital/EpoxyTransport/tar.gz/abc123");

	CHECK_EQ(hw_hnpm_resolve_github_spec("github:../evil/repo#main", url, sizeof(url)), -1);
	CHECK_EQ(hw_hnpm_resolve_github_spec("https://evil.example/a/b", url, sizeof(url)), -1);

	const char *vers[] = {"1.0.0", "1.2.0", "1.5.3", "2.0.0"};
	size_t idx = 99;
	CHECK_EQ(hw_hnpm_pick_version("lodash", "^1.0.0", NULL, 0, vers, 4, &idx), 0);
	CHECK_EQ(idx, 2);

	hw_semver_override ov[] = {{"lodash", "^1.0.0", "2.0.0"}};
	CHECK_EQ(hw_hnpm_pick_version("lodash", "^1.0.0", ov, 1, vers, 4, &idx), 0);
	CHECK_EQ(idx, 3);

	CHECK_EQ(hw_hnpm_build_packument_url("https://pm.eli.gift/", "@scope/pkg", url, sizeof(url)), 0);
	CHECK_STR(url, "https://pm.eli.gift/@scope%2Fpkg");

	CHECK_EQ(hw_hnpm_build_search_url("https://pm.eli.gift/", "foo & bar#baz?x=1", url, sizeof(url)), 0);
	CHECK_STR(url, "https://pm.eli.gift/-/v1/search?text=foo%20%26%20bar%23baz%3Fx%3D1");

	printf("ok resolver_semver_overrides_and_github\n");
	fflush(stdout);
}

static void test_materialize_hardening(void) {
	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hnpm-mat");
	CHECK(mkdtemp(dir_tmpl) != NULL, "mkdtemp");

	uint8_t *gz = NULL;
	size_t gz_len = 0;

	/* Reject tar-slip (..) */
	CHECK_EQ(build_single_tar_gz("package/../evil.txt", '0', 0644, "pwn", NULL, &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), -1);
	free(gz);

	/* Reject tar-slip hidden after interior ./ segment */
	CHECK_EQ(build_single_tar_gz("package/./../evil.txt", '0', 0644, "pwn", NULL, &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), -1);
	free(gz);

	/* Allow and normalize interior ./ segments (e.g. package/./dist/cjs/index.js) */
	CHECK_EQ(build_single_tar_gz("package/./dist/cjs/index.js", '0', 0644, "ok\n", NULL, &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), 0);
	free(gz);
	char dot_norm_path[256];
	snprintf(dot_norm_path, sizeof(dot_norm_path), "%s/dist/cjs/index.js", dir_tmpl);
	struct stat dot_st;
	CHECK_EQ(stat(dot_norm_path, &dot_st), 0);

	CHECK_EQ(build_single_tar_gz("package/a/././b.txt", '0', 0644, "ok\n", NULL, &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), 0);
	free(gz);
	char dot_norm_path2[256];
	snprintf(dot_norm_path2, sizeof(dot_norm_path2), "%s/a/b.txt", dir_tmpl);
	CHECK_EQ(stat(dot_norm_path2, &dot_st), 0);

	chmod(dot_norm_path, 0644);
	unlink(dot_norm_path);
	chmod(dot_norm_path2, 0644);
	unlink(dot_norm_path2);
	char sub1[256], sub2[256];
	snprintf(sub1, sizeof(sub1), "%s/dist/cjs", dir_tmpl);
	rmdir(sub1);
	snprintf(sub1, sizeof(sub1), "%s/dist", dir_tmpl);
	rmdir(sub1);
	snprintf(sub2, sizeof(sub2), "%s/a", dir_tmpl);
	rmdir(sub2);

	/* Reject leading / */
	CHECK_EQ(build_single_tar_gz("/etc/passwd", '0', 0644, "pwn", NULL, &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), -1);
	free(gz);

	/* Reject device node ('3') and FIFO ('6') */
	CHECK_EQ(build_single_tar_gz("package/dev", '3', 0644, NULL, NULL, &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), -1);
	free(gz);
	CHECK_EQ(build_single_tar_gz("package/fifo", '6', 0644, NULL, NULL, &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), -1);
	free(gz);

	/* Reject escaping symlink and absolute symlink */
	CHECK_EQ(build_single_tar_gz("package/link", '2', 0777, NULL, "../../etc/shadow", &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), -1);
	free(gz);
	CHECK_EQ(build_single_tar_gz("package/abslink", '2', 0777, NULL, "/etc/shadow", &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), -1);
	free(gz);

	/* Reject .holywisp-attest.json as symlink */
	CHECK_EQ(build_single_tar_gz("package/.holywisp-attest.json", '2', 0777, NULL, "other", &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), -1);
	free(gz);

	/* Reject duplicate member path */
	CHECK_EQ(build_dup_tar_gz("package/dup.txt", &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), -1);
	free(gz);

	/* Valid executable with setuid bit -> stripped to 0555 in readonly CAS mode */
	CHECK_EQ(build_single_tar_gz("package/bin/tool", '0', 04755, "#!/bin/sh\n", NULL, &gz, &gz_len), 0);
	CHECK_EQ(hw_hnpm_extract_tar_gz(gz, gz_len, dir_tmpl, 1), 0);
	free(gz);

	char tool_path[256];
	snprintf(tool_path, sizeof(tool_path), "%s/bin/tool", dir_tmpl);
	struct stat st;
	CHECK_EQ(stat(tool_path, &st), 0);
	CHECK_EQ((st.st_mode & (S_ISUID | S_ISGID | 01000)), 0);
	CHECK_EQ((st.st_mode & 0777), 0555);

	/* CAS root must never resolve to /tmp */
	const char *old_home = getenv("HOME");
	const char *old_xdg = getenv("XDG_CACHE_HOME");
	char saved_home[256] = "";
	char saved_xdg[256] = "";
	if (old_home) snprintf(saved_home, sizeof(saved_home), "%s", old_home);
	if (old_xdg) snprintf(saved_xdg, sizeof(saved_xdg), "%s", old_xdg);
	setenv("HOME", "/tmp", 1);
	unsetenv("XDG_CACHE_HOME");
	char cas[256];
	CHECK_EQ(hw_hnpm_cas_root(cas, sizeof(cas)), -1);
	if (saved_home[0]) setenv("HOME", saved_home, 1);
	if (saved_xdg[0]) setenv("XDG_CACHE_HOME", saved_xdg, 1);

	chmod(tool_path, 0644);
	unlink(tool_path);
	char bin_dir[256];
	snprintf(bin_dir, sizeof(bin_dir), "%s/bin", dir_tmpl);
	rmdir(bin_dir);
	rmdir(dir_tmpl);
	printf("ok materialize_hardening\n");
	fflush(stdout);
}

static void test_scripts_fail_closed(void) {
	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hnpm-scr");
	CHECK(mkdtemp(dir_tmpl) != NULL, "mkdtemp");

	char marker[256];
	snprintf(marker, sizeof(marker), "%s/ran", dir_tmpl);
	char cmd[300];
	snprintf(cmd, sizeof(cmd), "echo ok > %s", marker);

	/* Default empty allowlist: must NOT run. */
	int skipped = 0;
	CHECK_EQ(hw_hnpm_run_lifecycle_script("evil-pkg", dir_tmpl, cmd, NULL, 0, &skipped), 0);
	CHECK_EQ(skipped, 1);
	CHECK(access(marker, F_OK) != 0, "script must not run without allowlist");

	/* Explicit allowlist: runs allowed package only. */
	char *allow[8];
	size_t nallow = 0;
	CHECK_EQ(hw_hnpm_parse_allowlist("esbuild,sharp", allow, 8, &nallow), 0);
	CHECK_EQ(nallow, 2);
	CHECK_EQ(hw_hnpm_script_allowed("evil-pkg", (const char *const *)allow, nallow), 0);
	CHECK_EQ(hw_hnpm_script_allowed("esbuild", (const char *const *)allow, nallow), 1);

	CHECK_EQ(hw_hnpm_run_lifecycle_script("esbuild", dir_tmpl, cmd, (const char *const *)allow, nallow, &skipped), 0);
	CHECK_EQ(skipped, 0);
	CHECK_EQ(access(marker, F_OK), 0);

	for (size_t i = 0; i < nallow; i++) free(allow[i]);
	unlink(marker);
	rmdir(dir_tmpl);
	printf("ok scripts_fail_closed\n");
	fflush(stdout);
}

static void test_self_update_verify_and_priv_split(void) {
	CHECK_EQ(hw_hnpm_update_target_valid("holywisp"), 1);
	CHECK_EQ(hw_hnpm_update_target_valid("vibebox"), 1);
	CHECK_EQ(hw_hnpm_update_target_valid("vibedos"), 1);
	CHECK_EQ(hw_hnpm_update_target_valid("vibeos"), 1);
	CHECK_EQ(hw_hnpm_update_target_valid("../evil"), 0);

	hw_update_manifest m;
	memset(&m, 0, sizeof(m));
	snprintf(m.target, sizeof(m.target), "holywisp");
	snprintf(m.version, sizeof(m.version), "1.0.0");
	const uint8_t artifact[] = "hello-binary";
	hw_sha512(artifact, sizeof(artifact) - 1, m.sha512);

	uint8_t dummy_pub[HW_ED25519_PUB_LEN] = {0};
	/* Bad signature must be rejected. */
	CHECK_EQ(hw_hnpm_update_verify_artifact(&m, artifact, sizeof(artifact) - 1, dummy_pub), -1);

	/* Tampered artifact must be rejected. */
	const uint8_t tampered[] = "evil-binary!";
	CHECK_EQ(hw_hnpm_update_verify_artifact(&m, tampered, sizeof(tampered) - 1, dummy_pub), -1);

	/* Unprivileged apply to /usr/local/bin/holywisp must be refused. */
	if (geteuid() != 0) {
		CHECK_EQ(hw_hnpm_update_apply_staged("/nonexistent", "/usr/local/bin/holywisp"), -1);
	}

	printf("ok self_update_verify_and_priv_split\n");
	fflush(stdout);
}

static void test_audit_table_formatting(void) {
	const char *jsonl =
	    "{\"ts\":\"2026-12-20T01:00:00Z\",\"user\":\"vida\",\"device\":\"devbox\",\"action\":\"publish\","
	    "\"pkg\":\"@sysce/stomp\",\"ver\":\"4.2.0\",\"key_id\":\"k-devbox-1\"}\n"
	    "{\"ts\":\"2026-12-20T01:05:00Z\",\"user_device\":\"snoot:mac\",\"action\":\"tag\","
	    "\"pkg\":\"holywisp\",\"ver\":\"0.5.7\",\"key_id\":\"k-snoot-2\"}\n";

	char path[128];
	hw_test_tmp(path, sizeof(path), "hnpm-audit");
	int fd = mkstemp(path);
	CHECK(fd >= 0, "mkstemp");
	FILE *f = fdopen(fd, "w+");
	CHECK(f != NULL, "fdopen");
	CHECK_EQ(hw_hnpm_format_audit_table(jsonl, strlen(jsonl), f), 0);
	fflush(f);
	rewind(f);

	char buf[2048];
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	buf[n] = '\0';
	fclose(f);
	unlink(path);

	CHECK(strstr(buf, "vida:devbox") != NULL, "missing vida:devbox in audit table");
	CHECK(strstr(buf, "snoot:mac") != NULL, "missing snoot:mac in audit table");
	CHECK(strstr(buf, "@sysce/stomp@4.2.0") != NULL, "missing pkg@ver");
	CHECK(strstr(buf, "(2 audit entries)") != NULL, "missing entry count");
	printf("ok audit_table_formatting\n");
	fflush(stdout);
}

static void test_blake3_vectors(void) {
	char hex[33];
	hw_blake3_hex32((const uint8_t *)"", 0, hex);
	CHECK_STR(hex, "af1349b9f5f9a1a6a0404dea36dcc949");

	hw_blake3_hex32((const uint8_t *)"abc", 3, hex);
	CHECK_STR(hex, "6437b3ac38465133ffb63b75273a8db5");

	uint8_t big[2500];
	memset(big, 0x42, sizeof(big));
	hw_blake3_hex32(big, sizeof(big), hex);
	CHECK_STR(hex, "79ffe770e549181cbc0a3e60bd1b2b60");

	printf("ok blake3_vectors\n");
	fflush(stdout);
}

static void test_npmrc_auth_isolation_and_publish_json(void) {
	char norm[256], hkey[256];
	CHECK_EQ(hw_hnpm_normalize_registry_url("pm", norm, sizeof(norm)), 0);
	CHECK_STR(norm, "https://pm.eli.gift");
	CHECK_EQ(hw_hnpm_normalize_registry_url("npmjs", norm, sizeof(norm)), 0);
	CHECK_STR(norm, "https://registry.npmjs.org");
	CHECK_EQ(hw_hnpm_registry_host_key("https://REGISTRY.npmjs.org/", hkey, sizeof(hkey)), 0);
	CHECK_STR(hkey, "//registry.npmjs.org/");

	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hnpm-auth");
	CHECK(mkdtemp(dir_tmpl) != NULL, "mkdtemp");

	char rc_path[256];
	snprintf(rc_path, sizeof(rc_path), "%s/custom.npmrc", dir_tmpl);
	FILE *f = fopen(rc_path, "w");
	CHECK(f != NULL, "open custom.npmrc");
	fputs("# //registry.npmjs.org/:_authToken=commented-out-tok\n"
	      "; _authToken=semicolon-comment-tok\n"
	      "@sysce:registry=https://pm.eli.gift/\n"
	      "//pm.eli.gift/:_authToken=pm-secret-tok\n"
	      "//registry.npmjs.org/:_authToken=${TEST_NPMJS_VAR}\n"
	      "//custom.reg.local/:username=vida\n"
	      "//custom.reg.local/:_password=c2VjcmV0\n"
	      "//custom.reg.local/:always-auth=true\n",
	      f);
	fclose(f);

	const char *old_uc = getenv("NPM_CONFIG_USERCONFIG");
	const char *old_hw = getenv("HW_NPM_TOKEN");
	const char *old_nt = getenv("NPM_TOKEN");
	const char *old_nat = getenv("NODE_AUTH_TOKEN");
	const char *old_oidc_u = getenv("ACTIONS_ID_TOKEN_REQUEST_URL");
	const char *old_oidc_t = getenv("ACTIONS_ID_TOKEN_REQUEST_TOKEN");
	char s_uc[256] = "", s_hw[256] = "", s_nt[256] = "", s_nat[256] = "", s_ou[256] = "", s_ot[256] = "";
	if (old_uc) snprintf(s_uc, sizeof(s_uc), "%s", old_uc);
	if (old_hw) snprintf(s_hw, sizeof(s_hw), "%s", old_hw);
	if (old_nt) snprintf(s_nt, sizeof(s_nt), "%s", old_nt);
	if (old_nat) snprintf(s_nat, sizeof(s_nat), "%s", old_nat);
	if (old_oidc_u) snprintf(s_ou, sizeof(s_ou), "%s", old_oidc_u);
	if (old_oidc_t) snprintf(s_ot, sizeof(s_ot), "%s", old_oidc_t);

	setenv("NPM_CONFIG_USERCONFIG", rc_path, 1);
	unsetenv("HW_NPM_TOKEN");
	unsetenv("NPM_TOKEN");
	unsetenv("NODE_AUTH_TOKEN");
	unsetenv("ACTIONS_ID_TOKEN_REQUEST_URL");
	unsetenv("ACTIONS_ID_TOKEN_REQUEST_TOKEN");
	unsetenv("TEST_NPMJS_VAR");

	/* pm.eli.gift token MUST NOT leak to registry.npmjs.org (and commented lines ignored). */
	hw_hnpm_auth auth;
	CHECK_EQ(hw_hnpm_resolve_auth("https://pm.eli.gift", NULL, &auth), 0);
	CHECK_STR(auth.auth_type, "bearer");
	CHECK_STR(auth.token, "pm-secret-tok");

	setenv("HW_NPM_TOKEN", "hw-env-only", 1);
	CHECK_EQ(hw_hnpm_resolve_auth("https://registry.npmjs.org", NULL, &auth), -1);
	CHECK_STR(auth.auth_type, "none");
	unsetenv("HW_NPM_TOKEN");

	/* ${ENV_VAR} expansion works. */
	setenv("TEST_NPMJS_VAR", "expanded-npmjs-tok", 1);
	CHECK_EQ(hw_hnpm_resolve_auth("https://registry.npmjs.org", NULL, &auth), 0);
	CHECK_STR(auth.token, "expanded-npmjs-tok");
	unsetenv("TEST_NPMJS_VAR");

	/* Basic auth from username + base64 _password + always-auth=true. */
	CHECK_EQ(hw_hnpm_resolve_auth("https://custom.reg.local", NULL, &auth), 0);
	CHECK_STR(auth.auth_type, "basic");
	CHECK_EQ(auth.always_auth, 1);
	CHECK_STR(auth.header_value, "Basic dmlkYTpzZWNyZXQ=");

	/* OIDC trusted publishing detection on registry.npmjs.org. */
	setenv("ACTIONS_ID_TOKEN_REQUEST_URL", "https://oidc.example", 1);
	setenv("ACTIONS_ID_TOKEN_REQUEST_TOKEN", "oidc-jwt", 1);
	CHECK_EQ(hw_hnpm_resolve_auth("https://registry.npmjs.org", NULL, &auth), 0);
	CHECK_STR(auth.auth_type, "oidc");
	unsetenv("ACTIONS_ID_TOKEN_REQUEST_URL");
	unsetenv("ACTIONS_ID_TOKEN_REQUEST_TOKEN");

	/* Writer preserves other lines, lands at 0600, updates cleanly. */
	CHECK_EQ(hw_hnpm_write_npmrc_auth("https://registry.npmjs.org", "new-tok-123"), 0);
	struct stat st;
	CHECK_EQ(stat(rc_path, &st), 0);
	CHECK_EQ((st.st_mode & 0777), 0600);
	char tok[128];
	CHECK_EQ(hw_hnpm_load_token_for_registry("https://registry.npmjs.org", tok, sizeof(tok)), 0);
	CHECK_STR(tok, "new-tok-123");
	CHECK_EQ(hw_hnpm_load_token_for_registry("https://pm.eli.gift", tok, sizeof(tok)), 0);
	CHECK_STR(tok, "pm-secret-tok");
	CHECK_EQ(hw_hnpm_remove_npmrc_auth("https://registry.npmjs.org"), 0);
	CHECK_EQ(hw_hnpm_load_token_for_registry("https://registry.npmjs.org", tok, sizeof(tok)), -1);
	CHECK_EQ(hw_hnpm_load_token_for_registry("https://pm.eli.gift", tok, sizeof(tok)), 0);
	CHECK_STR(tok, "pm-secret-tok");

	/* npmjs.org PUT payload contains _id, access, dist.tarball, dist.shasum, dist.integrity, and _attachments length.
	 */
	char *body = NULL;
	size_t body_len = 0;
	CHECK_EQ(hw_hnpm_format_publish_json("https://registry.npmjs.org/", "@scope/pkg", "1.0.0", "latest", 1,
	                                     "sha512-abc==", "deadbeef", NULL, NULL, 0, "AQID", 4, 3, 1, &body, &body_len),
	         0);
	CHECK(body != NULL, "body non-null");
	CHECK(strstr(body, "\"_id\":\"@scope/pkg\"") != NULL, "root _id");
	CHECK(strstr(body, "\"access\":\"public\"") != NULL, "access public");
	CHECK(strstr(body, "\"_id\":\"@scope/pkg@1.0.0\"") != NULL, "version _id");
	CHECK(strstr(body, "\"tarball\":\"https://registry.npmjs.org/@scope/pkg/-/pkg-1.0.0.tgz\"") != NULL,
	      "dist.tarball");
	CHECK(strstr(body, "\"shasum\":\"deadbeef\"") != NULL, "dist.shasum");
	CHECK(strstr(body, "\"integrity\":\"sha512-abc==\"") != NULL, "dist.integrity");
	CHECK(strstr(body, "\"length\":3") != NULL, "_attachments.length");
	CHECK(strstr(body, "\"visibility\"") == NULL, "npmjs omits pm visibility field");
	free(body);

	if (s_uc[0])
		setenv("NPM_CONFIG_USERCONFIG", s_uc, 1);
	else
		unsetenv("NPM_CONFIG_USERCONFIG");
	if (s_hw[0])
		setenv("HW_NPM_TOKEN", s_hw, 1);
	else
		unsetenv("HW_NPM_TOKEN");
	if (s_nt[0])
		setenv("NPM_TOKEN", s_nt, 1);
	else
		unsetenv("NPM_TOKEN");
	if (s_nat[0])
		setenv("NODE_AUTH_TOKEN", s_nat, 1);
	else
		unsetenv("NODE_AUTH_TOKEN");
	if (s_ou[0])
		setenv("ACTIONS_ID_TOKEN_REQUEST_URL", s_ou, 1);
	else
		unsetenv("ACTIONS_ID_TOKEN_REQUEST_URL");
	if (s_ot[0])
		setenv("ACTIONS_ID_TOKEN_REQUEST_TOKEN", s_ot, 1);
	else
		unsetenv("ACTIONS_ID_TOKEN_REQUEST_TOKEN");

	unlink(rc_path);
	rmdir(dir_tmpl);
	printf("ok npmrc_auth_isolation_and_publish_json\n");
	fflush(stdout);
}

static void test_npm_info_version_spec_and_404(void) {
	char name[128], ver[64], reg[256], url[512];
	int explicit_reg = 0;

	/* Unversioned package spec */
	CHECK_EQ(
	    hw_hnpm_parse_pkg_spec("js2wasm", NULL, name, sizeof(name), ver, sizeof(ver), reg, sizeof(reg), &explicit_reg),
	    0);
	CHECK_EQ(strcmp(name, "js2wasm"), 0);
	CHECK_EQ(ver[0], '\0');
	CHECK_EQ(explicit_reg, 0);

	/* Versioned unscoped spec must never leak %40 into packument URL */
	CHECK_EQ(hw_hnpm_parse_pkg_spec("js2wasm@0.1.0", NULL, name, sizeof(name), ver, sizeof(ver), reg, sizeof(reg),
	                                &explicit_reg),
	         0);
	CHECK_EQ(strcmp(name, "js2wasm"), 0);
	CHECK_EQ(strcmp(ver, "0.1.0"), 0);
	CHECK_EQ(hw_hnpm_build_packument_url(reg, name, url, sizeof(url)), 0);
	CHECK(strstr(url, "%40") == NULL, "packument URL must not contain %%40");
	CHECK(strstr(url, "/js2wasm") != NULL, "packument URL has package name");

	/* Versioned scoped spec with optional registry suffix */
	CHECK_EQ(hw_hnpm_parse_pkg_spec("@sysce/estrogen@0.5.9@pm.eli.gift", NULL, name, sizeof(name), ver, sizeof(ver),
	                                reg, sizeof(reg), &explicit_reg),
	         0);
	CHECK_EQ(strcmp(name, "@sysce/estrogen"), 0);
	CHECK_EQ(strcmp(ver, "0.5.9"), 0);
	CHECK_EQ(strcmp(reg, "https://pm.eli.gift"), 0);
	CHECK_EQ(explicit_reg, 1);

	const char *packument = "{"
	                        "\"name\":\"js2wasm\","
	                        "\"dist-tags\":{\"latest\":\"0.1.0\"},"
	                        "\"versions\":{\"0.1.0\":{\"name\":\"js2wasm\",\"version\":\"0.1.0\","
	                        "\"dist\":{\"size\":476674}}}"
	                        "}";
	char resolved[64];
	char *ver_json = NULL;
	size_t ver_len = 0;

	/* Direct version hit */
	CHECK_EQ(hw_hnpm_resolve_packument_version(packument, "0.1.0", resolved, sizeof(resolved), &ver_json, &ver_len), 0);
	CHECK_EQ(strcmp(resolved, "0.1.0"), 0);
	CHECK(ver_json != NULL && strstr(ver_json, "476674") != NULL, "versionInfo JSON returned");
	free(ver_json);

	/* Dist-tag hit (latest -> 0.1.0) */
	CHECK_EQ(hw_hnpm_resolve_packument_version(packument, "latest", resolved, sizeof(resolved), &ver_json, &ver_len),
	         0);
	CHECK_EQ(strcmp(resolved, "0.1.0"), 0);
	CHECK(ver_json != NULL, "dist-tag resolves versionInfo");
	free(ver_json);

	/* Missing version must return -1 (version 404 vs package 404) */
	CHECK_EQ(hw_hnpm_resolve_packument_version(packument, "9.9.9", resolved, sizeof(resolved), &ver_json, &ver_len),
	         -1);
	CHECK(ver_json == NULL, "missing version yields NULL versionInfo");

	printf("ok npm_info_version_spec_and_404\n");
	fflush(stdout);
}

extern int hw_hnpm_buf_append(char **buf, size_t *len, size_t *cap, const char *data, size_t n);
extern int hw_hnpm_update_pkg_json(const char *pkg_name, const char *ver, int is_dev);

#define CK(c) CHECK((c), "%s", #c)
static void test_pkg_json_writer_fails_closed(void) {
	/* Sizes that would wrap len + n + 1 or pass the cap are refused with the
	 * buffer untouched; the data pointer is never read. */
	char *buf = NULL;
	size_t len = 0, cap = 0;
	CHECK_EQ(hw_hnpm_buf_append(&buf, &len, &cap, "abc", 3), 0);
	CHECK_EQ(len, 3);
	CK(strcmp(buf, "abc") == 0);
	size_t cap0 = cap;
	CHECK_EQ(hw_hnpm_buf_append(&buf, &len, &cap, "x", SIZE_MAX), -1);
	CHECK_EQ(hw_hnpm_buf_append(&buf, &len, &cap, "x", SIZE_MAX - 3), -1);
	CHECK_EQ(hw_hnpm_buf_append(&buf, &len, &cap, "x", SIZE_MAX - 4), -1);
	CHECK_EQ(hw_hnpm_buf_append(&buf, &len, &cap, "x", (size_t)1 << 40), -1);
	CHECK_EQ(len, 3);
	CHECK_EQ(cap, cap0);
	CK(strcmp(buf, "abc") == 0);
	/* A length already near the cap cannot be pushed over it. */
	size_t fake_len = SIZE_MAX - 8;
	CHECK_EQ(hw_hnpm_buf_append(&buf, &fake_len, &cap, "x", 16), -1);
	CHECK_EQ(hw_hnpm_buf_append(&buf, &fake_len, &cap, "x", 1), -1);
	CHECK_EQ(hw_hnpm_buf_append(&buf, &len, &cap, NULL, 4), -1);
	free(buf);

	/* A package.json too big for the writer is left byte for byte as it was. */
	char dir[] = "/tmp/hw_pkgjson_XXXXXX";
	CK(mkdtemp(dir) != NULL);
	char cwd[512];
	CK(getcwd(cwd, sizeof(cwd)) != NULL);
	CHECK_EQ(chdir(dir), 0);
	const char *small = "{\n  \"name\": \"x\"\n}\n";
	FILE *f = fopen("package.json", "wb");
	CK(f != NULL);
	fputs(small, f);
	fclose(f);
	CHECK_EQ(hw_hnpm_update_pkg_json("left-pad", "1.3.0", 0), 0);
	char got[512] = {0};
	f = fopen("package.json", "rb");
	CK(f != NULL);
	size_t gn = fread(got, 1, sizeof(got) - 1, f);
	fclose(f);
	CK(gn > strlen(small));
	CK(strstr(got, "\"left-pad\": \"^1.3.0\"") != NULL);
	/* Over-long name and version: refused, file unchanged. */
	char longname[400], longver[400];
	memset(longname, 'a', sizeof(longname) - 1);
	longname[sizeof(longname) - 1] = '\0';
	memset(longver, '1', sizeof(longver) - 1);
	longver[sizeof(longver) - 1] = '\0';
	CHECK_EQ(hw_hnpm_update_pkg_json(longname, "1.0.0", 0), -1);
	CHECK_EQ(hw_hnpm_update_pkg_json("pkg", longver, 0), -1);
	char got2[512] = {0};
	f = fopen("package.json", "rb");
	CK(f != NULL);
	size_t gn2 = fread(got2, 1, sizeof(got2) - 1, f);
	fclose(f);
	CHECK_EQ(gn2, gn);
	CK(memcmp(got, got2, gn) == 0);
	(void)unlink("package.json");
	CHECK_EQ(chdir(cwd), 0);
	(void)rmdir(dir);
	printf("ok pkg_json_writer_fails_closed\n");
	fflush(stdout);
}

static void test_workspace_discover_and_link(void) {
	char tmpl[] = "/tmp/hw_ws_test_XXXXXX";
	char *root = mkdtemp(tmpl);
	CK(root != NULL);

	char path[512];
	snprintf(path, sizeof(path), "%s/apps", root);
	CK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/apps/web", root);
	CK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/packages", root);
	CK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/packages/shared", root);
	CK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/packages/games", root);
	CK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/packages/games/dice", root);
	CK(mkdir(path, 0755) == 0);

	/* Both package.json "workspaces" and pnpm-workspace.yaml */
	snprintf(path, sizeof(path), "%s/package.json", root);
	FILE *f = fopen(path, "wb");
	CK(f != NULL);
	fputs("{\"name\":\"@app/root\",\"workspaces\":[\"apps/*\"]}\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/pnpm-workspace.yaml", root);
	f = fopen(path, "wb");
	CK(f != NULL);
	fputs("packages:\n  - packages/*\n  - 'packages/games/*'\nverifyDepsBeforeRun: false\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/packages/shared/package.json", root);
	f = fopen(path, "wb");
	CK(f != NULL);
	fputs("{\"name\":\"@app/shared\",\"version\":\"1.0.0\",\"scripts\":{\"test\":\"true\"}}\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/packages/games/dice/package.json", root);
	f = fopen(path, "wb");
	CK(f != NULL);
	fputs("{\"name\":\"@app/dice\",\"version\":\"1.0.0\",\"dependencies\":{\"@app/shared\":\"workspace:*\"}}\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/apps/web/package.json", root);
	f = fopen(path, "wb");
	CK(f != NULL);
	fputs(
	    "{\"name\":\"@app/web\",\"version\":\"1.0.0\",\"dependencies\":{\"@app/shared\":\"workspace:^\",\"@app/dice\":\"workspace:~\"}}\n",
	    f);
	fclose(f);

	hw_ws_graph g;
	CHECK_EQ(hw_ws_discover(root, &g), 0);
	CHECK_EQ((int)g.pkg_count, 3);

	/* Filter matching */
	const hw_ws_pkg *web = NULL;
	for (size_t i = 0; i < g.pkg_count; i++) {
		if (strcmp(g.pkgs[i].name, "@app/web") == 0) web = &g.pkgs[i];
	}
	CK(web != NULL);
	CHECK_EQ(hw_ws_filter_match(web, "@app/web"), 1);
	CHECK_EQ(hw_ws_filter_match(web, "web"), 1);
	CHECK_EQ(hw_ws_filter_match(web, "apps/*"), 1);
	CHECK_EQ(hw_ws_filter_match(web, "@app/*"), 1);
	CHECK_EQ(hw_ws_filter_match(web, "dice"), 0);
	CHECK_EQ(hw_ws_pkg_has_script(web, "test"), 0);

	/* Linking */
	int linked = 0;
	CHECK_EQ(hw_ws_link(&g, &linked), 0);
	CHECK_EQ(linked, 6); /* 3 root links + 2 web deps + 1 dice dep */

	snprintf(path, sizeof(path), "%s/apps/web/node_modules/@app/shared/package.json", root);
	CHECK_EQ(access(path, R_OK), 0);
	snprintf(path, sizeof(path), "%s/packages/games/dice/node_modules/@app/shared/package.json", root);
	CHECK_EQ(access(path, R_OK), 0);
	snprintf(path, sizeof(path), "%s/node_modules/@app/web/package.json", root);
	CHECK_EQ(access(path, R_OK), 0);

	/* Idempotent re-link */
	int linked2 = 0;
	CHECK_EQ(hw_ws_link(&g, &linked2), 0);
	CHECK_EQ(linked2, 0);

	hw_ws_free(&g);
	char cmd[600];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
	int rm_rc = system(cmd);
	CK(rm_rc == 0);
	printf("ok workspace_discover_and_link\n");
	fflush(stdout);
}

static void test_workspace_security_and_json(void) {
	char tmpl[] = "/tmp/hw_ws_sec_XXXXXX";
	char *root = mkdtemp(tmpl);
	CK(root != NULL);

	char path[512], target[512], outside_link[512];
	snprintf(path, sizeof(path), "%s/ws", root);
	CK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/ws/packages", root);
	CK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/ws/packages/evil", root);
	CK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof(path), "%s/ws/packages/quote", root);
	CK(mkdir(path, 0755) == 0);
	snprintf(target, sizeof(target), "%s/victim_dir", root);
	CK(mkdir(target, 0755) == 0);
	snprintf(outside_link, sizeof(outside_link), "%s/escaped", root);
	CK(symlink(target, outside_link) == 0);

	snprintf(path, sizeof(path), "%s/ws/package.json", root);
	FILE *f = fopen(path, "wb");
	CK(f != NULL);
	fputs("{\"name\":\"root\",\"workspaces\":[\"packages/*\"]}\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/ws/packages/evil/package.json", root);
	f = fopen(path, "wb");
	CK(f != NULL);
	fputs("{\"name\":\"../../escaped\",\"version\":\"1.0.0\"}\n", f);
	fclose(f);

	snprintf(path, sizeof(path), "%s/ws/packages/quote/package.json", root);
	f = fopen(path, "wb");
	CK(f != NULL);
	fputs("{\"name\":\"bad\\\"name\\\\u0041\",\"version\":\"1.0.0\"}\n", f);
	fclose(f);

	char ws_root[512];
	snprintf(ws_root, sizeof(ws_root), "%s/ws", root);
	hw_ws_graph g;
	CHECK_EQ(hw_ws_discover(ws_root, &g), 0);
	CHECK_EQ((int)g.pkg_count, 2);

	int linked = 0;
	CHECK_EQ(hw_ws_link(&g, &linked), 0);
	CHECK_EQ(linked, 0);

	char rl[512];
	ssize_t rlen = readlink(outside_link, rl, sizeof(rl) - 1);
	CK(rlen > 0);
	rl[rlen] = '\0';
	CHECK_EQ(strcmp(rl, target), 0);

	FILE *jf = tmpfile();
	CK(jf != NULL);
	hw_ws_print_json(&g, jf);
	CK(fseek(jf, 0, SEEK_SET) == 0);
	char jbuf[2048];
	size_t jn = fread(jbuf, 1, sizeof(jbuf) - 1, jf);
	jbuf[jn] = '\0';
	fclose(jf);
	CK(strstr(jbuf, "bad\\\"name\\\\u0041") != NULL);

	hw_ws_free(&g);
	char cmd[600];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
	int rm_rc = system(cmd);
	CK(rm_rc == 0);
	printf("ok workspace_security_and_json\n");
	fflush(stdout);
}

static void test_publish_nightly_and_files_filter(void) {
	/* 1. Nightly version calculation: <version>-nightly.<YYYYMMDDHHMM>.g<sha> */
	char nver[128] = "";
	/* 2027-01-01 19:20:00 UTC = 1798831200 */
	CHECK_EQ(hw_hnpm_format_nightly_version("4.0.0", (time_t)1798831200, "abc1234", nver, sizeof(nver)), 0);
	CHECK_EQ(strcmp(nver, "4.0.0-nightly.202701011920.gabc1234"), 0);
	/* Re-computing on an existing nightly strips the prior -nightly.* suffix. */
	CHECK_EQ(hw_hnpm_format_nightly_version(nver, (time_t)1798831260, "def5678", nver, sizeof(nver)), 0);
	CHECK_EQ(strcmp(nver, "4.0.0-nightly.202701011921.gdef5678"), 0);
	/* Null sha falls back to 0000000. */
	CHECK_EQ(hw_hnpm_format_nightly_version("1.2.3", (time_t)1798831200, NULL, nver, sizeof(nver)), 0);
	CHECK_EQ(strcmp(nver, "1.2.3-nightly.202701011920.g0000000"), 0);

	/* 2. package.json "files" filter */
	const char *uv_pkg = "{\"name\":\"@titaniumnetwork-dev/ultraviolet\",\"version\":\"4.0.0\","
	                     "\"files\":[\"dist\",\"src/\",\"./lib\",\"uv.d.ts\",\"client.d.ts\",\"!dist/*.test.js\"]}";
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "dist/uv.bundle.js"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "dist/client/index.js"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "dist/foo.test.js"), 0);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "src/rewrite/index.js"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "lib/index.cjs"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "uv.d.ts"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "client.d.ts"), 1);
	/* Always-included root files. */
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "package.json"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "README.md"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "LICENSE"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "license.txt"), 1);
	/* Excluded non-declared paths. */
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "assets/logo.png"), 0);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "wasm/index.wat"), 0);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "test/unit.test.mjs"), 0);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "docs/guide.md"), 0);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "build.js"), 0);
	CHECK_EQ(hw_hnpm_pack_filter_matches(uv_pkg, "uv.d.ts.bak"), 0);

	/* Absent "files" keeps fallback (include everything). */
	const char *no_files_pkg = "{\"name\":\"demo\",\"version\":\"1.0.0\"}";
	CHECK_EQ(hw_hnpm_pack_filter_matches(no_files_pkg, "assets/logo.png"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(no_files_pkg, "anything/here.txt"), 1);

	/* Explicit empty "files": [] still includes package.json, README*, LICENSE*. */
	const char *empty_files_pkg = "{\"name\":\"demo\",\"version\":\"1.0.0\",\"files\":[]}";
	CHECK_EQ(hw_hnpm_pack_filter_matches(empty_files_pkg, "package.json"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(empty_files_pkg, "README.md"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(empty_files_pkg, "LICENSE"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(empty_files_pkg, "src/index.js"), 0);

	/* Glob ** matching. */
	const char *glob_pkg = "{\"name\":\"g\",\"version\":\"1.0.0\",\"files\":[\"dist/**\",\"!**/*.spec.js\"]}";
	CHECK_EQ(hw_hnpm_pack_filter_matches(glob_pkg, "dist/a/b/c.js"), 1);
	CHECK_EQ(hw_hnpm_pack_filter_matches(glob_pkg, "dist/a/b.spec.js"), 0);
	CHECK_EQ(hw_hnpm_pack_filter_matches(glob_pkg, "other/a.js"), 0);

	printf("ok publish_nightly_and_files_filter\n");
	fflush(stdout);
}

static size_t count_substr(const char *hay, const char *needle) {
	size_t count = 0;
	size_t nlen = strlen(needle);
	if (nlen == 0) return 0;
	const char *p = hay;
	while ((p = strstr(p, needle)) != NULL) {
		count++;
		p += nlen;
	}
	return count;
}

static void test_packument_upsert_and_pkg_version_rewrite(void) {
	/* 1. Replacing an existing dist-tags.nightly leaves exactly one key with the new value. */
	const char *doc =
	    "{\"name\":\"@sysce/estrogen\",\"dist-tags\":{\"latest\":\"0.5.8\",\"nightly\":\"0.5.9\"},"
	    "\"time\":{\"0.5.8\":100,\"0.5.9\":200},\"versions\":{\"0.5.8\":{\"name\":\"@sysce/estrogen\","
	    "\"nested\":{\"a\":1}},\"0.5.9\":{\"name\":\"@sysce/estrogen\",\"old\":true}}}";
	char *out = NULL;
	size_t out_len = 0;
	CHECK_EQ(hw_pm_packument_upsert_member(doc, "dist-tags", "nightly", "\"0.5.10-nightly.1\"", &out, &out_len), 0);
	CHECK(out != NULL, "upsert dist-tags out");
	CHECK_EQ(count_substr(out, "\"nightly\":"), (size_t)1);
	CHECK(strstr(out, "\"nightly\":\"0.5.10-nightly.1\"") != NULL, "nightly updated");
	CHECK(strstr(out, "0.5.9") != NULL, "0.5.9 remains in time/versions");

	/* 2. Replacing existing time and versions entries (including nested objects) leaves no duplicates. */
	char *out2 = NULL;
	size_t out2_len = 0;
	CHECK_EQ(hw_pm_packument_upsert_member(out, "time", "0.5.9", "999", &out2, &out2_len), 0);
	free(out);
	CHECK_EQ(count_substr(out2, "\"0.5.9\":999"), (size_t)1);
	CHECK(strstr(out2, "\"0.5.9\":200") == NULL, "old time entry removed");

	char *out3 = NULL;
	size_t out3_len = 0;
	CHECK_EQ(hw_pm_packument_upsert_member(
	             out2, "versions", "0.5.9", "{\"name\":\"@sysce/estrogen\",\"replaced\":true}", &out3, &out3_len),
	         0);
	free(out2);
	CHECK(strstr(out3, "\"old\":true") == NULL, "old version entry removed");
	CHECK(strstr(out3, "\"replaced\":true") != NULL, "new version entry present");
	CHECK_EQ(count_substr(out3, "\"0.5.9\":{\"name\":\"@sysce/estrogen\""), (size_t)1);
	free(out3);

	/* 3. Inserting into an empty {} object emits no stray comma. */
	const char *empty_doc = "{\"name\":\"x\",\"dist-tags\":{},\"time\":{},\"versions\":{}}";
	out = NULL;
	CHECK_EQ(hw_pm_packument_upsert_member(empty_doc, "dist-tags", "latest", "\"1.0.0\"", &out, &out_len), 0);
	CHECK(strstr(out, "\"dist-tags\":{\"latest\":\"1.0.0\"}") != NULL, "empty object upsert");
	free(out);

	/* 4. hw_hnpm_rewrite_pkg_json_version rewrites only top-level "version", leaving nested ones intact. */
	const char *pkg =
	    "{\"name\":\"@sysce/ultraviolet\",\"dependencies\":{\"foo\":{\"version\":\"1.2.3\"}},"
	    "\"version\":\"4.0.0\",\"description\":\"proxy\"}";
	uint8_t *pkg_out = NULL;
	size_t pkg_out_len = 0;
	CHECK_EQ(hw_hnpm_rewrite_pkg_json_version(pkg, strlen(pkg), "4.0.0-nightly.202701011935.gcb7bd16", &pkg_out,
	                                          &pkg_out_len),
	         0);
	CHECK(pkg_out != NULL, "pkg_out non-null");
	CHECK(strstr((const char *)pkg_out, "\"version\":\"4.0.0-nightly.202701011935.gcb7bd16\"") != NULL,
	      "top-level version rewritten");
	CHECK(strstr((const char *)pkg_out, "\"foo\":{\"version\":\"1.2.3\"}") != NULL, "nested version preserved");
	CHECK(strstr((const char *)pkg_out, "\"version\":\"4.0.0\"") == NULL, "old top-level version replaced");
	free(pkg_out);

	printf("ok packument_upsert_and_pkg_version_rewrite\n");
	fflush(stdout);
}

int main(void) {
	test_lock_v3_roundtrip_and_invalidation();
	test_resolver_semver_overrides_and_github();
	test_materialize_hardening();
	test_scripts_fail_closed();
	test_self_update_verify_and_priv_split();
	test_audit_table_formatting();
	test_blake3_vectors();
	test_npmrc_auth_isolation_and_publish_json();
	test_npm_info_version_spec_and_404();
	test_pkg_json_writer_fails_closed();
	test_workspace_discover_and_link();
	test_workspace_security_and_json();
	test_publish_nightly_and_files_filter();
	test_packument_upsert_and_pkg_version_rewrite();
	printf("test_hnpm: %d checks passed\n", g_checks);
	return 0;
}
