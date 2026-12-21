/*
 * tests/test_edge_cli.c - Unit tests for pure-C11 zero-Node.js edge CLI:
 *   list, stats, version, completion, whoami, urls, links.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "npm/edge_cli.h"
#include "test.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

static FILE *open_tmp_out(char path_out[128]) {
	hw_test_tmp(path_out, 128, "edge-cli-out");
	int fd = mkstemp(path_out);
	CHECK(fd >= 0, "mkstemp");
	FILE *f = fdopen(fd, "w+");
	CHECK(f != NULL, "fdopen");
	return f;
}

static size_t read_and_close_tmp(FILE *f, const char *path, char *buf, size_t cap) {
	fflush(f);
	rewind(f);
	size_t n = fread(buf, 1, cap - 1, f);
	buf[n] = '\0';
	fclose(f);
	unlink(path);
	return n;
}

static void write_text_file(const char *path, const char *content) {
	FILE *f = fopen(path, "w");
	CHECK(f != NULL, "fopen write_text_file");
	fputs(content, f);
	fclose(f);
}

static void test_scan_sites_and_urls(void) {
	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "edge-sites");
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL, "mkdtemp sites");

	char p1[256], p2[256], p3[256];
	snprintf(p1, sizeof(p1), "%s/roblox.conf", dir);
	snprintf(p2, sizeof(p2), "%s/fracital.conf", dir);
	snprintf(p3, sizeof(p3), "%s/ignored.txt", dir);

	write_text_file(p1, "# Public Roblox\n"
	                    "server {\n"
	                    "    listen 443;\n"
	                    "    server_name roblox.fracit.al roblox.int.eli.gift;\n"
	                    "}\n");
	write_text_file(p2, "server {\n"
	                    "    server_name fracit.al www.fracit.al _ localhost; # comment\n"
	                    "}\n");
	write_text_file(p3, "server_name should.not.load;\n");

	hw_edge_site_entry sites[16];
	size_t n = hw_edge_scan_sites(dir, sites, 16);
	CHECK_EQ(n, (size_t)2);
	CHECK_STR(sites[0].file, "fracital.conf");
	CHECK_EQ(sites[0].host_count, (size_t)2);
	CHECK_STR(sites[0].hosts[0], "fracit.al");
	CHECK_STR(sites[0].hosts[1], "www.fracit.al");

	CHECK_STR(sites[1].file, "roblox.conf");
	CHECK_EQ(sites[1].host_count, (size_t)2);
	CHECK_STR(sites[1].hosts[0], "roblox.fracit.al");
	CHECK_STR(sites[1].hosts[1], "roblox.int.eli.gift");

	/* Test `urls` plain + JSON output. */
	char out_path[128];
	FILE *f = open_tmp_out(out_path);
	char *argv_plain[] = {(char *)"holywisp", (char *)"urls", (char *)"--no-color"};
	CHECK_EQ(hw_edge_cmd_urls(3, argv_plain, dir, f), 0);
	char buf[4096];
	read_and_close_tmp(f, out_path, buf, sizeof(buf));
	CHECK(strstr(buf, "https://roblox.fracit.al") != NULL, "urls contains roblox.fracit.al");
	CHECK(strstr(buf, "https://fracit.al") != NULL, "urls contains fracit.al");
	CHECK(strstr(buf, "should.not.load") == NULL, "urls ignores non-.conf");

	f = open_tmp_out(out_path);
	char *argv_json[] = {(char *)"holywisp", (char *)"links", (char *)"--json", (char *)"roblox"};
	CHECK_EQ(hw_edge_cmd_urls(4, argv_json, dir, f), 0);
	read_and_close_tmp(f, out_path, buf, sizeof(buf));
	CHECK(hw_test_json_valid(buf), "links json valid");
	CHECK(strstr(buf, "\"count\": 2") != NULL, "filtered links json count=2");
	CHECK(strstr(buf, "\"url\": \"https://roblox.fracit.al\"") != NULL, "json has roblox url");

	unlink(p1);
	unlink(p2);
	unlink(p3);
	rmdir(dir);
}

