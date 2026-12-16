/*
 * tests/test_worktree_watch.c - Tests for lightweight cross-container worktree monitor
 * (local/Proxmox LXC bind-mount inotify + debounce + symlink flip + SSH spec validation + nginx_conf).
 */
#include "server/dev_hmr.h"
#include "server/nextjs.h"
#include "server/nginx_conf.h"
#include "server/worktree_watch.h"
#include "test.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static void write_str(const char *path, const char *s) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "fopen %s", path);
	fwrite(s, 1, strlen(s), f);
	fclose(f);
}

static void test_spec_parsing_and_security(void) {
	hw_watch_target_cfg cfg;

	CHECK_EQ(hw_watch_parse_spec("/mnt/terp/fracital/dist", &cfg), 0);
	CHECK_EQ(cfg.kind, HW_WATCH_LOCAL);
	CHECK_STR(cfg.source, "/mnt/terp/fracital/dist");

	CHECK_EQ(hw_watch_parse_spec("ssh://terp/srv/fracital/dist", &cfg), 0);
	CHECK_EQ(cfg.kind, HW_WATCH_SSH);
	CHECK_STR(cfg.ssh_host, "terp");
	CHECK_EQ(cfg.ssh_port, 0u);
	CHECK_STR(cfg.source, "/srv/fracital/dist");

	CHECK_EQ(hw_watch_parse_spec("ssh://dev@172.16.5.62:2222/srv/app", &cfg), 0);
	CHECK_EQ(cfg.kind, HW_WATCH_SSH);
	CHECK_STR(cfg.ssh_host, "dev@172.16.5.62");
	CHECK_EQ(cfg.ssh_port, 2222u);
	CHECK_STR(cfg.source, "/srv/app");

	// Security: reject SSH option injection, shell metacharacters, and path traversal.
	CHECK_EQ(hw_watch_parse_spec("ssh://-oProxyCommand=id/srv/app", &cfg), -1);
	CHECK_EQ(hw_watch_parse_spec("ssh://terp/srv/../etc/passwd", &cfg), -1);
	CHECK_EQ(hw_watch_parse_spec("ssh://terp/srv/app;id", &cfg), -1);
	CHECK_EQ(hw_watch_parse_spec("ssh://terp/srv/app$(whoami)", &cfg), -1);
	CHECK_EQ(hw_watch_parse_spec("relative/path", &cfg), -1);
	CHECK_EQ(hw_watch_parse_spec("/tmp/ok/../escape", &cfg), -1);
}

static _Atomic int g_cb_count = 0;
static void on_watch_cb(const char *name, const char *local_path, uint64_t rev, void *ud) {
	(void)name;
	(void)local_path;
	(void)rev;
	(void)ud;
	atomic_fetch_add(&g_cb_count, 1);
}

static void test_local_inotify_and_nextjs_reload(void) {
	char tmp[128];
	snprintf(tmp, sizeof(tmp), "/tmp/hw_wt_watch_%d", (int)getpid());
	char next_dir[256], bid[300], idx[300];
	snprintf(next_dir, sizeof(next_dir), "%s/.next", tmp);
	snprintf(bid, sizeof(bid), "%s/.next/BUILD_ID", tmp);
	snprintf(idx, sizeof(idx), "%s/index.txt", tmp);
	mkdir(tmp, 0755);
	mkdir(next_dir, 0755);
	write_str(bid, "build-1");
	write_str(idx, "v1");

	char err[256] = "";
	hw_nextjs_app *nj = hw_nextjs_new(tmp, NULL, err, sizeof(err));
	CHECK(nj != NULL, "hw_nextjs_new: %s", err);
	hw_dev_hmr *hmr = hw_dev_hmr_new();
	CHECK(hmr != NULL, "hw_dev_hmr_new");
	hw_worktree_watch *w = hw_worktree_watch_new();
	CHECK(w != NULL, "hw_worktree_watch_new");

	hw_watch_target_cfg cfg;
	CHECK_EQ(hw_watch_parse_spec(tmp, &cfg), 0);
	snprintf(cfg.name, sizeof(cfg.name), "fracital-dev");
	cfg.debounce_ms = 50;
	cfg.interval_ms = 100;

	atomic_store(&g_cb_count, 0);
	int wid = hw_worktree_watch_add(w, &cfg, nj, hmr, on_watch_cb, NULL);
	CHECK_EQ(wid, 0);
	CHECK_EQ(hw_worktree_watch_count(w), 1);
	CHECK_EQ(hw_worktree_watch_start(w), 0);

	// Mutate BUILD_ID inside the watched worktree; inotify should trigger reload + HMR + callback!
	write_str(bid, "build-2");
	for (int i = 0; i < 40 && atomic_load(&g_cb_count) == 0; i++) {
		usleep(25000);
	}
	CHECK(atomic_load(&g_cb_count) >= 1, "inotify callback fired on file update");
	CHECK(hw_worktree_watch_rev(w, 0) >= 1, "worktree rev bumped");

	char new_bid[64] = "";
	CHECK_EQ(hw_nextjs_build_id(nj, new_bid, sizeof(new_bid)), 0);
	CHECK_STR(new_bid, "build-2");
	CHECK(hw_dev_hmr_gen(hmr, "fracital-dev", NULL) >= 1, "HMR gen bumped");

	hw_worktree_watch_stop(w);
	hw_worktree_watch_free(w);
	hw_dev_hmr_free(hmr);
	hw_nextjs_free(nj);

	unlink(bid);
	unlink(idx);
	rmdir(next_dir);
	rmdir(tmp);
}

static void test_nginx_conf_watch_directive(void) {
	const char *conf = "http {\n"
	                   "  server {\n"
	                   "    listen 443;\n"
	                   "    server_name fracit.al;\n"
	                   "    watch_worktree /mnt/terp/fracital/dist debounce=100;\n"
	                   "    watch_worktree ssh://terp/srv/abstract/dist to=/var/cache/holywisp/abstract interval=5s;\n"
	                   "  }\n"
	                   "}\n";
	char err[256] = "";
	hw_nginx_config *cfg = hw_nginx_config_parse_str(conf, "watch.conf", NULL, err, sizeof(err));
	CHECK(cfg != NULL, "watch.conf parsed: %s", err);
	CHECK_EQ(cfg->server_count, 1);
	CHECK_EQ(cfg->servers[0].watch_count, 2);
	CHECK_EQ(cfg->servers[0].watches[0].kind, HW_WATCH_LOCAL);
	CHECK_STR(cfg->servers[0].watches[0].source, "/mnt/terp/fracital/dist");
	CHECK_EQ(cfg->servers[0].watches[0].debounce_ms, 100u);
	CHECK_EQ(cfg->servers[0].watches[1].kind, HW_WATCH_SSH);
	CHECK_STR(cfg->servers[0].watches[1].ssh_host, "terp");
	CHECK_STR(cfg->servers[0].watches[1].source, "/srv/abstract/dist");
	CHECK_STR(cfg->servers[0].watches[1].local_dest, "/var/cache/holywisp/abstract");
	CHECK_EQ(cfg->servers[0].watches[1].interval_ms, 5000u);
	hw_nginx_config_free(cfg);
}

int main(void) {
	RUN(test_spec_parsing_and_security);
	RUN(test_local_inotify_and_nextjs_reload);
	RUN(test_nginx_conf_watch_directive);
	return 0;
}
