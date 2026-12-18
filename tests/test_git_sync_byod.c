/*
 * tests/test_git_sync_byod.c - unit tests for zero-rate-limit Git repo sync & webhook HMAC
 * verification (`git_sync.h`), native C11 BYOD domain router (`linkroute:v1`) against a mock
 * in-process TCP Redis server, and Workbox-inspired Service Worker generator (`byod_router.h`).
 */
#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include "server/asset_cache.h"
#include "server/bake.h"
#include "server/byod_router.h"
#include "server/git_sync.h"
#include "server/nginx_conf.h"
#include "server/redis_cert.h"
#include "test.h"

#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>

// ---- Helpers ---------------------------------------------------------------------------------

static char *exec_arg(const char *s) {
	union {
		const char *c;
		char *m;
	} u = {.c = s};
	return u.m;
}

static void run_git_checked(char *const argv[]) {
	pid_t pid = fork();
	CHECK(pid >= 0, "fork failed");
	if (pid == 0) {
		setenv("GIT_TERMINAL_PROMPT", "0", 1);
		execvp("git", argv);
		_exit(127);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) break;
	}
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "git %s failed (status=%d)", argv[1] ? argv[1] : "",
	      WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

static void rm_rf(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return;
	if (!S_ISDIR(st.st_mode)) {
		unlink(path);
		return;
	}
	DIR *d = opendir(path);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
		char child[1024];
		int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
		if (n > 0 && (size_t)n < sizeof(child)) rm_rf(child);
	}
	closedir(d);
	rmdir(path);
}

static void write_text_file(const char *path, const char *text) {
	FILE *fp = fopen(path, "wb");
	CHECK(fp != NULL, "fopen(%s) failed", path);
	size_t n = strlen(text);
	CHECK_EQ(fwrite(text, 1, n, fp), n);
	fclose(fp);
}

static void read_text_file(const char *path, char *out, size_t cap) {
	if (!out || cap == 0) return;
	FILE *fp = fopen(path, "rb");
	CHECK(fp != NULL, "fopen(%s) failed", path);
	size_t n = fread(out, 1, cap - 1, fp);
	if (n >= cap) n = cap - 1;
	// n is bounded to < cap above; clang-analyzer treats fread() return as tainted.
	out[n] = '\0'; // NOLINT(clang-analyzer-security.ArrayBound)
	fclose(fp);
}

static void compute_github_sig(const char *secret, const char *body, char out[72]) {
	uint8_t mac[HW_SHA256_LEN];
	hw_hmac_sha256((const uint8_t *)secret, strlen(secret), body, strlen(body), mac);
	memcpy(out, "sha256=", 7);
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		out[7 + i * 2] = hex[(mac[i] >> 4) & 0xf];
		out[7 + i * 2 + 1] = hex[mac[i] & 0xf];
	}
	out[71] = '\0';
}

// ---- Test 1: GitHub webhook HMAC-SHA256 verification -----------------------------------------

static void test_webhook_hmac(void) {
	const char *secret = "whsec_holywisp_test_key";
	const char *body = "{\"ref\":\"refs/heads/main\",\"after\":\"0123456789abcdef\"}";
	char sig[72];
	compute_github_sig(secret, body, sig);

	CHECK_EQ(hw_git_verify_webhook(secret, body, strlen(body), sig), 1);

	// Uppercase hex is also accepted.
	char upper_sig[72];
	memcpy(upper_sig, sig, sizeof(upper_sig));
	for (size_t i = 7; i < 71; i++) {
		if (upper_sig[i] >= 'a' && upper_sig[i] <= 'f') upper_sig[i] = (char)(upper_sig[i] - 'a' + 'A');
	}
	CHECK_EQ(hw_git_verify_webhook(secret, body, strlen(body), upper_sig), 1);

	// Wrong secret.
	CHECK_EQ(hw_git_verify_webhook("wrong_secret", body, strlen(body), sig), 0);

	// Tampered body.
	const char *tampered = "{\"ref\":\"refs/heads/main\",\"after\":\"0123456789abcdee\"}";
	CHECK_EQ(hw_git_verify_webhook(secret, tampered, strlen(tampered), sig), 0);

	// Malformed headers.
	CHECK_EQ(hw_git_verify_webhook(secret, body, strlen(body), NULL), 0);
	CHECK_EQ(hw_git_verify_webhook(secret, body, strlen(body), ""), 0);
	CHECK_EQ(hw_git_verify_webhook(secret, body, strlen(body), sig + 7), 0); // missing sha256=
	char bad_hex[72];
	memcpy(bad_hex, sig, sizeof(bad_hex));
	bad_hex[20] = 'z';
	CHECK_EQ(hw_git_verify_webhook(secret, body, strlen(body), bad_hex), 0);
	char short_sig[72];
	memcpy(short_sig, sig, sizeof(short_sig));
	short_sig[70] = '\0';
	CHECK_EQ(hw_git_verify_webhook(secret, body, strlen(body), short_sig), 0);
	CHECK_EQ(hw_git_verify_webhook("", body, strlen(body), sig), 0);
	CHECK_EQ(hw_git_verify_webhook(NULL, body, strlen(body), sig), 0);
}

// ---- Test 2: Option-injection and input validation -------------------------------------------