static void test_scan_procs_and_list(void) {
	char proc_tmpl[128];
	hw_test_tmp(proc_tmpl, sizeof(proc_tmpl), "edge-proc");
	char *proc_root = mkdtemp(proc_tmpl);
	CHECK(proc_root != NULL, "mkdtemp proc");

	char up_path[256], p1_dir[256], p2_dir[256], p3_dir[256];
	snprintf(up_path, sizeof(up_path), "%s/uptime", proc_root);
	write_text_file(up_path, "10000.00 5000.00\n");

	snprintf(p1_dir, sizeof(p1_dir), "%s/4242", proc_root);
	snprintf(p2_dir, sizeof(p2_dir), "%s/4243", proc_root);
	snprintf(p3_dir, sizeof(p3_dir), "%s/4244", proc_root);
	CHECK_EQ(mkdir(p1_dir, 0755), 0);
	CHECK_EQ(mkdir(p2_dir, 0755), 0);
	CHECK_EQ(mkdir(p3_dir, 0755), 0);

	char fpath[320];
	snprintf(fpath, sizeof(fpath), "%s/comm", p1_dir);
	write_text_file(fpath, "holywisp\n");
	snprintf(fpath, sizeof(fpath), "%s/cmdline", p1_dir);
	write_text_file(fpath, "/opt/abulxt-wisp/holywisp");
	snprintf(fpath, sizeof(fpath), "%s/status", p1_dir);
	write_text_file(fpath, "Name:\tholywisp\nVmRSS:\t   65536 kB\nThreads:\t8\n");
	snprintf(fpath, sizeof(fpath), "%s/stat", p1_dir);
	write_text_file(fpath, "4242 (holywisp) S 1 4242 4242 0 -1 0 0 0 0 0 10 20 0 0 20 0 8 0 640000 0 0\n");

	/* Wrapper process mentioning holywisp should be ignored. */
	snprintf(fpath, sizeof(fpath), "%s/comm", p2_dir);
	write_text_file(fpath, "ssh\n");
	snprintf(fpath, sizeof(fpath), "%s/cmdline", p2_dir);
	write_text_file(fpath, "ssh edge holywisp list");

	/* edge-mail process should be matched. */
	snprintf(fpath, sizeof(fpath), "%s/comm", p3_dir);
	write_text_file(fpath, "edge-mail\n");
	snprintf(fpath, sizeof(fpath), "%s/cmdline", p3_dir);
	write_text_file(fpath, "/usr/local/bin/edge-mail");
	snprintf(fpath, sizeof(fpath), "%s/status", p3_dir);
	write_text_file(fpath, "Name:\tedge-mail\nVmRSS:\t   12288 kB\nThreads:\t2\n");

	hw_edge_proc_entry procs[8];
	size_t np = hw_edge_scan_procs(proc_root, procs, 8, 99999);
	CHECK_EQ(np, (size_t)2);
	CHECK_EQ(procs[0].pid, 4242);
	CHECK_STR(procs[0].comm, "holywisp");
	CHECK_EQ(procs[0].rss_bytes, (uint64_t)65536 * 1024ull);
	CHECK_EQ(procs[0].threads, 8);
	CHECK(procs[0].uptime_s >= 0, "uptime parsed");
	CHECK_EQ(procs[1].pid, 4244);
	CHECK_STR(procs[1].comm, "edge-mail");

	/* Render list in both table and JSON mode. */
	char out_path[128];
	FILE *f = open_tmp_out(out_path);
	char *argv_tbl[] = {(char *)"holywisp", (char *)"list", (char *)"--local-only", (char *)"--no-color"};
	CHECK_EQ(hw_edge_cmd_list(4, argv_tbl, proc_root, "/nonexistent-sites-dir", 1, f), 0);
	char buf[4096];
	read_and_close_tmp(f, out_path, buf, sizeof(buf));
	CHECK(strstr(buf, "holywisp") != NULL, "list table contains holywisp");
	CHECK(strstr(buf, "edge-mail") != NULL, "list table contains edge-mail");
	CHECK(strstr(buf, "[ONLINE]") != NULL, "list table has ONLINE pill");
	CHECK(strstr(buf, "64.00 MB") != NULL, "list table formats RSS");

	f = open_tmp_out(out_path);
	char *argv_json[] = {(char *)"holywisp", (char *)"list", (char *)"--json", (char *)"--local-only"};
	CHECK_EQ(hw_edge_cmd_list(4, argv_json, proc_root, "/nonexistent-sites-dir", 1, f), 0);
	read_and_close_tmp(f, out_path, buf, sizeof(buf));
	CHECK(hw_test_json_valid(buf), "list json valid");
	CHECK(strstr(buf, "\"ok\": true") != NULL, "list json ok");
	CHECK(strstr(buf, "\"name\": \"holywisp\"") != NULL, "list json has holywisp");
	CHECK(strstr(buf, "\"pid\": 4242") != NULL, "list json has pid");

	/* Cleanup synthetic /proc. */
	const char *files[] = {"comm", "cmdline", "status", "stat"};
	for (size_t i = 0; i < 4; i++) {
		snprintf(fpath, sizeof(fpath), "%s/%s", p1_dir, files[i]);
		unlink(fpath);
		snprintf(fpath, sizeof(fpath), "%s/%s", p2_dir, files[i]);
		unlink(fpath);
		snprintf(fpath, sizeof(fpath), "%s/%s", p3_dir, files[i]);
		unlink(fpath);
	}
	rmdir(p1_dir);
	rmdir(p2_dir);
	rmdir(p3_dir);
	unlink(up_path);
	rmdir(proc_root);
}

typedef struct {
	int listen_fd;
	const char *body;
} mock_stats_srv;

static void *mock_stats_thread(void *arg) {
	mock_stats_srv *s = (mock_stats_srv *)arg;
	int cfd = accept(s->listen_fd, NULL, NULL);
	if (cfd >= 0) {
		char req[1024];
		ssize_t r = recv(cfd, req, sizeof(req) - 1, 0);
		(void)r;
		char resp[4096];
		int n = snprintf(resp, sizeof(resp),
		                 "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: "
		                 "close\r\n\r\n%s",
		                 strlen(s->body), s->body);
		ssize_t w = send(cfd, resp, (size_t)n, 0);
		(void)w;
		close(cfd);
	}
	return NULL;
}

