/*
 * tests/test_cold_copy.c - Unit and CLI tests for src/npm/cold_copy.{h,c}.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "npm/cold_copy.h"
#include "test.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static void write_file_str(const char *path, const char *content) {
	FILE *fp = fopen(path, "wb");
	CHECK(fp != NULL, "fopen %s failed", path);
	size_t n = strlen(content);
	if (n > 0) {
		size_t w = fwrite(content, 1, n, fp);
		CHECK_EQ(w, n);
	}
	int rc = fclose(fp);
	CHECK_EQ(rc, 0);
}

static char *read_file_all(const char *path) {
	FILE *fp = fopen(path, "rb");
	CHECK(fp != NULL, "fopen %s failed", path);
	int rc = fseek(fp, 0, SEEK_END);
	CHECK_EQ(rc, 0);
	long sz = ftell(fp);
	CHECK(sz >= 0, "ftell failed");
	rc = fseek(fp, 0, SEEK_SET);
	CHECK_EQ(rc, 0);
	char *buf = malloc((size_t)sz + 1);
	CHECK(buf != NULL, "malloc failed");
	if (sz > 0) {
		size_t r = fread(buf, 1, (size_t)sz, fp);
		CHECK_EQ(r, (size_t)sz);
	}
	buf[sz] = '\0';
	fclose(fp);
	return buf;
}

static void make_tmp_dir(char *out, size_t cap, const char *prefix) {
	hw_test_tmp(out, cap, prefix);
	CHECK(mkdtemp(out) != NULL, "mkdtemp %s failed", out);
}

static void join_path(char *dst, size_t cap, const char *a, const char *b) {
	int n = snprintf(dst, cap, "%s/%s", a, b);
	CHECK(n > 0 && (size_t)n < cap, "path overflow: %s/%s", a, b);
}

static void test_config_default_and_load(void) {
	hw_cold_config cfg;
	hw_cold_config_default(&cfg);
	CHECK_STR(cfg.uuid, HW_COLD_DEFAULT_UUID);
	CHECK_STR(cfg.model, HW_COLD_DEFAULT_MODEL);
	CHECK_STR(cfg.slot, HW_COLD_DEFAULT_SLOT);

	char dir[PATH_MAX];
	make_tmp_dir(dir, sizeof(dir), "hw-cold-cfg");
	char cfg_path[PATH_MAX];
	join_path(cfg_path, sizeof(cfg_path), dir, "cold.json");
	write_file_str(cfg_path, "{\n"
	                         "  \"uuid\": \"11111111-2222-3333-4444-555555555555\",\n"
	                         "  \"slot\": \"vault-b\",\n"
	                         "  \"label\": \"offsite-2tb\",\n"
	                         "  \"model\": \"CT2000P3PSSD8\",\n"
	                         "  \"default_source\": \"divide\",\n"
	                         "  \"default_remote\": \"/var/backups/divide/\"\n"
	                         "}\n");

	CHECK_EQ(hw_cold_config_load(cfg_path, &cfg), 0);
	CHECK_STR(cfg.uuid, "11111111-2222-3333-4444-555555555555");
	CHECK_STR(cfg.slot, "vault-b");
	CHECK_STR(cfg.label, "offsite-2tb");
	CHECK_STR(cfg.default_source, "divide");
	CHECK_STR(cfg.default_remote, "/var/backups/divide/");
	unlink(cfg_path);
	rmdir(dir);
}

static void test_sha256_file(void) {
	char dir[PATH_MAX];
	make_tmp_dir(dir, sizeof(dir), "hw-cold-sha");

	char f1[PATH_MAX];
	join_path(f1, sizeof(f1), dir, "abc.bin");
	write_file_str(f1, "abc");

	char hex[65];
	uint64_t sz = 0;
	CHECK_EQ(hw_cold_sha256_file(f1, hex, &sz), 0);
	CHECK_EQ(sz, 3);
	CHECK_STR(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

	char f2[PATH_MAX];
	join_path(f2, sizeof(f2), dir, "empty.bin");
	write_file_str(f2, "");
	CHECK_EQ(hw_cold_sha256_file(f2, hex, &sz), 0);
	CHECK_EQ(sz, 0);
	CHECK_STR(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

	unlink(f1);
	unlink(f2);
	rmdir(dir);
}

static void test_probe_states(void) {
	char root[256];
	make_tmp_dir(root, sizeof(root), "hw-cold-probe");

	char by_uuid[PATH_MAX], sys_block[PATH_MAX], mounts[PATH_MAX], mnt_dir[512];
	join_path(by_uuid, sizeof(by_uuid), root, "by-uuid");
	join_path(sys_block, sizeof(sys_block), root, "sys-block");
	join_path(mounts, sizeof(mounts), root, "mounts");
	join_path(mnt_dir, sizeof(mnt_dir), root, "mnt-cold");
	CHECK_EQ(mkdir(by_uuid, 0755), 0);
	CHECK_EQ(mkdir(sys_block, 0755), 0);
	CHECK_EQ(mkdir(mnt_dir, 0755), 0);
	write_file_str(mounts, "/dev/nvme0n1p1 / ext4 rw 0 0\n");

	hw_cold_config cfg;
	hw_cold_config_default(&cfg);

	hw_cold_probe_env env;
	memset(&env, 0, sizeof(env));
	env.dev_by_uuid_dir = by_uuid;
	env.proc_mounts_path = mounts;
	env.sys_block_dir = sys_block;
	env.skip_lsblk = 1;

	/* 1. DISCONNECTED */
	hw_cold_volume vol;
	CHECK_EQ(hw_cold_probe_volume(&cfg, &env, &vol), 0);
	CHECK_EQ(vol.state, HW_COLD_STATE_DISCONNECTED);
	CHECK_STR(hw_cold_state_str(vol.state), "DISCONNECTED");

	/* 2. CONNECTED (LOCKED): UUID symlink + sysfs model + sector size, not mounted. */
	char dev_sdb[PATH_MAX], dev_sdb_dev[PATH_MAX], dev_sdb1[PATH_MAX], model_f[PATH_MAX], size_f[PATH_MAX];
	join_path(dev_sdb, sizeof(dev_sdb), sys_block, "sdb");
	join_path(dev_sdb_dev, sizeof(dev_sdb_dev), dev_sdb, "device");
	join_path(dev_sdb1, sizeof(dev_sdb1), dev_sdb, "sdb1");
	join_path(model_f, sizeof(model_f), dev_sdb_dev, "model");
	join_path(size_f, sizeof(size_f), dev_sdb1, "size");
	CHECK_EQ(mkdir(dev_sdb, 0755), 0);
	CHECK_EQ(mkdir(dev_sdb_dev, 0755), 0);
	CHECK_EQ(mkdir(dev_sdb1, 0755), 0);
	write_file_str(model_f, "CT2000P3PSSD8   \n");
	write_file_str(size_f, "3907024896\n");

	char uuid_link[PATH_MAX];
	join_path(uuid_link, sizeof(uuid_link), by_uuid, HW_COLD_DEFAULT_UUID);
	CHECK_EQ(symlink("../../sdb1", uuid_link), 0);

	CHECK_EQ(hw_cold_probe_volume(&cfg, &env, &vol), 0);
	CHECK_EQ(vol.state, HW_COLD_STATE_LOCKED);
	CHECK_EQ(vol.unlocked, 0);
	CHECK_STR(vol.model, "CT2000P3PSSD8");
	CHECK_STR(vol.block_dev, "/dev/sdb1");
	CHECK_STR(vol.parent_dev, "/dev/sdb");
	CHECK_EQ(vol.total_bytes, 3907024896ULL * 512ULL);

	/* 3. CONNECTED (UNLOCKED + MOUNTED): dm-0 holder + /proc/mounts entry. */
	char holders[PATH_MAX], dm0_holder[PATH_MAX], dm0_dir[PATH_MAX], dm0_dm[PATH_MAX], dm0_name[PATH_MAX];
	join_path(holders, sizeof(holders), dev_sdb1, "holders");
	join_path(dm0_holder, sizeof(dm0_holder), holders, "dm-0");
	join_path(dm0_dir, sizeof(dm0_dir), sys_block, "dm-0");
	join_path(dm0_dm, sizeof(dm0_dm), dm0_dir, "dm");
	join_path(dm0_name, sizeof(dm0_name), dm0_dm, "name");
	CHECK_EQ(mkdir(holders, 0755), 0);
	write_file_str(dm0_holder, "");
	CHECK_EQ(mkdir(dm0_dir, 0755), 0);
	CHECK_EQ(mkdir(dm0_dm, 0755), 0);
	write_file_str(dm0_name, "luks-8b1c5a3b-ee5e-4786-9137-718592d59993\n");

	char mount_line[1024];
	snprintf(mount_line, sizeof(mount_line),
	         "/dev/mapper/luks-8b1c5a3b-ee5e-4786-9137-718592d59993 %s ext4 rw,relatime 0 0\n", mnt_dir);
	write_file_str(mounts, mount_line);

	CHECK_EQ(hw_cold_probe_volume(&cfg, &env, &vol), 0);
	CHECK_EQ(vol.state, HW_COLD_STATE_CONNECTED);
	CHECK_EQ(vol.unlocked, 1);
	CHECK_STR(vol.mapper_dev, "/dev/mapper/luks-8b1c5a3b-ee5e-4786-9137-718592d59993");
	CHECK_STR(vol.mount_point, mnt_dir);
	CHECK_STR(vol.fstype, "ext4");
	CHECK(vol.total_bytes > 0, "statvfs total_bytes should be positive");

	/* 4. lsblk JSON fallback test (locked LUKS with crypt child mounted). */
	hw_cold_probe_env env_lsblk;
	memset(&env_lsblk, 0, sizeof(env_lsblk));
	env_lsblk.dev_by_uuid_dir = "/nonexistent-by-uuid";
	env_lsblk.proc_mounts_path = "/nonexistent-mounts";
	env_lsblk.sys_block_dir = "/nonexistent-sys";
	char lsblk_json[1024];
	snprintf(lsblk_json, sizeof(lsblk_json),
	         "{\"blockdevices\":[{\"name\":\"sdb\",\"kname\":\"sdb\",\"model\":\"CT2000P3PSSD8\","
	         "\"size\":2000398934016,\"type\":\"disk\",\"children\":[{\"name\":\"sdb1\",\"kname\":\"sdb1\","
	         "\"uuid\":\"8b1c5a3b-ee5e-4786-9137-718592d59993\",\"fstype\":\"crypto_LUKS\",\"type\":\"part\","
	         "\"children\":[{\"name\":\"luks-cold\",\"type\":\"crypt\",\"fstype\":\"ext4\",\"label\":\"COLD2TB\","
	         "\"mountpoint\":\"%s\"}]}]}]}",
	         mnt_dir);
	env_lsblk.lsblk_json_override = lsblk_json;

	CHECK_EQ(hw_cold_probe_volume(&cfg, &env_lsblk, &vol), 0);
	CHECK_EQ(vol.state, HW_COLD_STATE_CONNECTED);
	CHECK_STR(vol.model, "CT2000P3PSSD8");
	CHECK_STR(vol.mapper_dev, "/dev/mapper/luks-cold");
	CHECK_STR(vol.mount_point, mnt_dir);
	CHECK_STR(vol.label, "COLD2TB");
}

