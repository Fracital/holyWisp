/*
 * tests/test_hw_env.c - Pure C11 unit tests for the holyWisp development environment runtime
 * (registry, network slot allocation, overlayfs + differential snapshots, bubblewrap sandbox,
 * per-env sshd config, and host-bench-first capacity routing).
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "holywisp/buf.h"
#include "holywisp/env.h"

#include "test.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static char g_state_dir[256];

static void rm_rf_dir(const char *path) {
	if (!path || !path[0]) return;
	struct stat st;
	if (lstat(path, &st) != 0) return;
	if (!S_ISDIR(st.st_mode)) {
		(void)unlink(path);
		return;
	}
	DIR *d = opendir(path);
	if (d) {
		struct dirent *ent;
		while ((ent = readdir(d)) != NULL) {
			if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
			char child[1024];
			snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
			rm_rf_dir(child);
		}
		closedir(d);
	}
	(void)rmdir(path);
}

static void cleanup_state_dir(void) {
	if (g_state_dir[0]) rm_rf_dir(g_state_dir);
}

static int argv_has(const char *const *argv, const char *needle) {
	for (size_t i = 0; argv[i] != NULL; i++) {
		if (strcmp(argv[i], needle) == 0) return 1;
	}
	return 0;
}

static int argv_has_pair(const char *const *argv, const char *flag, const char *val) {
	for (size_t i = 0; argv[i] != NULL && argv[i + 1] != NULL; i++) {
		if (strcmp(argv[i], flag) == 0 && strcmp(argv[i + 1], val) == 0) return 1;
	}
	return 0;
}

static void test_registry_crud_and_validation(void) {
	CHECK_EQ(hw_env_valid_ident("valid-env_1", HW_ENV_ID_MAX), 1);
	CHECK_EQ(hw_env_valid_ident("../escape", HW_ENV_ID_MAX), 0);
	CHECK_EQ(hw_env_valid_ident("a;rm", HW_ENV_ID_MAX), 0);
	CHECK_EQ(hw_env_valid_ident("", HW_ENV_ID_MAX), 0);

	hw_env_create_req bad_req;
	memset(&bad_req, 0, sizeof(bad_req));
	hw_env_record rec;
	char err[256] = "";

	bad_req.id = "../escape";
	CHECK_EQ(hw_env_registry_create(&bad_req, &rec, err, sizeof(err)), -1);
	bad_req.id = "a;rm";
	CHECK_EQ(hw_env_registry_create(&bad_req, &rec, err, sizeof(err)), -1);

	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	req.id = "unit-reg-1";
	req.owner = "vida";
	req.device = "devbox";
	req.os = "linux";
	req.arch = "x86_64";

	CHECK_EQ(hw_env_registry_create(&req, &rec, err, sizeof(err)), 0);
	CHECK_STR(rec.id, "unit-reg-1");
	CHECK_STR(rec.owner, "vida");
	CHECK_STR(rec.device, "devbox");
	CHECK_STR(rec.os, "linux");
	CHECK(rec.slot >= HW_ENV_SLOT_MIN && rec.slot <= HW_ENV_SLOT_MAX, "slot in range");

	hw_env_record loaded;
	memset(&loaded, 0, sizeof(loaded));
	CHECK_EQ(hw_env_registry_load("unit-reg-1", &loaded, err, sizeof(err)), 0);
	CHECK_STR(loaded.id, rec.id);
	CHECK_STR(loaded.private_ip, rec.private_ip);
	CHECK_EQ(loaded.ssh_port, rec.ssh_port);
	CHECK_EQ(loaded.dev_port, rec.dev_port);

	hw_env_record *list = calloc(HW_ENV_MAX_RECORDS, sizeof(*list));
	CHECK(list != NULL, "calloc list");
	size_t count = 0;
	CHECK_EQ(hw_env_registry_list(list, HW_ENV_MAX_RECORDS, &count), 0);
	CHECK(count >= 1, "at least one env listed");
	int found = 0;
	for (size_t i = 0; i < count; i++) {
		if (strcmp(list[i].id, "unit-reg-1") == 0) found = 1;
	}
	CHECK_EQ(found, 1);
	free(list);

	CHECK_EQ(hw_env_registry_delete("unit-reg-1", err, sizeof(err)), 0);
	CHECK_EQ(hw_env_registry_load("unit-reg-1", &loaded, err, sizeof(err)), -1);
}

static void test_net_slots_and_fleet_ips(void) {
	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	snprintf(rec.id, sizeof(rec.id), "net-slot-7");

	CHECK_EQ(hw_env_net_assign_slot(7, &rec), 0);
	CHECK_STR(rec.private_ip, "127.0.10.7");
	CHECK_EQ(rec.ssh_port, (uint16_t)(HW_ENV_SSH_PORT_0 + 7));
	CHECK_EQ(rec.dev_port, (uint16_t)(HW_ENV_DEV_PORT_0 + 7));

	CHECK_EQ(hw_env_net_assign_slot(0, &rec), -1);
	CHECK_EQ(hw_env_net_assign_slot(1, &rec), -1);
	CHECK_EQ(hw_env_net_assign_slot(255, &rec), -1);

	CHECK_EQ(hw_env_net_is_fleet_guest_ip("172.16.5.217"), 1);
	CHECK_EQ(hw_env_net_is_fleet_guest_ip("172.16.5.222"), 1);
	CHECK_EQ(hw_env_net_is_fleet_guest_ip("172.16.5.10"), 1);
	CHECK_EQ(hw_env_net_is_fleet_guest_ip("127.0.10.2"), 0);

	char int_url[HW_ENV_URL_MAX] = "";
	char vibeos_url[HW_ENV_URL_MAX] = "";
	CHECK_EQ(hw_env_net_format_urls("demo-env", int_url, sizeof(int_url), vibeos_url, sizeof(vibeos_url)), 0);
	CHECK_STR(int_url, "https://demo-env.env.int.eli.gift/");
	CHECK_STR(vibeos_url, "https://vibeos.fracit.al/env/demo-env");
}

static void test_overlay_argv_and_snapshot_roundtrip(void) {
	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	req.id = "unit-ovl-1";
	req.os = "linux";

	hw_env_record rec;
	char err[256] = "";
	CHECK_EQ(hw_env_registry_create(&req, &rec, err, sizeof(err)), 0);
	CHECK_EQ(hw_env_overlay_prepare_dirs(&rec, err, sizeof(err)), 0);

	char opt_buf[2048] = "";
	const char *argv[16];
	memset(argv, 0, sizeof(argv));
	int argc = hw_env_overlay_build_mount_argv(&rec, opt_buf, sizeof(opt_buf), argv);
	CHECK(argc > 0, "mount argv built");
	CHECK(argv[0] != NULL && strcmp(argv[0], "fuse-overlayfs") == 0, "fuse-overlayfs binary");
	CHECK(strstr(opt_buf, "lowerdir=") != NULL, "lowerdir present");
	CHECK(strstr(opt_buf, "upperdir=") != NULL, "upperdir present");
	CHECK(strstr(opt_buf, "workdir=") != NULL, "workdir present");

	char marker_path[HW_ENV_PATH_MAX + 64];
	snprintf(marker_path, sizeof(marker_path), "%s/marker.txt", rec.upper_dir);
	FILE *f = fopen(marker_path, "wb");
	CHECK(f != NULL, "open marker file");
	fputs("upper-layer-snapshot-payload\n", f);
	fclose(f);

	char snap_path[HW_ENV_PATH_MAX + 128] = "";
	uint64_t snap_bytes = 0;
	CHECK_EQ(
	    hw_env_overlay_snapshot_create(&rec, "snap-rt", snap_path, sizeof(snap_path), &snap_bytes, err, sizeof(err)),
	    0);
	CHECK(snap_bytes > 0, "snapshot non-empty");
	CHECK(strstr(snap_path, ".tar.zst") != NULL, "tar.zst extension");

	CHECK_EQ(unlink(marker_path), 0);
	CHECK(access(marker_path, F_OK) != 0, "marker removed before restore");

	CHECK_EQ(hw_env_overlay_snapshot_restore(&rec, "snap-rt", err, sizeof(err)), 0);
	FILE *rf = fopen(marker_path, "rb");
	CHECK(rf != NULL, "marker restored");
	char line[128] = "";
	CHECK(fgets(line, sizeof(line), rf) != NULL, "read restored marker");
	fclose(rf);
	CHECK_STR(line, "upper-layer-snapshot-payload\n");

	CHECK_EQ(hw_env_registry_delete("unit-ovl-1", err, sizeof(err)), 0);
}

static void test_sandbox_argv_and_bwrap_exec(void) {
	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	req.id = "unit-sbx-1";
	req.os = "linux";

	hw_env_record rec;
	char err[256] = "";
	CHECK_EQ(hw_env_registry_create(&req, &rec, err, sizeof(err)), 0);
	CHECK_EQ(hw_env_overlay_prepare_dirs(&rec, err, sizeof(err)), 0);

	char pool[4096];
	const char *argv[HW_ENV_MAX_ARGV];
	memset(argv, 0, sizeof(argv));
	int argc = hw_env_sandbox_build_argv(&rec, "echo ENV_SANDBOX_OK", pool, sizeof(pool), argv);
	CHECK(argc > 0, "sandbox argv built");
	CHECK(argv_has(argv, "--unshare-user"), "--unshare-user");
	CHECK(argv_has(argv, "--unshare-pid"), "--unshare-pid");
	CHECK(argv_has(argv, "--unshare-ipc"), "--unshare-ipc");
	CHECK(argv_has(argv, "--unshare-uts"), "--unshare-uts");
	CHECK(argv_has(argv, "--die-with-parent"), "--die-with-parent");
	CHECK(argv_has(argv, "--new-session"), "--new-session");
	if (access("/proc/sys/user/max_user_namespaces", W_OK) == 0) {
		CHECK(argv_has(argv, "--disable-userns"), "--disable-userns");
	}
	CHECK(argv_has_pair(argv, "--cap-drop", "ALL"), "--cap-drop ALL");

	hw_buf out;
	hw_buf_init(&out);
	hw_env_exec_result res;
	memset(&res, 0, sizeof(res));
	CHECK_EQ(hw_env_sandbox_exec(&rec, "echo ENV_SANDBOX_OK", 10000, &out, &res, err, sizeof(err)), 0);
	CHECK_EQ(res.exit_code, 0);
	CHECK_EQ(hw_buf_append_u8(&out, '\0'), 0);
	const char *text = (const char *)hw_buf_head(&out);
	CHECK(text != NULL && strstr(text, "ENV_SANDBOX_OK") != NULL, "bwrap echoed ENV_SANDBOX_OK");
	hw_buf_free(&out);

	CHECK_EQ(hw_env_registry_delete("unit-sbx-1", err, sizeof(err)), 0);
}

static void test_ssh_config_and_cmd(void) {
	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	req.id = "unit-ssh-1";
	req.owner = "vida";
	req.os = "linux";

	hw_env_record rec;
	char err[256] = "";
	CHECK_EQ(hw_env_registry_create(&req, &rec, err, sizeof(err)), 0);
	CHECK_EQ(hw_env_overlay_prepare_dirs(&rec, err, sizeof(err)), 0);

	char cfg_path[HW_ENV_PATH_MAX] = "";
	CHECK_EQ(hw_env_ssh_write_config(&rec, cfg_path, sizeof(cfg_path), err, sizeof(err)), 0);

	FILE *f = fopen(cfg_path, "rb");
	CHECK(f != NULL, "open sshd_config");
	char cfg_buf[4096];
	size_t n = fread(cfg_buf, 1, sizeof(cfg_buf) - 1, f);
	fclose(f);
	cfg_buf[n] = '\0';

	CHECK(strstr(cfg_buf, "PermitRootLogin no") != NULL, "PermitRootLogin no");
	CHECK(strstr(cfg_buf, "PasswordAuthentication no") != NULL, "PasswordAuthentication no");
	CHECK(strstr(cfg_buf, "ListenAddress 127.0.10.") != NULL, "ListenAddress 127.0.10.");

	char local_cmd[512] = "";
	char jump_cmd[512] = "";
	CHECK_EQ(hw_env_ssh_format_cmd(&rec, 0, NULL, local_cmd, sizeof(local_cmd)), 0);
	CHECK_EQ(hw_env_ssh_format_cmd(&rec, 1, NULL, jump_cmd, sizeof(jump_cmd)), 0);
	CHECK(strstr(local_cmd, rec.private_ip) != NULL, "local cmd has private_ip");
	CHECK(strstr(jump_cmd, "-J dev@172.16.5.217") != NULL, "jump cmd has ProxyJump");

	CHECK_EQ(hw_env_registry_delete("unit-ssh-1", err, sizeof(err)), 0);
}

static void test_capacity_router_eval(void) {
	hw_ci_bench_probe_result bench;
	hw_env_capacity_decision dec;

	memset(&bench, 0, sizeof(bench));
	bench.state = HW_BENCH_OK;
	bench.load1 = 1.5;
	bench.mem_available_gib = 10.0;
	bench.disk_free_gib = 100.0;
	hw_env_capacity_route_eval(HW_ENV_WORK_INTERACTIVE, &bench, 0, &dec);
	CHECK_STR(dec.target_host, "devbox");
	CHECK_EQ(dec.deferred, 0);

	hw_env_capacity_route_eval(HW_ENV_WORK_COMPILE, &bench, 0, &dec);
	CHECK_STR(dec.target_host, "host-bench");
	CHECK_EQ(dec.deferred, 0);

	memset(&bench, 0, sizeof(bench));
	bench.state = HW_BENCH_DOWN;
	hw_env_capacity_route_eval(HW_ENV_WORK_COMPILE, &bench, 0, &dec);
	CHECK_STR(dec.target_host, "devbox");
	CHECK_EQ(dec.deferred, 0);

	memset(&bench, 0, sizeof(bench));
	bench.state = HW_BENCH_BUSY;
	hw_env_capacity_route_eval(HW_ENV_WORK_COMPILE, &bench, 1, &dec);
	CHECK_EQ(dec.deferred, 1);
}

static void test_pinned_repo_profiles(void) {
	size_t count = 0;
	const hw_env_profile *all = hw_env_profile_all(&count);
	CHECK(all != NULL, "profiles table non-null");
	CHECK_EQ(count, (size_t)15);

	const hw_env_profile *hw = hw_env_profile_find("holyWisp");
	CHECK(hw != NULL, "holyWisp profile found");
	CHECK_STR(hw->slug, "holyWisp");

	const hw_env_profile *pm = hw_env_profile_find("powermouse");
	CHECK(pm != NULL, "powermouse alias found");
	CHECK_STR(pm->slug, "powerMouse");

	const hw_env_profile *vb = hw_env_profile_find("vibeos");
	CHECK(vb != NULL, "vibeos profile found");
	CHECK_EQ(vb->uses_vibe_sess, 1);

	const hw_env_profile *ap = hw_env_profile_find("agentic-patches");
	CHECK(ap != NULL, "agentic-patches profile found");
	CHECK_EQ(ap->uses_agy_host, 1);

	const hw_env_profile *wb = hw_env_profile_find("wisp.baby");
	CHECK(wb != NULL, "wisp.baby profile found");

	CHECK(hw_env_profile_find("nonexistent") == NULL, "unknown profile returns NULL");

	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	req.id = "unit-prof-1";
	req.repo = "holyWisp";

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	char err[256] = "";
	CHECK_EQ(hw_env_registry_create(&req, &rec, err, sizeof(err)), 0);
	CHECK_STR(rec.repo, "holyWisp");
	CHECK(rec.toolchain[0] != '\0', "rec.toolchain populated");
	CHECK(rec.vibe_sess_url[0] != '\0', "rec.vibe_sess_url populated");

	hw_env_record loaded;
	memset(&loaded, 0, sizeof(loaded));
	CHECK_EQ(hw_env_registry_load("unit-prof-1", &loaded, err, sizeof(err)), 0);
	CHECK_STR(loaded.repo, rec.repo);
	CHECK_STR(loaded.toolchain, rec.toolchain);
	CHECK_STR(loaded.vibe_sess_url, rec.vibe_sess_url);

	CHECK_EQ(hw_env_registry_delete("unit-prof-1", err, sizeof(err)), 0);
}

static void test_sandbox_shared_caches(void) {
	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	req.id = "unit-cache-1";
	req.os = "linux";

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	char err[256] = "";
	CHECK_EQ(hw_env_registry_create(&req, &rec, err, sizeof(err)), 0);
	CHECK_EQ(hw_env_overlay_prepare_dirs(&rec, err, sizeof(err)), 0);

	char pool[8192];
	const char *argv[HW_ENV_MAX_ARGV];
	memset(argv, 0, sizeof(argv));
	int argc = hw_env_sandbox_build_argv(&rec, "echo CACHE_CHECK", pool, sizeof(pool), argv);
	CHECK(argc > 0, "sandbox argv built");
	CHECK(argv_has(argv, "/tmp/hw-cache/ccache"), "ccache shared cache mount present");
	CHECK(argv_has(argv, "/tmp/hw-cache/cargo/registry"), "cargo registry shared cache mount present");
	const char *home_dir = getenv("HOME");
	if (!home_dir || !home_dir[0]) home_dir = "/home/dev";
	char ida_dir[HW_ENV_PATH_MAX], ida_lic[HW_ENV_PATH_MAX], blender_dir[HW_ENV_PATH_MAX], node_dir[HW_ENV_PATH_MAX];
	snprintf(ida_dir, sizeof(ida_dir), "%s/ida-pro-9.5", home_dir);
	snprintf(ida_lic, sizeof(ida_lic), "%s/idapro.hexlic", home_dir);
	snprintf(blender_dir, sizeof(blender_dir), "%s/.local/opt/blender-5.3.0-linux-x64", home_dir);
	snprintf(node_dir, sizeof(node_dir), "%s/.local/opt/node", home_dir);
	CHECK(argv_has_pair(argv, ida_dir, "/tmp/hw-tools/ida-pro-9.5"), "IDA Pro 9.5 ro-bind present");
	CHECK(argv_has_pair(argv, ida_lic, "/tmp/hw-tools/idapro.hexlic"), "IDA license ro-bind present");
	CHECK(argv_has_pair(argv, blender_dir, "/tmp/hw-tools/blender-5.3.0-linux-x64"), "Blender ro-bind present");
	CHECK(argv_has_pair(argv, node_dir, "/tmp/hw-tools/node"), "Node ro-bind present");

	char ssh_conf[HW_ENV_PATH_MAX];
	snprintf(ssh_conf, sizeof(ssh_conf), "%s/20-holywisp-envs.conf", g_state_dir);
	struct stat st;
	CHECK_EQ(stat(ssh_conf, &st), 0);
	CHECK_EQ((st.st_mode & 0777), 0600);
	FILE *sf = fopen(ssh_conf, "rb");
	CHECK(sf != NULL, "ssh client config readable");
	char sbuf[2048] = "";
	size_t sn = fread(sbuf, 1, sizeof(sbuf) - 1, sf);
	sbuf[sn] = '\0';
	fclose(sf);
	CHECK(strstr(sbuf, "Host hw-env-unit-cache-1\n") != NULL, "Host hw-env-unit-cache-1 stanza written");
	CHECK(strstr(sbuf, "User vida\n") != NULL, "User vida written");

	CHECK_EQ(hw_env_registry_delete("unit-cache-1", err, sizeof(err)), 0);
	sf = fopen(ssh_conf, "rb");
	CHECK(sf != NULL, "ssh client config readable after delete");
	sn = fread(sbuf, 1, sizeof(sbuf) - 1, sf);
	sbuf[sn] = '\0';
	fclose(sf);
	CHECK(strstr(sbuf, "Host hw-env-unit-cache-1\n") == NULL, "Host stanza removed after delete");
}

static void test_portable_export_import_bundle(void) {
	hw_env_create_req req;
	memset(&req, 0, sizeof(req));
	req.id = "unit-export-1";
	req.repo = "holyWisp";

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));
	char err[256] = "";
	CHECK_EQ(hw_env_registry_create(&req, &rec, err, sizeof(err)), 0);
	CHECK_EQ(hw_env_overlay_prepare_dirs(&rec, err, sizeof(err)), 0);

	const char *payload = "portable-bundle-marker-content\n";
	char marker_path[HW_ENV_PATH_MAX + 64];
	snprintf(marker_path, sizeof(marker_path), "%s/bundle_marker.txt", rec.upper_dir);
	FILE *f = fopen(marker_path, "wb");
	CHECK(f != NULL, "open bundle marker file");
	fputs(payload, f);
	fclose(f);

	char bundle_path[256];
	snprintf(bundle_path, sizeof(bundle_path), "/tmp/hw_env_bundle_%ld.tar.zst", (long)getpid());
	(void)unlink(bundle_path);

	uint64_t bytes = 0;
	CHECK_EQ(hw_env_export_bundle(&rec, bundle_path, &bytes, err, sizeof(err)), 0);
	CHECK(bytes > 0, "exported bundle non-empty");

	hw_env_record imported;
	memset(&imported, 0, sizeof(imported));
	CHECK_EQ(hw_env_import_bundle(bundle_path, "unit-imported-1", &imported, err, sizeof(err)), 0);
	CHECK_STR(imported.id, "unit-imported-1");
	CHECK_STR(imported.repo, "holyWisp");

	char imported_marker[HW_ENV_PATH_MAX + 64];
	snprintf(imported_marker, sizeof(imported_marker), "%s/bundle_marker.txt", imported.upper_dir);
	FILE *rf = fopen(imported_marker, "rb");
	CHECK(rf != NULL, "imported marker exists");
	char line[128] = "";
	CHECK(fgets(line, sizeof(line), rf) != NULL, "read imported marker");
	fclose(rf);
	CHECK_STR(line, payload);

	(void)unlink(bundle_path);
	CHECK_EQ(hw_env_registry_delete("unit-imported-1", err, sizeof(err)), 0);
	CHECK_EQ(hw_env_registry_delete("unit-export-1", err, sizeof(err)), 0);
}

int main(void) {
	snprintf(g_state_dir, sizeof(g_state_dir), "/tmp/hw_env_test_%ld", (long)getpid());
	rm_rf_dir(g_state_dir);
	CHECK_EQ(mkdir(g_state_dir, 0700), 0);
	CHECK_EQ(setenv("HOLYWISP_ENV_STATE_DIR", g_state_dir, 1), 0);
	char ssh_conf_env[HW_ENV_PATH_MAX];
	snprintf(ssh_conf_env, sizeof(ssh_conf_env), "%s/20-holywisp-envs.conf", g_state_dir);
	CHECK_EQ(setenv("HOLYWISP_ENV_SSH_CLIENT_CONF", ssh_conf_env, 1), 0);
	atexit(cleanup_state_dir);

	RUN(test_registry_crud_and_validation);
	RUN(test_net_slots_and_fleet_ips);
	RUN(test_overlay_argv_and_snapshot_roundtrip);
	RUN(test_sandbox_argv_and_bwrap_exec);
	RUN(test_ssh_config_and_cmd);
	RUN(test_capacity_router_eval);
	RUN(test_pinned_repo_profiles);
	RUN(test_sandbox_shared_caches);
	RUN(test_portable_export_import_bundle);
	return 0;
}