static void test_git_validation(void) {
	CHECK_EQ(hw_git_validate_url("https://github.com/example/repo.git"), 1);
	CHECK_EQ(hw_git_validate_url("file:///tmp/repo.git"), 1);
	CHECK_EQ(hw_git_validate_url("ssh://git@github.com/example/repo.git"), 1);
	CHECK_EQ(hw_git_validate_url("ssh://github.com/example/repo.git"), 1);
	CHECK_EQ(hw_git_validate_url("ssh://-oProxyCommand=id/repo"), 0);
	CHECK_EQ(hw_git_validate_url("ssh://user@-oProxyCommand=id/repo"), 0);
	CHECK_EQ(hw_git_validate_url("ssh://-user@github.com/example/repo.git"), 0);
	CHECK_EQ(hw_git_validate_url("ssh://user@/repo"), 0);
	CHECK_EQ(hw_git_validate_url("--upload-pack=sh -c id"), 0);
	CHECK_EQ(hw_git_validate_url("-u"), 0);
	CHECK_EQ(hw_git_validate_url("https://example.com/repo with space"), 0);
	CHECK_EQ(hw_git_validate_url("https://example.com/repo\n"), 0);
	CHECK_EQ(hw_git_validate_url(""), 0);
	CHECK_EQ(hw_git_validate_url(NULL), 0);

	CHECK_EQ(hw_git_validate_branch("main"), 1);
	CHECK_EQ(hw_git_validate_branch("release/v1.2"), 1);
	CHECK_EQ(hw_git_validate_branch("--option"), 0);
	CHECK_EQ(hw_git_validate_branch("a..b"), 0);
	CHECK_EQ(hw_git_validate_branch("main.lock"), 0);
	CHECK_EQ(hw_git_validate_branch("bad branch"), 0);
	CHECK_EQ(hw_git_validate_branch("bad\tbranch"), 0);
	CHECK_EQ(hw_git_validate_branch(""), 0);

	// Verify hw_git_sync_new and hw_git_ls_remote reject option injection.
	hw_git_repo_config bad_cfg;
	hw_git_repo_config_defaults(&bad_cfg);
	snprintf(bad_cfg.url, sizeof(bad_cfg.url), "%s", "--upload-pack=/bin/true");
	snprintf(bad_cfg.local_dir, sizeof(bad_cfg.local_dir), "%s", "/tmp/should-not-create");
	CHECK(hw_git_sync_new(&bad_cfg) == NULL, "option-injection URL must be rejected");

	char sha[HW_GIT_SHA_LEN + 1];
	char err[256] = {0};
	CHECK_EQ(hw_git_ls_remote("--upload-pack=/bin/true", "main", 5, sha, err, sizeof(err)), -1);
}

// ---- Test 3: Real local bare git repo clone, skip unchanged, update on new commit ------------