static void test_ledger_atomic_and_reconcile(void) {
	char dir[PATH_MAX];
	make_tmp_dir(dir, sizeof(dir), "hw-cold-ledger");
	char lpath[PATH_MAX];
	join_path(lpath, sizeof(lpath), dir, "cold-ledger.json");

	hw_cold_config cfg;
	hw_cold_config_default(&cfg);

	hw_cold_ledger lg;
	hw_cold_ledger_init(&lg, &cfg);
	lg.last_pull_at = 1766180000;
	lg.last_seen_at = 1766180100;

	hw_cold_entry e1;
	memset(&e1, 0, sizeof(e1));
	snprintf(e1.id, sizeof(e1.id), "divide-2026-12-20.tar.zst@abc123");
	snprintf(e1.rel_path, sizeof(e1.rel_path), "cold-backups/gdrive-divide-backups/divide-2026-12-20.tar.zst");
	snprintf(e1.sha256, sizeof(e1.sha256), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	snprintf(e1.state, sizeof(e1.state), "COLD");
	snprintf(e1.label, sizeof(e1.label), "divide");
	snprintf(e1.source, sizeof(e1.source), "gdrive:divide-backups");
	snprintf(e1.volume_uuid, sizeof(e1.volume_uuid), "%s", HW_COLD_DEFAULT_UUID);
	e1.size_bytes = 123456789;
	e1.created_at = 1766180000;
	e1.verified_at = 1766180000;
	CHECK_EQ(hw_cold_ledger_upsert(&lg, &e1), 0);

	CHECK_EQ(hw_cold_ledger_save(lpath, &lg), 0);

	char *raw = read_file_all(lpath);
	CHECK(hw_test_json_valid(raw), "saved ledger must be valid JSON");
	free(raw);

	hw_cold_ledger loaded;
	hw_cold_ledger_init(&loaded, &cfg);
	CHECK_EQ(hw_cold_ledger_load(lpath, &loaded), 0);
	CHECK_EQ(loaded.count, 1);
	CHECK_STR(loaded.entries[0].id, e1.id);
	CHECK_STR(loaded.entries[0].sha256, e1.sha256);
	CHECK_STR(loaded.entries[0].state, "COLD");
	CHECK_EQ(loaded.entries[0].size_bytes, 123456789ULL);
	CHECK_EQ(loaded.last_pull_at, 1766180000);

	/* Reconcile with a drive mirror that has an extra entry and newer verified_at. */
	hw_cold_ledger drive;
	hw_cold_ledger_init(&drive, &cfg);
	hw_cold_entry e2 = e1;
	e2.verified_at = 1766190000;
	CHECK_EQ(hw_cold_ledger_upsert(&drive, &e2), 0);

	hw_cold_entry e3;
	memset(&e3, 0, sizeof(e3));
	snprintf(e3.id, sizeof(e3.id), "roblox-pack.hwpk@def456");
	snprintf(e3.rel_path, sizeof(e3.rel_path), "cold-backups/roblox/roblox-pack.hwpk");
	snprintf(e3.sha256, sizeof(e3.sha256), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
	snprintf(e3.state, sizeof(e3.state), "COLD");
	snprintf(e3.label, sizeof(e3.label), "roblox");
	snprintf(e3.source, sizeof(e3.source), "gdrive:holywisp-roblox-archive");
	e3.size_bytes = 987654;
	e3.created_at = 1766185000;
	e3.verified_at = 1766185000;
	CHECK_EQ(hw_cold_ledger_upsert(&drive, &e3), 0);

	CHECK_EQ(hw_cold_ledger_reconcile(&loaded, &drive), 0);
	CHECK_EQ(loaded.count, 2);
	CHECK_EQ(drive.count, 2);
	CHECK_EQ(loaded.entries[0].verified_at, 1766190000);

	hw_cold_ledger_free(&lg);
	hw_cold_ledger_free(&loaded);
	hw_cold_ledger_free(&drive);
	unlink(lpath);
	rmdir(dir);
}

static void test_mark_cold_and_verify(void) {
	char mnt[256];
	make_tmp_dir(mnt, sizeof(mnt), "hw-cold-mnt");
	char f1[PATH_MAX], f2[PATH_MAX];
	join_path(f1, sizeof(f1), mnt, "snap-a.tar.zst");
	join_path(f2, sizeof(f2), mnt, "snap-b.hwpk");
	write_file_str(f1, "cold-archive-payload-alpha");
	write_file_str(f2, "cold-archive-payload-beta");

	hw_cold_config cfg;
	hw_cold_config_default(&cfg);
	hw_cold_volume vol;
	memset(&vol, 0, sizeof(vol));
	vol.state = HW_COLD_STATE_CONNECTED;
	snprintf(vol.uuid, sizeof(vol.uuid), "%s", HW_COLD_DEFAULT_UUID);
	snprintf(vol.slot, sizeof(vol.slot), "%s", HW_COLD_DEFAULT_SLOT);
	snprintf(vol.label, sizeof(vol.label), "cold-2tb");
	snprintf(vol.mount_point, sizeof(vol.mount_point), "%s", mnt);

	hw_cold_ledger lg;
	hw_cold_ledger_init(&lg, &cfg);

	hw_cold_entry e1, e2;
	CHECK_EQ(hw_cold_mark_file(&lg, &vol, f1, "divide", "gdrive:divide-backups", &e1), 0);
	CHECK_EQ(hw_cold_mark_file(&lg, &vol, f2, "roblox", "gdrive:holywisp-roblox-archive", &e2), 0);
	CHECK_STR(e1.rel_path, "snap-a.tar.zst");
	CHECK_STR(e1.state, "COLD");
	CHECK_EQ(strlen(e1.sha256), 64);

	size_t ok = 0, fail = 0, miss = 0;
	CHECK_EQ(hw_cold_verify_entries(&lg, &vol, 0, NULL, &ok, &fail, &miss), 0);
	CHECK_EQ(ok, 2);
	CHECK_EQ(fail, 0);
	CHECK_EQ(miss, 0);

	/* Corrupt f1 and delete f2: verify must catch both. */
	write_file_str(f1, "CORRUPTED-USB-BITFLIP-DATA");
	unlink(f2);
	CHECK_EQ(hw_cold_verify_entries(&lg, &vol, 0, NULL, &ok, &fail, &miss), -1);
	CHECK_EQ(ok, 0);
	CHECK_EQ(fail, 1);
	CHECK_EQ(miss, 1);
	CHECK_STR(lg.entries[0].state, "CORRUPT");

	hw_cold_ledger_free(&lg);
	unlink(f1);
	rmdir(mnt);
}

static void test_render_status_and_list(void) {
	hw_cold_config cfg;
	hw_cold_config_default(&cfg);

	hw_cold_volume vol;
	memset(&vol, 0, sizeof(vol));
	vol.state = HW_COLD_STATE_LOCKED;
	snprintf(vol.uuid, sizeof(vol.uuid), "%s", HW_COLD_DEFAULT_UUID);
	snprintf(vol.model, sizeof(vol.model), "%s", HW_COLD_DEFAULT_MODEL);
	snprintf(vol.slot, sizeof(vol.slot), "%s", HW_COLD_DEFAULT_SLOT);
	snprintf(vol.block_dev, sizeof(vol.block_dev), "/dev/sdb1");
	vol.total_bytes = 2000398934016ULL;

	hw_cold_ledger lg;
	hw_cold_ledger_init(&lg, &cfg);
	hw_cold_entry e;
	memset(&e, 0, sizeof(e));
	snprintf(e.id, sizeof(e.id), "snap@1234");
	snprintf(e.rel_path, sizeof(e.rel_path), "cold-backups/divide/snap.tar.zst");
	snprintf(e.sha256, sizeof(e.sha256), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
	snprintf(e.state, sizeof(e.state), "COLD");
	snprintf(e.label, sizeof(e.label), "divide");
	snprintf(e.source, sizeof(e.source), "gdrive:divide-backups");
	e.size_bytes = 512ULL * 1024ULL * 1024ULL;
	e.created_at = 1766180000;
	CHECK_EQ(hw_cold_ledger_upsert(&lg, &e), 0);

	char *buf = NULL;
	size_t len = 0;
	FILE *mem = open_memstream(&buf, &len);
	CHECK(mem != NULL, "open_memstream failed");
	CHECK_EQ(hw_cold_render_status(&vol, &lg, 0, mem), 0);
	fclose(mem);
	CHECK(strstr(buf, "CONNECTED (LOCKED)") != NULL, "status missing LOCKED pill");
	CHECK(strstr(buf, "udisksctl unlock -b /dev/disk/by-uuid/" HW_COLD_DEFAULT_UUID) != NULL,
	      "status missing udisksctl unlock command");
	CHECK(strstr(buf, "\033[") == NULL, "plain status must not emit ANSI escapes");
	free(buf);

	buf = NULL;
	len = 0;
	mem = open_memstream(&buf, &len);
	CHECK(mem != NULL, "open_memstream failed");
	CHECK_EQ(hw_cold_render_status(&vol, &lg, 1, mem), 0);
	fclose(mem);
	CHECK(strstr(buf, "\033[") != NULL, "colored status must emit ANSI escapes");
	free(buf);

	/* Offline list while DISCONNECTED. */
	vol.state = HW_COLD_STATE_DISCONNECTED;
	buf = NULL;
	len = 0;
	mem = open_memstream(&buf, &len);
	CHECK(mem != NULL, "open_memstream failed");
	CHECK_EQ(hw_cold_render_list(&vol, &lg, 0, mem), 0);
	fclose(mem);
	CHECK(strstr(buf, "DISCONNECTED") != NULL, "list missing DISCONNECTED state");
	CHECK(strstr(buf, "cold-backups/divide/snap.tar.zst") != NULL, "list missing entry path");
	CHECK(strstr(buf, "ba7816bf8f01") != NULL, "list missing short sha256");
	free(buf);

	hw_cold_ledger_free(&lg);
}

static void test_cli_end_to_end(void) {
	char root[PATH_MAX], state_dir[PATH_MAX], mnt_dir[PATH_MAX], snap_file[PATH_MAX];
	make_tmp_dir(root, sizeof(root), "hw-cold-cli");
	join_path(state_dir, sizeof(state_dir), root, "state");
	join_path(mnt_dir, sizeof(mnt_dir), root, "mnt");
	join_path(snap_file, sizeof(snap_file), mnt_dir, "divide-backup.tar.zst");
	CHECK_EQ(mkdir(state_dir, 0755), 0);
	CHECK_EQ(mkdir(mnt_dir, 0755), 0);
	write_file_str(snap_file, "hello-cold-backup-2026");

	char arg_prog[] = "cold";
	char arg_mark[] = "mark-cold";
	char arg_label_k[] = "--label";
	char arg_label_v[] = "divide-nightly";
	char arg_mnt_k[] = "--mount";
	char arg_st_k[] = "--state-dir";
	char arg_nocol[] = "--no-color";

	char *argv_mark[] = {arg_prog, arg_mark, snap_file, arg_label_k, arg_label_v, arg_mnt_k,
	                     mnt_dir,  arg_st_k, state_dir, arg_nocol,   NULL};
	CHECK_EQ(hw_cold_main(10, argv_mark), 0);

	/* Both offline ledger and drive mirror must exist and be valid JSON. */
	char local_lg[PATH_MAX], drive_lg[PATH_MAX];
	join_path(local_lg, sizeof(local_lg), state_dir, "cold-ledger.json");
	join_path(drive_lg, sizeof(drive_lg), mnt_dir, ".holywisp-cold/ledger.json");
	char *raw_l = read_file_all(local_lg);
	char *raw_d = read_file_all(drive_lg);
	CHECK(hw_test_json_valid(raw_l), "offline ledger JSON invalid");
	CHECK(hw_test_json_valid(raw_d), "drive ledger JSON invalid");
	CHECK(strstr(raw_l, "divide-backup.tar.zst") != NULL, "offline ledger missing entry");
	CHECK(strstr(raw_d, "divide-backup.tar.zst") != NULL, "drive ledger missing entry");
	free(raw_l);
	free(raw_d);

	/* verify */
	char arg_verify[] = "verify";
	char *argv_verify[] = {arg_prog, arg_verify, arg_mnt_k, mnt_dir, arg_st_k, state_dir, arg_nocol, NULL};
	CHECK_EQ(hw_cold_main(7, argv_verify), 0);

	/* pull --dry-run */
	char arg_pull[] = "pull";
	char arg_src_k[] = "--source";
	char arg_src_v[] = "gdrive";
	char arg_rem_k[] = "--remote";
	char arg_rem_v[] = "gdrive:divide-backups";
	char arg_dry[] = "--dry-run";
	char *argv_pull[] = {arg_prog,  arg_pull, arg_src_k, arg_src_v, arg_rem_k, arg_rem_v, arg_dry,
	                     arg_mnt_k, mnt_dir,  arg_st_k,  state_dir, arg_nocol, NULL};
	CHECK_EQ(hw_cold_main(12, argv_pull), 0);

	/* eject */
	char arg_eject[] = "eject";
	char *argv_eject[] = {arg_prog, arg_eject, arg_mnt_k, mnt_dir, arg_st_k, state_dir, arg_nocol, NULL};
	CHECK_EQ(hw_cold_main(7, argv_eject), 0);

	raw_l = read_file_all(local_lg);
	CHECK(strstr(raw_l, "\"last_state\": \"DISCONNECTED\"") != NULL, "eject must mark DISCONNECTED");
	free(raw_l);
}

int main(void) {
	RUN(test_config_default_and_load);
	RUN(test_sha256_file);
	RUN(test_probe_states);
	RUN(test_ledger_atomic_and_reconcile);
	RUN(test_mark_cold_and_verify);
	RUN(test_render_status_and_list);
	RUN(test_cli_end_to_end);
	return 0;
}
