/*
 * tests/test_hw_ops_backup.c - Unit and loopback HTTP tests for src/mcp/hw_ops_backup.{h,c}.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_backup.h"
#include "test.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

static void test_validate_snapshot_id(void) {
	char out[128];
	CHECK_EQ(hw_backup_validate_snapshot_id("latest", out, sizeof(out)), 0);
	CHECK_STR(out, "latest");
	CHECK_EQ(hw_backup_validate_snapshot_id("", out, sizeof(out)), 0);
	CHECK_STR(out, "latest");
	CHECK_EQ(hw_backup_validate_snapshot_id("655c072a", out, sizeof(out)), 0);
	CHECK_STR(out, "655c072a");
	CHECK_EQ(hw_backup_validate_snapshot_id("655c072ad4bf208e95d1591d6bab1378cdd4023c25c605b3f24356bfec841422", out,
	                                        sizeof(out)),
	         0);
	CHECK_EQ(hw_backup_validate_snapshot_id("latest; rm -rf /", out, sizeof(out)), -1);
	CHECK_EQ(hw_backup_validate_snapshot_id("../etc/passwd", out, sizeof(out)), -1);
	CHECK_EQ(hw_backup_validate_snapshot_id("abc", out, sizeof(out)), -1);
}

static void test_normalize_path(void) {
	char out[1024];
	CHECK_EQ(hw_backup_normalize_path("", out, sizeof(out)), 0);
	CHECK_STR(out, "/");
	CHECK_EQ(hw_backup_normalize_path("/", out, sizeof(out)), 0);
	CHECK_STR(out, "/");
	CHECK_EQ(hw_backup_normalize_path("/var/backups/divide-stage/", out, sizeof(out)), 0);
	CHECK_STR(out, "/var/backups/divide-stage");
	CHECK_EQ(hw_backup_normalize_path("/etc//pve/./qemu-server", out, sizeof(out)), 0);
	CHECK_STR(out, "/etc/pve/qemu-server");
	CHECK_EQ(hw_backup_normalize_path("etc/pve", out, sizeof(out)), -1);
	CHECK_EQ(hw_backup_normalize_path("/var/../etc/shadow", out, sizeof(out)), -1);
}

static void test_shell_quote_and_patterns(void) {
	char out[512];
	CHECK_EQ(hw_backup_shell_quote("/etc/hosts", out, sizeof(out)), 0);
	CHECK_STR(out, "'/etc/hosts'");
	CHECK_EQ(hw_backup_shell_quote("a'b", out, sizeof(out)), 0);
	CHECK_STR(out, "'a'\\''b'");

	CHECK_EQ(hw_backup_validate_search_pattern("*.env", out, sizeof(out)), 0);
	CHECK_STR(out, "*.env");
	CHECK_EQ(hw_backup_validate_search_pattern("", out, sizeof(out)), -1);
	CHECK_EQ(hw_backup_validate_search_pattern("   ", out, sizeof(out)), -1);

	CHECK_EQ(hw_backup_validate_read_data_subset("5%", out, sizeof(out)), 0);
	CHECK_STR(out, "5%");
	CHECK_EQ(hw_backup_validate_read_data_subset("1/20", out, sizeof(out)), 0);
	CHECK_STR(out, "1/20");
	CHECK_EQ(hw_backup_validate_read_data_subset("bad;id", out, sizeof(out)), -1);
}

static void test_parse_ls_and_find_and_format(void) {
	const char *snap_paths[] = {"/etc/pve", "/etc/hosts", "/var/backups/divide-stage"};
	hw_backup_entry *entries = NULL;
	size_t cnt = 0;

	CHECK_EQ(hw_backup_parse_ls_output("", "/", snap_paths, 3, &entries, &cnt), 0);
	CHECK_EQ(cnt, 2);
	CHECK_STR(entries[0].path, "/etc");
	CHECK_STR(entries[1].path, "/var");
	free(entries);

	const char *ndjson = "{\"message_type\":\"snapshot\",\"id\":\"655c072a\"}\n"
	                     "{\"path\":\"/var/backups/divide-stage\",\"type\":\"dir\"}\n"
	                     "{\"path\":\"/var/backups/divide-stage/notes.txt\",\"type\":\"file\",\"size\":42}\n"
	                     "{\"path\":\"/var/backups/divide-stage/edge\",\"type\":\"dir\",\"size\":0}\n"
	                     "{\"path\":\"/var/backups/divide-stage/edge/etc/holywisp\",\"type\":\"dir\",\"size\":0}\n"
	                     "{\"path\":\"/var/backups/divide-stage/amph\",\"type\":\"dir\",\"size\":0}\n";
	CHECK_EQ(hw_backup_parse_ls_output(ndjson, "/var/backups/divide-stage", NULL, 0, &entries, &cnt), 0);
	CHECK_EQ(cnt, 3);
	CHECK_STR(entries[0].type, "dir");
	CHECK_STR(entries[0].name, "amph");
	CHECK_STR(entries[1].type, "dir");
	CHECK_STR(entries[1].name, "edge");
	CHECK_STR(entries[2].type, "file");
	CHECK_STR(entries[2].name, "notes.txt");
	CHECK_EQ(entries[2].size, 42);
	free(entries);

	const char *find_json = "[{\"snapshot\":\"655c072a\",\"matches\":["
	                        "{\"path\":\"/var/backups/divide-stage/edge/etc/holywisp/holywisp.conf\","
	                        "\"type\":\"file\",\"size\":2048}]}]";
	hw_backup_find_match *matches = NULL;
	size_t mcnt = 0;
	CHECK_EQ(hw_backup_parse_find_output(find_json, &matches, &mcnt), 0);
	CHECK_EQ(mcnt, 1);
	CHECK_EQ(matches[0].size, 2048);
	free(matches);

	char sbuf[32];
	hw_backup_format_bytes(0, sbuf, sizeof(sbuf));
	CHECK_STR(sbuf, "0 B");
	hw_backup_format_bytes(2048, sbuf, sizeof(sbuf));
	CHECK_STR(sbuf, "2.0 KiB");
}

static void test_render_text(void) {
	char out[4096];
	const char *st_json = "{\"host\":\"divide\",\"repository\":\"rclone:gdrive:divide-backups\","
	                      "\"status\":\"ok\",\"snapshotId\":\"655c072a1234\",\"snapshotCount\":4,"
	                      "\"finishedAt\":\"2026-12-25T03:51:43Z\",\"durationSec\":165,"
	                      "\"totalBytesProcessed\":2048,\"dataAddedPackedBytes\":1024,"
	                      "\"remoteSize\":{\"count\":441,\"bytes\":7607731827},"
	                      "\"terpdb\":{\"status\":\"ok\",\"bytes\":3755669594},"
	                      "\"containerList\":[{\"vmid\":201,\"name\":\"edge\",\"status\":\"ok\","
	                      "\"stagedBytes\":357351659,\"durationSec\":12}]}";
	CHECK_EQ(hw_backup_render_status_text(st_json, out, sizeof(out)), 0);
	CHECK(strstr(out, "holyWisp Backup Status (divide)") != NULL, "missing header");
	CHECK(strstr(out, "655c072a (4 total)") != NULL, "missing snapshot");
	CHECK(strstr(out, "Drive Size") != NULL, "missing drive size");
	CHECK(strstr(out, "terp.db") != NULL, "missing terpdb");
	CHECK(strstr(out, "CT 201 edge") != NULL, "missing container row");

	const char *sn_json = "[{\"id\":\"655c072a1234\",\"short_id\":\"655c072a\",\"time\":\"2026-12-19T03:48:45Z\","
	                      "\"hostname\":\"divide\",\"tags\":[\"auto\"],\"summary\":{\"total_bytes_processed\":2048}}]";
	CHECK_EQ(hw_backup_render_snapshots_text(sn_json, out, sizeof(out)), 0);
	CHECK(strstr(out, "655c072a") != NULL, "missing snap id");
	CHECK(strstr(out, "2.0 KiB") != NULL, "missing snap size");
}

struct probe_state {
	int calls;
	int jump_only;
};

static int fake_probe(const char *host, const char *identity_file, const char *remote_cmd, char *stdout_buf,
                      size_t stdout_cap, void *ud) {
	(void)remote_cmd;
	struct probe_state *ps = (struct probe_state *)ud;
	ps->calls++;
	if (!ps->jump_only && host && strcmp(host, HW_BACKUP_DEFAULT_HOST) == 0 && identity_file &&
	    strcmp(identity_file, "/tmp/good-key") == 0) {
		snprintf(stdout_buf, stdout_cap, "OK\n");
		return 0;
	}
	if (ps->jump_only && host && strcmp(host, HW_BACKUP_DEFAULT_WISP_JUMP_HOST) == 0 && identity_file &&
	    strcmp(identity_file, "/tmp/wisp-key") == 0) {
		snprintf(stdout_buf, stdout_cap, "OK\n");
		return 0;
	}
	return 1;
}

static void test_resolve_connection(void) {
	const char *keys1[] = {"/tmp/bad-key", "/tmp/good-key"};
	struct probe_state ps1 = {0, 0};
	hw_backup_conn_opts o1;
	memset(&o1, 0, sizeof(o1));
	o1.candidate_keys = keys1;
	o1.candidate_key_count = 2;
	o1.probe_fn = fake_probe;
	o1.probe_ud = &ps1;
	hw_backup_conn c1;
	char err[256] = {0};
	CHECK_EQ(hw_backup_resolve_connection(&o1, &c1, err, sizeof(err)), 0);
	CHECK_STR(c1.host, HW_BACKUP_DEFAULT_HOST);
	CHECK_STR(c1.identity_file, "/tmp/good-key");
	CHECK_EQ(c1.via_wisp_baby, 0);
	CHECK(ps1.calls >= 2, "expected multiple probes");

	const char *keys2[] = {"/tmp/wisp-key"};
	struct probe_state ps2 = {0, 1};
	hw_backup_conn_opts o2;
	memset(&o2, 0, sizeof(o2));
	o2.candidate_keys = keys2;
	o2.candidate_key_count = 1;
	o2.probe_fn = fake_probe;
	o2.probe_ud = &ps2;
	hw_backup_conn c2;
	CHECK_EQ(hw_backup_resolve_connection(&o2, &c2, err, sizeof(err)), 0);
	CHECK_STR(c2.host, HW_BACKUP_DEFAULT_WISP_JUMP_HOST);
	CHECK_STR(c2.identity_file, "/tmp/wisp-key");
	CHECK_EQ(c2.via_wisp_baby, 1);
}

static char *dup_s(const char *s) {
	size_t n = strlen(s);
	char *p = malloc(n + 1);
	if (p) memcpy(p, s, n + 1);
	return p;
}

static int mock_status(void *ud, char **out_json, char *err, size_t err_cap) {
	(void)ud;
	(void)err;
	(void)err_cap;
	*out_json = dup_s("{\"status\":\"ok\",\"snapshotCount\":4}");
	return 0;
}

static int mock_snaps(void *ud, int force, char **out_json, char *err, size_t err_cap) {
	(void)ud;
	(void)force;
	(void)err;
	(void)err_cap;
	*out_json = dup_s("[{\"id\":\"655c072a1234\",\"shortId\":\"655c072a\"}]");
	return 0;
}

static int mock_ls(void *ud, const char *snap, const char *path, int force, char **out_json, char *err,
                   size_t err_cap) {
	(void)ud;
	(void)snap;
	(void)path;
	(void)force;
	(void)err;
	(void)err_cap;
	*out_json = dup_s("{\"entries\":[{\"name\":\"hosts\",\"path\":\"/etc/hosts\",\"type\":\"file\"}]}");
	return 0;
}

static int mock_find(void *ud, const char *snap, const char *q, char **out_json, char *err, size_t err_cap) {
	(void)ud;
	(void)snap;
	(void)q;
	(void)err;
	(void)err_cap;
	*out_json = dup_s("{\"matches\":[{\"path\":\"/etc/hosts\",\"type\":\"file\",\"size\":12}]}");
	return 0;
}

static int mock_preview(void *ud, const char *snap, const char *path, size_t max_bytes, char **out_json, char *err,
                        size_t err_cap) {
	(void)ud;
	(void)snap;
	(void)path;
	(void)max_bytes;
	(void)err;
	(void)err_cap;
	*out_json = dup_s("{\"isBinary\":false,\"text\":\"127.0.0.1 hi\"}");
	return 0;
}

static int mock_stream(void *ud, const char *snap, const char *path, int out_fd, char *err, size_t err_cap) {
	(void)ud;
	(void)snap;
	(void)path;
	(void)err;
	(void)err_cap;
	const char *body = "127.0.0.1 hi";
	ssize_t w = write(out_fd, body, strlen(body));
	return w > 0 ? 0 : -1;
}

static int mock_check(void *ud, const char *subset, char **out_json, char *err, size_t err_cap) {
	(void)ud;
	(void)subset;
	(void)err;
	(void)err_cap;
	*out_json = dup_s("{\"ok\":true,\"output\":\"no errors were found\"}");
	return 0;
}

struct srv_thread_ctx {
	hw_backup_server *srv;
	int requests;
};

static void *srv_thread(void *arg) {
	struct srv_thread_ctx *ctx = (struct srv_thread_ctx *)arg;
	for (int i = 0; i < ctx->requests; i++) {
		hw_backup_server_handle_once(ctx->srv, 5000);
	}
	return NULL;
}

static void http_req(int port, const char *req, char *resp, size_t cap) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "socket failed");
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons((uint16_t)port);
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK_EQ(connect(fd, (struct sockaddr *)&sin, sizeof(sin)), 0);
	ssize_t w = write(fd, req, strlen(req));
	CHECK(w == (ssize_t)strlen(req), "short write");
	size_t total = 0;
	while (total + 1 < cap) {
		ssize_t r = read(fd, resp + total, cap - 1 - total);
		if (r <= 0) break;
		total += (size_t)r;
	}
	resp[total] = '\0';
	close(fd);
}

static void test_explorer_http_server(void) {
	hw_backup_backend be;
	memset(&be, 0, sizeof(be));
	be.get_status_json = mock_status;
	be.list_snapshots_json = mock_snaps;
	be.list_dir_json = mock_ls;
	be.find_files_json = mock_find;
	be.preview_file_json = mock_preview;
	be.stream_file = mock_stream;
	be.check_repo_json = mock_check;

	hw_backup_server *srv = NULL;
	int port = 0;
	char err[256] = {0};
	CHECK_EQ(hw_backup_server_start("127.0.0.1", 0, &be, &srv, &port, err, sizeof(err)), 0);
	CHECK(port > 0, "expected ephemeral port");

	struct srv_thread_ctx ctx = {srv, 9};
	pthread_t th;
	CHECK_EQ(pthread_create(&th, NULL, srv_thread, &ctx), 0);

	char resp[16384];
	http_req(port, "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", resp, sizeof(resp));
	CHECK(strstr(resp, "200 OK") != NULL && strstr(resp, "holyWisp Backup Explorer") != NULL, "bad html");

	http_req(port, "GET /api/status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", resp, sizeof(resp));
	CHECK(strstr(resp, "200 OK") != NULL && strstr(resp, "\"status\":\"ok\"") != NULL, "bad status");

	http_req(port, "GET /api/snapshots HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", resp, sizeof(resp));
	CHECK(strstr(resp, "655c072a") != NULL, "bad snapshots");

	http_req(port, "GET /api/ls?snapshot=latest&path=/etc HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", resp, sizeof(resp));
	CHECK(strstr(resp, "\"hosts\"") != NULL, "bad ls");

	http_req(port, "GET /api/find?snapshot=latest&q=hosts HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", resp, sizeof(resp));
	CHECK(strstr(resp, "/etc/hosts") != NULL, "bad find");

	http_req(port, "GET /api/preview?snapshot=latest&path=/etc/hosts HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", resp,
	         sizeof(resp));
	CHECK(strstr(resp, "127.0.0.1 hi") != NULL, "bad preview");

	http_req(port, "GET /api/download?snapshot=latest&path=/etc/hosts HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", resp,
	         sizeof(resp));
	CHECK(strstr(resp, "filename=\"hosts\"") != NULL && strstr(resp, "127.0.0.1 hi") != NULL, "bad download");

	http_req(port, "POST /api/check HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", resp, sizeof(resp));
	CHECK(strstr(resp, "\"ok\":true") != NULL, "bad check");

	http_req(port, "GET /api/ls?snapshot=bad;id&path=/etc HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", resp, sizeof(resp));
	CHECK(strstr(resp, "400 Bad Request") != NULL, "expected 400 on bad snapshot");

	pthread_join(th, NULL);
	hw_backup_server_stop(srv);
}

int main(void) {
	RUN(test_validate_snapshot_id);
	RUN(test_normalize_path);
	RUN(test_shell_quote_and_patterns);
	RUN(test_parse_ls_and_find_and_format);
	RUN(test_render_text);
	RUN(test_resolve_connection);
	RUN(test_explorer_http_server);
	return 0;
}