static void test_git_sync_local_repo(void) {
	char tmp_dir[256];
	hw_test_tmp(tmp_dir, sizeof(tmp_dir), "hw-gitsync");
	CHECK(mkdtemp(tmp_dir) != NULL, "mkdtemp failed");

	char bare_dir[320];
	char work_dir[320];
	char deploy_dir[320];
	char repo_url[384];
	char work_file[384];
	char deploy_file[384];

	snprintf(bare_dir, sizeof(bare_dir), "%s/bare.git", tmp_dir);
	snprintf(work_dir, sizeof(work_dir), "%s/work", tmp_dir);
	snprintf(deploy_dir, sizeof(deploy_dir), "%s/deploy", tmp_dir);
	snprintf(repo_url, sizeof(repo_url), "file://%s", bare_dir);
	snprintf(work_file, sizeof(work_file), "%s/hello.txt", work_dir);
	snprintf(deploy_file, sizeof(deploy_file), "%s/hello.txt", deploy_dir);

	// Initialize bare remote + working tree with initial commit on branch "main".
	char *init_bare[] = {exec_arg("git"), exec_arg("init"), exec_arg("--bare"), bare_dir, NULL};
	run_git_checked(init_bare);

	char *init_work[] = {exec_arg("git"), exec_arg("init"), work_dir, NULL};
	run_git_checked(init_work);

	char *cfg_email[] = {exec_arg("git"),
	                     exec_arg("-C"),
	                     work_dir,
	                     exec_arg("config"),
	                     exec_arg("user.email"),
	                     exec_arg("test@holywisp.local"),
	                     NULL};
	run_git_checked(cfg_email);

	char *cfg_name[] = {exec_arg("git"),
	                    exec_arg("-C"),
	                    work_dir,
	                    exec_arg("config"),
	                    exec_arg("user.name"),
	                    exec_arg("holyWisp Test"),
	                    NULL};
	run_git_checked(cfg_name);

	write_text_file(work_file, "release-v1\n");

	char *add1[] = {exec_arg("git"), exec_arg("-C"), work_dir, exec_arg("add"), exec_arg("hello.txt"), NULL};
	run_git_checked(add1);

	char *commit1[] = {exec_arg("git"), exec_arg("-C"), work_dir, exec_arg("commit"),
	                   exec_arg("-m"),  exec_arg("v1"), NULL};
	run_git_checked(commit1);

	char *branch_main[] = {exec_arg("git"), exec_arg("-C"),   work_dir, exec_arg("branch"),
	                       exec_arg("-M"),  exec_arg("main"), NULL};
	run_git_checked(branch_main);

	char *remote_add[] = {exec_arg("git"), exec_arg("-C"),     work_dir, exec_arg("remote"),
	                      exec_arg("add"), exec_arg("origin"), repo_url, NULL};
	run_git_checked(remote_add);

	char *push1[] = {exec_arg("git"),    exec_arg("-C"),   work_dir, exec_arg("push"),
	                 exec_arg("origin"), exec_arg("main"), NULL};
	run_git_checked(push1);

	// Configure hw_git_sync.
	hw_git_repo_config cfg;
	hw_git_repo_config_defaults(&cfg);
	snprintf(cfg.url, sizeof(cfg.url), "%s", repo_url);
	snprintf(cfg.branch, sizeof(cfg.branch), "%s", "main");
	snprintf(cfg.local_dir, sizeof(cfg.local_dir), "%s", deploy_dir);
	snprintf(cfg.webhook_secret, sizeof(cfg.webhook_secret), "%s", "sync-secret-123");

	hw_git_sync *sync = hw_git_sync_new(&cfg);
	CHECK(sync != NULL, "hw_git_sync_new failed");

	// 1. Initial clone.
	char err[256] = {0};
	int rc = hw_git_sync_check(sync, 0, err, sizeof(err));
	CHECK(rc == HW_GIT_SYNC_UPDATED, "initial clone failed: rc=%d err=%s", rc, err);

	char sha1[HW_GIT_SHA_LEN + 1];
	hw_git_sync_last_sha(sync, sha1);
	CHECK_EQ(strlen(sha1), HW_GIT_SHA_LEN);

	char content[64];
	read_text_file(deploy_file, content, sizeof(content));
	CHECK_STR(content, "release-v1\n");

	// 2. Unchanged SHA skip.
	rc = hw_git_sync_check(sync, 0, err, sizeof(err));
	CHECK_EQ(rc, HW_GIT_SYNC_UNCHANGED);

	// 3. Push a new commit and verify update via webhook (invalid sig rejected, valid sig updates).
	write_text_file(work_file, "release-v2\n");
	char *add2[] = {exec_arg("git"), exec_arg("-C"), work_dir, exec_arg("add"), exec_arg("hello.txt"), NULL};
	run_git_checked(add2);
	char *commit2[] = {exec_arg("git"), exec_arg("-C"), work_dir, exec_arg("commit"),
	                   exec_arg("-m"),  exec_arg("v2"), NULL};
	run_git_checked(commit2);
	char *push2[] = {exec_arg("git"),    exec_arg("-C"),   work_dir, exec_arg("push"),
	                 exec_arg("origin"), exec_arg("main"), NULL};
	run_git_checked(push2);

	const char *hook_body = "{\"ref\":\"refs/heads/main\"}";
	rc = hw_git_sync_webhook(sync, hook_body, strlen(hook_body), "sha256=deadbeef", err, sizeof(err));
	CHECK_EQ(rc, HW_GIT_SYNC_ERR);

	char valid_sig[72];
	compute_github_sig(cfg.webhook_secret, hook_body, valid_sig);
	rc = hw_git_sync_webhook(sync, hook_body, strlen(hook_body), valid_sig, err, sizeof(err));
	CHECK(rc == HW_GIT_SYNC_UPDATED, "webhook update failed: rc=%d err=%s", rc, err);

	char sha2[HW_GIT_SHA_LEN + 1];
	hw_git_sync_last_sha(sync, sha2);
	CHECK_EQ(strlen(sha2), HW_GIT_SHA_LEN);
	CHECK(strcmp(sha1, sha2) != 0, "SHA must change after new commit");

	read_text_file(deploy_file, content, sizeof(content));
	CHECK_STR(content, "release-v2\n");

	// 4. Subsequent check skips unchanged v2 SHA.
	rc = hw_git_sync_check(sync, 0, err, sizeof(err));
	CHECK_EQ(rc, HW_GIT_SYNC_UNCHANGED);

	hw_git_sync_free(sync);
	rm_rf(tmp_dir);
}

// ---- Mock in-process TCP Redis server implementing HMGET linkroute:v1 ------------------------

#define MOCK_MAX_FIELDS  32
#define MOCK_MAX_CLIENTS 8

typedef struct mock_field {
	char field[256];
	char val[128];
	int present;
} mock_field;

typedef struct mock_redis_hmget {
	int listen_fd;
	uint16_t port;
	int wake_fds[2];
	_Atomic int stop;
	pthread_t thread;
	pthread_mutex_t mu;
	mock_field fields[MOCK_MAX_FIELDS];
	int clients[MOCK_MAX_CLIENTS];
	hw_buf rx[MOCK_MAX_CLIENTS];
} mock_redis_hmget;

static void mock_hset(mock_redis_hmget *m, const char *field, const char *val) {
	pthread_mutex_lock(&m->mu);
	int free_idx = -1;
	for (int i = 0; i < MOCK_MAX_FIELDS; i++) {
		if (m->fields[i].present && strcmp(m->fields[i].field, field) == 0) {
			snprintf(m->fields[i].val, sizeof(m->fields[i].val), "%s", val);
			pthread_mutex_unlock(&m->mu);
			return;
		}
		if (!m->fields[i].present && free_idx < 0) free_idx = i;
	}
	if (free_idx >= 0) {
		m->fields[free_idx].present = 1;
		snprintf(m->fields[free_idx].field, sizeof(m->fields[free_idx].field), "%s", field);
		snprintf(m->fields[free_idx].val, sizeof(m->fields[free_idx].val), "%s", val);
	}
	pthread_mutex_unlock(&m->mu);
}