static void test_stats_http_and_render(void) {
	int lfd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(lfd >= 0, "socket");
	int one = 1;
	setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sa.sin_port = 0;
	CHECK_EQ(bind(lfd, (struct sockaddr *)&sa, sizeof(sa)), 0);
	CHECK_EQ(listen(lfd, 4), 0);
	socklen_t slen = sizeof(sa);
	CHECK_EQ(getsockname(lfd, (struct sockaddr *)&sa, &slen), 0);
	int port = ntohs(sa.sin_port);

	const char *sample = "{\"uptimeSeconds\":3661,\"version\":\"0.5.6\",\"connections\":{\"total\":42,\"active\":3,"
	                     "\"webSocket\":{\"total\":40,\"active\":2},\"webTransport\":{\"total\":2,\"active\":1}},"
	                     "\"streams\":{\"total\":120,\"active\":7},\"bytes\":{\"in\":1048576,\"out\":2097152},"
	                     "\"blocked\":{\"filter\":5,\"egress\":1},\"refused\":{\"connectionRate\":2},"
	                     "\"warpState\":{\"state\":\"ok\"},\"workers\":[{\"index\":0},{\"index\":1}],"
	                     "\"memory\":{\"cgroupBytes\":67108864,\"cgroupMaxBytes\":268435456}}";

	mock_stats_srv srv = {lfd, sample};
	pthread_t th;
	CHECK_EQ(pthread_create(&th, NULL, mock_stats_thread, &srv), 0);

	char port_s[16];
	snprintf(port_s, sizeof(port_s), "%d", port);
	char out_path[128];
	FILE *f = open_tmp_out(out_path);
	char *argv_st[] = {(char *)"holywisp", (char *)"stats", (char *)"--local", port_s, (char *)"--no-color"};
	CHECK_EQ(hw_edge_cmd_stats(5, argv_st, f), 0);
	pthread_join(th, NULL);
	close(lfd);

	char buf[4096];
	read_and_close_tmp(f, out_path, buf, sizeof(buf));
	CHECK(strstr(buf, "[LIVE]") != NULL, "stats dashboard has LIVE pill");
	CHECK(strstr(buf, "2 workers") != NULL, "stats dashboard shows worker count");
	CHECK(strstr(buf, "3 active / 42 total") != NULL, "stats dashboard shows connections");
	CHECK(strstr(buf, "1.00 MB") != NULL, "stats dashboard shows bytes in");
	CHECK(strstr(buf, "2.00 MB") != NULL, "stats dashboard shows bytes out");
	CHECK(strstr(buf, "64.00 MB / 256.00 MB") != NULL, "stats dashboard shows cgroup memory");
}

static void test_version_completion_whoami(void) {
	char out_path[128];
	char buf[4096];

	/* version --json */
	FILE *f = open_tmp_out(out_path);
	char *argv_ver[] = {(char *)"holywisp", (char *)"version", (char *)"--json"};
	CHECK_EQ(hw_edge_cmd_version(3, argv_ver, f), 0);
	read_and_close_tmp(f, out_path, buf, sizeof(buf));
	CHECK(hw_test_json_valid(buf), "version json valid");
	CHECK(strstr(buf, "\"zeroJsCli\": true") != NULL, "version json reports zeroJsCli");

	/* completion bash / zsh / fish */
	const char *shells[] = {"bash", "zsh", "fish"};
	for (size_t i = 0; i < 3; i++) {
		f = open_tmp_out(out_path);
		char *argv_comp[] = {(char *)"holywisp", (char *)"completion", (char *)shells[i]};
		CHECK_EQ(hw_edge_cmd_completion(3, argv_comp, f), 0);
		read_and_close_tmp(f, out_path, buf, sizeof(buf));
		CHECK(strstr(buf, "list") != NULL, "completion includes list");
		CHECK(strstr(buf, "stats") != NULL, "completion includes stats");
		CHECK(strstr(buf, "cold") != NULL, "completion includes cold");
		CHECK(strstr(buf, "bake") != NULL, "completion includes bake");
	}

	/* whoami --json */
	f = open_tmp_out(out_path);
	char *argv_who[] = {(char *)"holywisp", (char *)"whoami", (char *)"--json"};
	CHECK_EQ(hw_edge_cmd_whoami(3, argv_who, f), 0);
	read_and_close_tmp(f, out_path, buf, sizeof(buf));
	CHECK(hw_test_json_valid(buf), "whoami json valid");
	CHECK(strstr(buf, "\"ok\": true") != NULL, "whoami json ok");
	CHECK(strstr(buf, "\"user\":") != NULL, "whoami json has user");
	CHECK(strstr(buf, "\"host\":") != NULL, "whoami json has host");
}

int main(void) {
	RUN(test_scan_sites_and_urls);
	RUN(test_scan_procs_and_list);
	RUN(test_stats_http_and_render);
	RUN(test_version_completion_whoami);
	return 0;
}