static void mock_hdel(mock_redis_hmget *m, const char *field) {
	pthread_mutex_lock(&m->mu);
	for (int i = 0; i < MOCK_MAX_FIELDS; i++) {
		if (m->fields[i].present && strcmp(m->fields[i].field, field) == 0) {
			m->fields[i].present = 0;
			break;
		}
	}
	pthread_mutex_unlock(&m->mu);
}

static void mock_send_all(int fd, const void *buf, size_t len) {
	const uint8_t *p = buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = send(fd, p + off, len - off, HW_MSG_NOSIGNAL);
		if (n <= 0) {
			if (n < 0 && errno == EINTR) continue;
			return;
		}
		off += (size_t)n;
	}
}

static void mock_handle_cmd(mock_redis_hmget *m, int fd, const hw_resp_value *cmd) {
	if (cmd->type != HW_RESP_ARRAY || cmd->count < 1 || cmd->elems[0].type != HW_RESP_BULK_STRING) {
		const char *err = "-ERR bad request\r\n";
		mock_send_all(fd, err, strlen(err));
		return;
	}

	const char *op = cmd->elems[0].str;
	if (strcasecmp(op, "PING") == 0) {
		const char *pong = "+PONG\r\n";
		mock_send_all(fd, pong, strlen(pong));
		return;
	}

	if (strcasecmp(op, "HMGET") == 0 && cmd->count >= 3) {
		size_t nfields = cmd->count - 2;
		hw_buf out;
		hw_buf_init(&out);
		char hdr[64];
		int hn = snprintf(hdr, sizeof(hdr), "*%zu\r\n", nfields);
		hw_buf_append(&out, hdr, (size_t)hn);

		pthread_mutex_lock(&m->mu);
		for (size_t i = 0; i < nfields; i++) {
			const char *f = cmd->elems[2 + i].str ? cmd->elems[2 + i].str : "";
			const char *found = NULL;
			if (cmd->elems[1].str && strcmp(cmd->elems[1].str, "linkroute:v1") == 0) {
				for (int j = 0; j < MOCK_MAX_FIELDS; j++) {
					if (m->fields[j].present && strcmp(m->fields[j].field, f) == 0) {
						found = m->fields[j].val;
						break;
					}
				}
			}
			if (found) {
				size_t vlen = strlen(found);
				int bn = snprintf(hdr, sizeof(hdr), "$%zu\r\n", vlen);
				hw_buf_append(&out, hdr, (size_t)bn);
				hw_buf_append(&out, found, vlen);
				hw_buf_append(&out, "\r\n", 2);
			} else {
				hw_buf_append(&out, "$-1\r\n", 5);
			}
		}
		pthread_mutex_unlock(&m->mu);

		mock_send_all(fd, out.data, out.len);
		hw_buf_free(&out);
		return;
	}

	const char *err = "-ERR unsupported command\r\n";
	mock_send_all(fd, err, strlen(err));
}

static void *mock_redis_thread(void *arg) {
	mock_redis_hmget *m = arg;
	while (!atomic_load_explicit(&m->stop, memory_order_acquire)) {
		struct pollfd pfds[2 + MOCK_MAX_CLIENTS];
		int map[MOCK_MAX_CLIENTS];
		nfds_t nfds = 0;

		pfds[nfds].fd = m->wake_fds[0];
		pfds[nfds].events = POLLIN;
		pfds[nfds].revents = 0;
		nfds++;

		pfds[nfds].fd = m->listen_fd;
		pfds[nfds].events = POLLIN;
		pfds[nfds].revents = 0;
		nfds++;

		for (int i = 0; i < MOCK_MAX_CLIENTS; i++) {
			if (m->clients[i] >= 0) {
				map[nfds - 2] = i;
				pfds[nfds].fd = m->clients[i];
				pfds[nfds].events = POLLIN;
				pfds[nfds].revents = 0;
				nfds++;
			}
		}

		int pr = poll(pfds, nfds, 100);
		if (pr <= 0) continue;

		if (pfds[1].revents & POLLIN) {
			int cfd = accept(m->listen_fd, NULL, NULL);
			if (cfd >= 0) {
				hw_set_nonblock(cfd);
				int placed = 0;
				for (int i = 0; i < MOCK_MAX_CLIENTS; i++) {
					if (m->clients[i] < 0) {
						m->clients[i] = cfd;
						hw_buf_clear(&m->rx[i]);
						placed = 1;
						break;
					}
				}
				if (!placed) close(cfd);
			}
		}

		for (nfds_t k = 2; k < nfds; k++) {
			if (!(pfds[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
			int idx = map[k - 2];
			int cfd = m->clients[idx];
			char tmp[4096];
			ssize_t n = recv(cfd, tmp, sizeof(tmp), 0);
			if (n <= 0) {
				close(cfd);
				m->clients[idx] = -1;
				hw_buf_clear(&m->rx[idx]);
				continue;
			}
			hw_buf_append(&m->rx[idx], tmp, (size_t)n);
			for (;;) {
				hw_resp_value val;
				memset(&val, 0, sizeof(val));
				size_t consumed = 0;
				int rc = hw_resp_parse(hw_buf_head(&m->rx[idx]), hw_buf_avail(&m->rx[idx]), &val, &consumed);
				if (rc == 1) {
					hw_buf_consume(&m->rx[idx], consumed);
					mock_handle_cmd(m, cfd, &val);
					hw_resp_value_free(&val);
				} else {
					break;
				}
			}
		}
	}

	for (int i = 0; i < MOCK_MAX_CLIENTS; i++) {
		if (m->clients[i] >= 0) {
			close(m->clients[i]);
			m->clients[i] = -1;
		}
		hw_buf_free(&m->rx[i]);
	}
	return NULL;
}

static void mock_redis_start(mock_redis_hmget *m) {
	memset(m, 0, sizeof(*m));
	pthread_mutex_init(&m->mu, NULL);
	for (int i = 0; i < MOCK_MAX_CLIENTS; i++) {
		m->clients[i] = -1;
		hw_buf_init(&m->rx[i]);
	}
	CHECK_EQ(pipe(m->wake_fds), 0);
	hw_set_nonblock(m->wake_fds[0]);
	hw_set_nonblock(m->wake_fds[1]);

	m->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(m->listen_fd >= 0, "socket failed");
	int one = 1;
	setsockopt(m->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	CHECK_EQ(bind(m->listen_fd, (struct sockaddr *)&addr, sizeof(addr)), 0);
	CHECK_EQ(listen(m->listen_fd, 8), 0);

	socklen_t alen = sizeof(addr);
	CHECK_EQ(getsockname(m->listen_fd, (struct sockaddr *)&addr, &alen), 0);
	m->port = ntohs(addr.sin_port);
	hw_set_nonblock(m->listen_fd);

	atomic_store(&m->stop, 0);
	CHECK_EQ(pthread_create(&m->thread, NULL, mock_redis_thread, m), 0);
}

static void mock_redis_stop(mock_redis_hmget *m) {
	atomic_store(&m->stop, 1);
	char b = 1;
	ssize_t ignored = write(m->wake_fds[1], &b, 1);
	(void)ignored;
	pthread_join(m->thread, NULL);
	close(m->listen_fd);
	close(m->wake_fds[0]);
	close(m->wake_fds[1]);
	pthread_mutex_destroy(&m->mu);
}

// ---- Test 4: BYOD Domain Router (`linkroute:v1`) ---------------------------------------------

static void test_byod_router(void) {
	mock_redis_hmget mock;
	mock_redis_start(&mock);

	mock_hset(&mock, "__ready", "1");
	mock_hset(&mock, "app.example.com", "site-alpha");
	mock_hset(&mock, "example.com", "site-beta");
	mock_hset(&mock, "sub.domain.org", "site-gamma");

	hw_redis_config rcfg;
	hw_redis_config_defaults(&rcfg);
	snprintf(rcfg.host, sizeof(rcfg.host), "%s", "127.0.0.1");
	rcfg.port = mock.port;
	rcfg.connect_timeout_ms = 500;
	rcfg.io_timeout_ms = 500;
	hw_redis *redis = hw_redis_new(&rcfg);
	CHECK(redis != NULL, "hw_redis_new failed");

	hw_byod_config bcfg;
	hw_byod_config_defaults(&bcfg);
	bcfg.fresh_ttl_ms = 60; // short fresh TTL so we can test stale fallback quickly
	bcfg.stale_ttl_ms = 60000;
	bcfg.outage_backoff_ms = 2000;

	hw_byod_router *router = hw_byod_router_new(redis, &bcfg);
	CHECK(router != NULL, "hw_byod_router_new failed");

	char site[HW_BYOD_SITE_MAX];

	// 1. Exact host match.
	CHECK_EQ(hw_byod_resolve(router, "app.example.com", site, sizeof(site)), 0);
	CHECK_STR(site, "site-alpha");

	// 2. Subdomain suffix fallback (deep.sub.example.com -> example.com).
	CHECK_EQ(hw_byod_resolve(router, "deep.sub.example.com", site, sizeof(site)), 0);
	CHECK_STR(site, "site-beta");

	// 3. www. stripping, case normalization, :port and trailing dot removal.
	CHECK_EQ(hw_byod_resolve(router, "WWW.Example.COM:443.", site, sizeof(site)), 0);
	CHECK_STR(site, "site-beta");

	// 4. Unregistered domain -> default_site ("fracital").
	CHECK_EQ(hw_byod_resolve(router, "unregistered.nowhere.net", site, sizeof(site)), 0);
	CHECK_STR(site, "fracital");

	// 5. Bare TLD / localhost / IP / empty -> default_site.
	CHECK_EQ(hw_byod_resolve(router, "com", site, sizeof(site)), 0);
	CHECK_STR(site, "fracital");
	CHECK_EQ(hw_byod_resolve(router, "127.0.0.1:8080", site, sizeof(site)), 0);
	CHECK_STR(site, "fracital");
	CHECK_EQ(hw_byod_resolve(router, "", site, sizeof(site)), 0);
	CHECK_STR(site, "fracital");

	// 6. Missing __ready -> unavailable_site ("abstract") for uncached host.
	mock_hdel(&mock, "__ready");
	CHECK_EQ(hw_byod_resolve(router, "fresh-check.example.com", site, sizeof(site)), 0);
	CHECK_STR(site, "abstract");

	// Restore __ready and populate cache for app.example.com.
	mock_hset(&mock, "__ready", "1");
	hw_byod_router_invalidate(router, "*");
	CHECK_EQ(hw_byod_resolve(router, "app.example.com", site, sizeof(site)), 0);
	CHECK_STR(site, "site-alpha");

	// 7. Let fresh TTL expire (60ms), then shut down Redis to verify stale cache fallback & circuit breaker.
	usleep(100 * 1000);
	mock_redis_stop(&mock);

	// Stale cache hit must still return "site-alpha" even though Redis is down!
	CHECK_EQ(hw_byod_resolve(router, "app.example.com", site, sizeof(site)), 0);
	CHECK_STR(site, "site-alpha");

	// Uncached host during Redis outage must return unavailable_site ("abstract").
	CHECK_EQ(hw_byod_resolve(router, "uncached.example.com", site, sizeof(site)), 0);
	CHECK_STR(site, "abstract");

	hw_byod_router_free(router);
	hw_redis_free(redis);
}

// ---- Test 5: Workbox-inspired Service Worker Generator ---------------------------------------

static void test_sw_generate(void) {
	static const char *const assets[] = {
	    "/",
	    "/_astro/index.9f8e7d6c.js",
	    "/assets/theme.css",
	    "/vendor/epoxy.wasm",
	};

	hw_sw_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.build_id = "20261214-deadbeef";
	cfg.precache = assets;
	cfg.precache_count = HW_ARRAY_LEN(assets);
	cfg.offline_fallback = "/offline.html";

	hw_buf out;
	hw_buf_init(&out);
	CHECK_EQ(hw_sw_generate(&cfg, &out), 0);
	CHECK_EQ(hw_buf_append_u8(&out, '\0'), 0);

	const char *sw = (const char *)out.data;
	CHECK(strstr(sw, "app-precache-20261214-deadbeef") != NULL, "missing versioned cache name");
	CHECK(strstr(sw, "holyWisp") == NULL, "must not disclose server software name in sw.js");
	CHECK(strstr(sw, "skipWaiting") != NULL, "missing skipWaiting");
	CHECK(strstr(sw, "clients.claim") != NULL, "missing clients.claim");
	CHECK(strstr(sw, "/_astro/") != NULL, "missing /_astro/ immutable prefix");
	CHECK(strstr(sw, "/assets/") != NULL, "missing /assets/ immutable prefix");
	CHECK(strstr(sw, "/vendor/") != NULL, "missing /vendor/ immutable prefix");
	CHECK(strstr(sw, "/_astro/index.9f8e7d6c.js") != NULL, "missing precache JS asset");
	CHECK(strstr(sw, "/assets/theme.css") != NULL, "missing precache CSS asset");
	CHECK(strstr(sw, "/vendor/epoxy.wasm") != NULL, "missing precache WASM asset");
	CHECK(strstr(sw, "/offline.html") != NULL, "missing offline fallback URL");

	// Reject invalid configs.
	hw_buf_clear(&out);
	CHECK_EQ(hw_sw_generate(NULL, &out), -1);
	cfg.build_id = "";
	CHECK_EQ(hw_sw_generate(&cfg, &out), -1);

	hw_buf_free(&out);
}

static void test_byod_cname_auto_resolve(void) {
	char site[HW_BYOD_SITE_MAX];

	CHECK_EQ(hw_byod_match_cname_target("byod.fracit.al.", site, sizeof(site)), 1);
	CHECK_STR(site, "fracital");

	CHECK_EQ(hw_byod_match_cname_target("BYOD.AbstractEducation.Loan", site, sizeof(site)), 1);
	CHECK_STR(site, "abstract");

	CHECK_EQ(hw_byod_match_cname_target("byod.splash.best", site, sizeof(site)), 1);
	CHECK_STR(site, "splash");

	CHECK_EQ(hw_byod_match_cname_target("byod.achromaon.top", site, sizeof(site)), 1);
	CHECK_STR(site, "achroma");

	CHECK_EQ(hw_byod_match_cname_target("achromaon.top", site, sizeof(site)), 1);
	CHECK_STR(site, "achroma");

	CHECK_EQ(hw_byod_match_cname_target("byod.holyunb.locker", site, sizeof(site)), 1);
	CHECK_STR(site, "holy");

	CHECK_EQ(hw_byod_match_cname_target("byod.stomp.fracit.al", site, sizeof(site)), 1);
	CHECK_STR(site, "stomp");

	CHECK_EQ(hw_byod_match_cname_target("example.com", site, sizeof(site)), 0);
	CHECK_EQ(hw_byod_match_cname_target("evil-byod.fracit.al.attacker.com", site, sizeof(site)), 0);
}

static void test_git_sync_autobake_blox_and_env(void) {
	char tmp_dir[256];
	hw_test_tmp(tmp_dir, sizeof(tmp_dir), "hw-autobake");
	CHECK(mkdtemp(tmp_dir) != NULL, "mkdtemp failed");

	char bare_dir[320];
	char work_dir[320];
	char repo_dir[320];
	char bake_dir[320];
	char env_path[320];
	char bad_env_path[320];
	char marker_path[320];
	char repo_url[384];

	snprintf(bare_dir, sizeof(bare_dir), "%s/bare.git", tmp_dir);
	snprintf(work_dir, sizeof(work_dir), "%s/work", tmp_dir);
	snprintf(repo_dir, sizeof(repo_dir), "%s/checkout", tmp_dir);
	snprintf(bake_dir, sizeof(bake_dir), "%s/baked", tmp_dir);
	snprintf(env_path, sizeof(env_path), "%s/abstract.env", tmp_dir);
	snprintf(bad_env_path, sizeof(bad_env_path), "%s/bad.env", tmp_dir);
	snprintf(marker_path, sizeof(marker_path), "%s/injected_marker", tmp_dir);
	snprintf(repo_url, sizeof(repo_url), "file://%s", bare_dir);

	// 1. Validate safe env_file parser rejects LD_PRELOAD and does not expand shell command substitutions.
	char env_err[256] = {0};
	write_text_file(bad_env_path, "LD_PRELOAD=/tmp/evil.so\n");
	CHECK_EQ(hw_bake_parse_env_file(bad_env_path, NULL, NULL, env_err, sizeof(env_err)), -1);

	char env_contents[512];
	snprintf(env_contents, sizeof(env_contents),
	         "# Build variables for Vite\n"
	         "VITE_WISP_KEY=\"wisp_live_key_v1\"\n"
	         "export VITE_WISP_URL=wss://abstracteducation.loan/wisp/\n"
	         "VITE_LITERAL='$(touch %s)'\n",
	         marker_path);
	write_text_file(env_path, env_contents);
	CHECK_EQ(hw_bake_parse_env_file(env_path, NULL, NULL, env_err, sizeof(env_err)), 3);

	// 2. Initialize bare remote + working tree mimicking abstractsvg/abstract (package.json + blox/blox.html).
	char *init_bare[] = {exec_arg("git"), exec_arg("init"), exec_arg("--bare"), bare_dir, NULL};
	run_git_checked(init_bare);

	char *init_work[] = {exec_arg("git"), exec_arg("init"), work_dir, NULL};
	run_git_checked(init_work);

	char *cfg_email[] = {exec_arg("git"),
	                     exec_arg("-C"),
	                     work_dir,
	                     exec_arg("config"),
	                     exec_arg("user.email"),
	                     exec_arg("test@holywisp.local"),
	                     NULL};
	run_git_checked(cfg_email);

	char *cfg_name[] = {exec_arg("git"),
	                    exec_arg("-C"),
	                    work_dir,
	                    exec_arg("config"),
	                    exec_arg("user.name"),
	                    exec_arg("holyWisp Test"),
	                    NULL};
	run_git_checked(cfg_name);

	char pkg_path[384], build_sh[384], blox_dir[384], blox_html[384];
	snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", work_dir);
	snprintf(build_sh, sizeof(build_sh), "%s/build.sh", work_dir);
	snprintf(blox_dir, sizeof(blox_dir), "%s/blox", work_dir);
	snprintf(blox_html, sizeof(blox_html), "%s/blox/blox.html", work_dir);

	CHECK(mkdir(blox_dir, 0755) == 0, "mkdir blox");
	write_text_file(pkg_path,
	                "{\n  \"name\": \"abstract-mock\",\n  \"scripts\": {\n    \"build\": \"sh ./build.sh\"\n  }\n}\n");
	write_text_file(build_sh,
	                "#!/bin/sh\n"
	                "set -eu\n"
	                "mkdir -p dist/api\n"
	                "printf '<html>v1 key=%s url=%s</html>' \"$VITE_WISP_KEY\" \"$VITE_WISP_URL\" > dist/index.html\n"
	                "printf 'self.__SCRAMJET_SW__=1;' > dist/api/worker.js\n");
	write_text_file(blox_html, "<html><body>Refract Blox v1</body></html>");

	char *add1[] = {exec_arg("git"), exec_arg("-C"), work_dir, exec_arg("add"), exec_arg("."), NULL};
	run_git_checked(add1);
	char *commit1[] = {exec_arg("git"), exec_arg("-C"), work_dir, exec_arg("commit"),
	                   exec_arg("-m"),  exec_arg("v1"), NULL};
	run_git_checked(commit1);
	char *branch_main[] = {exec_arg("git"), exec_arg("-C"),   work_dir, exec_arg("branch"),
	                       exec_arg("-M"),  exec_arg("main"), NULL};
	run_git_checked(branch_main);
	char *remote_add[] = {exec_arg("git"), exec_arg("-C"),     work_dir, exec_arg("remote"),
	                      exec_arg("add"), exec_arg("origin"), repo_url, NULL};
	run_git_checked(remote_add);
	char *push1[] = {exec_arg("git"),    exec_arg("-C"),   work_dir, exec_arg("push"),
	                 exec_arg("origin"), exec_arg("main"), NULL};
	run_git_checked(push1);

	// 3. Parse 1-line `site <git-url> branch=main auto_bake=on ...` via nginx_conf.
	char conf[2048];
	snprintf(conf, sizeof(conf),
	         "server {\n"
	         "    listen 80;\n"
	         "    server_name abstract.test;\n"
	         "    site %s branch=main auto_bake=on dir=%s bake_dir=%s build=\"sh ./build.sh\" env_file=%s;\n"
	         "}\n",
	         repo_url, repo_dir, bake_dir, env_path);

	char err[512] = {0};
	hw_nginx_config *ncfg = hw_nginx_config_parse_str(conf, "autobake.conf", NULL, err, sizeof(err));
	CHECK(ncfg != NULL, "nginx_conf parse failed: %s", err);

	const hw_site *site = hw_site_match_host(ncfg->sites, "abstract.test");
	CHECK(site != NULL && site->git_sync != NULL, "abstract.test site + git_sync wired");

	char expected_root[384];
	snprintf(expected_root, sizeof(expected_root), "%s/current", bake_dir);
	CHECK_STR(site->root, expected_root);

	// Bootstrap `<bake_dir>/current` must exist BEFORE initial clone so site init never sees ENOENT.
	struct stat st;
	CHECK(stat(site->root, &st) == 0 && S_ISDIR(st.st_mode), "bootstrap current dir exists before initial sync");

	// Seed an L1 asset cache entry for abstract.test and attach cache to git_sync.
	hw_asset_cache *ac = hw_asset_cache_new(65536, 60000);
	CHECK(ac != NULL, "hw_asset_cache_new");
	CHECK_EQ(hw_asset_cache_put(ac, "abstract.test:/index.html:raw", (const uint8_t *)"stale", 5, "W/\"0\"",
	                            "text/html", "", "no-cache", 1, 1000),
	         0);
	hw_asset_entry *cached_before = hw_asset_cache_get(ac, "abstract.test:/index.html:raw", 1001);
	CHECK(cached_before != NULL, "L1 entry present before sync");
	hw_asset_entry_unref(cached_before);
	hw_git_sync_attach_asset_cache(site->git_sync, ac);

	// 4. Trigger initial clone + auto-bake.
	int rc = hw_git_sync_check(site->git_sync, 0, err, sizeof(err));
	CHECK(rc == HW_GIT_SYNC_UPDATED, "initial auto-bake sync failed: rc=%d err=%s", rc, err);

	// Shell command substitution inside env_file must NOT have executed.
	CHECK(stat(marker_path, &st) != 0, "env_file value was passed without shell injection");

	// L1 asset cache for abstract.test must have been purged automatically on atomic swap.
	CHECK(hw_asset_cache_get(ac, "abstract.test:/index.html:raw", 1002) == NULL,
	      "L1 asset cache purged on atomic swap");

	char cur_target_v1[256] = {0};
	ssize_t rl1 = readlink(site->root, cur_target_v1, sizeof(cur_target_v1) - 1);
	CHECK(rl1 > 0, "current is a symlink after bake v1");
	cur_target_v1[rl1] = '\0';
	CHECK(strncmp(cur_target_v1, ".build-", 7) == 0, "current points to versioned .build-* dir: %s", cur_target_v1);

	char idx_path[600], sw_path[600], staged_blox[600], buf[512];
	snprintf(idx_path, sizeof(idx_path), "%s/index.html", site->root);
	snprintf(sw_path, sizeof(sw_path), "%s/api/worker.js", site->root);
	snprintf(staged_blox, sizeof(staged_blox), "%s/blox/blox.html", site->root);

	read_text_file(idx_path, buf, sizeof(buf));
	CHECK(strstr(buf, "key=wisp_live_key_v1") != NULL, "VITE_WISP_KEY baked into dist/index.html: %s", buf);
	CHECK(strstr(buf, "url=wss://abstracteducation.loan/wisp/") != NULL, "VITE_WISP_URL baked into dist/index.html: %s",
	      buf);

	read_text_file(sw_path, buf, sizeof(buf));
	CHECK(strstr(buf, "__SCRAMJET_SW__") != NULL, "dist/api/worker.js staged: %s", buf);

	read_text_file(staged_blox, buf, sizeof(buf));
	CHECK(strstr(buf, "Refract Blox v1") != NULL, "top-level blox/blox.html staged into current/blox/: %s", buf);

	// 5. Push a second commit (v2) and verify atomic `current` symlink flip to a new versioned directory.
	write_text_file(blox_html, "<html><body>Refract Blox v2</body></html>");
	char *add2[] = {exec_arg("git"), exec_arg("-C"), work_dir, exec_arg("add"), exec_arg("blox/blox.html"), NULL};
	run_git_checked(add2);
	char *commit2[] = {exec_arg("git"), exec_arg("-C"), work_dir, exec_arg("commit"),
	                   exec_arg("-m"),  exec_arg("v2"), NULL};
	run_git_checked(commit2);
	char *push2[] = {exec_arg("git"),    exec_arg("-C"),   work_dir, exec_arg("push"),
	                 exec_arg("origin"), exec_arg("main"), NULL};
	run_git_checked(push2);

	rc = hw_git_sync_check(site->git_sync, 0, err, sizeof(err));
	CHECK(rc == HW_GIT_SYNC_UPDATED, "v2 auto-bake sync failed: rc=%d err=%s", rc, err);

	char cur_target_v2[256] = {0};
	ssize_t rl2 = readlink(site->root, cur_target_v2, sizeof(cur_target_v2) - 1);
	CHECK(rl2 > 0, "current is a symlink after bake v2");
	cur_target_v2[rl2] = '\0';
	CHECK(strcmp(cur_target_v1, cur_target_v2) != 0, "atomic current symlink flipped (%s -> %s)", cur_target_v1,
	      cur_target_v2);

	read_text_file(staged_blox, buf, sizeof(buf));
	CHECK(strstr(buf, "Refract Blox v2") != NULL, "updated blox/blox.html served after atomic flip: %s", buf);

	hw_nginx_config_free(ncfg);
	hw_asset_cache_free(ac);
	rm_rf(tmp_dir);
}

int main(void) {
	RUN(test_webhook_hmac);
	RUN(test_git_validation);
	RUN(test_git_sync_local_repo);
	RUN(test_git_sync_autobake_blox_and_env);
	RUN(test_byod_router);
	RUN(test_byod_cname_auto_resolve);
	RUN(test_sw_generate);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
