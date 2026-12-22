/*
 * tests/test_hw_ops_captcha.c - Unit tests for src/mcp/hw_ops_captcha.c.
 *
 * Spins up an ephemeral loopback HTTP/1.1 mock server implementing the /_captcha/
 * endpoints and tests all 6 captcha_* tools, privacy stripping, validation
 * errors, loopback enforcement, human_review gate, and export rate limiting.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "mcp/hw_ops_captcha.h"
#include "test.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
	int listen_fd;
	int port;
	volatile int stop;
	pthread_t tid;
} mock_server;

static const uint8_t MOCK_PNG[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
    0x89, 0x00, 0x00, 0x00, 0x0a, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x00, 0x01, 0x00, 0x00,
    0x05, 0x00, 0x01, 0x0d, 0x0a, 0x2d, 0xb4, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
    0x42, 0x60, 0x82,
};

static void send_http_json(int fd, int status, const char *body) {
	char hdr[256];
	size_t blen = strlen(body);
	int hlen = snprintf(hdr, sizeof(hdr),
	                    "HTTP/1.1 %d OK\r\nContent-Type: application/json\r\nContent-Length: %zu\r\nConnection: "
	                    "close\r\n\r\n",
	                    status, blen);
	if (hlen > 0) (void)send(fd, hdr, (size_t)hlen, MSG_NOSIGNAL);
	(void)send(fd, body, blen, MSG_NOSIGNAL);
}

static void send_http_png(int fd) {
	char hdr[256];
	int hlen = snprintf(hdr, sizeof(hdr),
	                    "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: %zu\r\nConnection: "
	                    "close\r\n\r\n",
	                    sizeof(MOCK_PNG));
	if (hlen > 0) (void)send(fd, hdr, (size_t)hlen, MSG_NOSIGNAL);
	(void)send(fd, MOCK_PNG, sizeof(MOCK_PNG), MSG_NOSIGNAL);
}

static void *mock_server_thread(void *arg) {
	mock_server *ms = (mock_server *)arg;
	while (!ms->stop) {
		int cfd = accept(ms->listen_fd, NULL, NULL);
		if (cfd < 0) break;
		if (ms->stop) {
			close(cfd);
			break;
		}
		char req[4096];
		ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
		if (n <= 0) {
			close(cfd);
			continue;
		}
		req[n] = '\0';

		if (strncmp(req, "GET /_captcha/status ", 21) == 0) {
			send_http_json(cfd, 200,
			               "{\"poolDepth\":42,\"generatedTotal\":100,\"servedTotal\":55,\"droppedTotal\":3,"
			               "\"rate\":1.5,\"mode\":\"active\",\"watermarks\":{\"low\":16,\"high\":64,\"target\":48},"
			               "\"seed\":\"leak-should-strip\",\"corpusPath\":\"/secret/path\"}");
		} else if (strncmp(req, "POST /_captcha/tiles/generate ", 30) == 0) {
			send_http_json(cfd, 200,
			               "{\"tiles\":[{\"class\":\"circle\",\"difficulty\":5,\"bytes\":1200,"
			               "\"tileSeed\":\"secret-tile-seed\"},{\"class\":\"square\",\"difficulty\":6,"
			               "\"bytes\":1400}]}");
		} else if (strncmp(req, "POST /_captcha/challenge ", 25) == 0) {
			send_http_json(cfd, 200,
			               "{\"challengeId\":\"ch-123\",\"family\":\"grid-select\",\"difficulty\":5,"
			               "\"imageRef\":\"/captcha/image/ch-123?sig=abc\",\"query\":\"Select circles\","
			               "\"expectedCount\":2,\"gridSize\":9,\"expiresAt\":9999999999000,"
			               "\"answerSet\":[1,3],\"tileLabels\":[\"circle\",\"dot\"],\"seed\":\"nope\"}");
		} else if (strncmp(req, "POST /_captcha/verify ", 22) == 0) {
			if (strstr(req, "\"answer\":[1,3]")) {
				send_http_json(cfd, 200, "{\"accepted\":true,\"reasonCode\":\"OK\",\"groundTruth\":[1,3]}");
			} else {
				send_http_json(cfd, 200, "{\"accepted\":false,\"reasonCode\":\"WRONG_ANSWER\"}");
			}
		} else if (strncmp(req, "GET /_captcha/audit ", 20) == 0) {
			send_http_json(cfd, 200,
			               "{\"poolDepth\":8,\"rate\":0,\"mode\":\"idle\","
			               "\"watermarks\":{\"low\":16,\"high\":64,\"target\":48},"
			               "\"anomalies\":[],\"corpusPath\":\"/never\"}");
		} else if (strncmp(req, "POST /_captcha/sheet ", 21) == 0) {
			send_http_png(cfd);
		} else {
			send_http_json(cfd, 404, "{\"error\":\"not found\"}");
		}
		close(cfd);
	}
	return NULL;
}

static int mock_server_start(mock_server *ms) {
	memset(ms, 0, sizeof(*ms));
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	int one = 1;
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return -1;
	}
	socklen_t alen = sizeof(addr);
	if (getsockname(fd, (struct sockaddr *)&addr, &alen) != 0) {
		close(fd);
		return -1;
	}
	if (listen(fd, 8) != 0) {
		close(fd);
		return -1;
	}
	ms->listen_fd = fd;
	ms->port = (int)ntohs(addr.sin_port);
	ms->stop = 0;
	if (pthread_create(&ms->tid, NULL, mock_server_thread, ms) != 0) {
		close(fd);
		return -1;
	}
	return 0;
}

static void mock_server_stop(mock_server *ms) {
	ms->stop = 1;
	(void)shutdown(ms->listen_fd, SHUT_RDWR);
	close(ms->listen_fd);
	(void)pthread_join(ms->tid, NULL);
}

static void set_mock_url(const mock_server *ms) {
	char url[64];
	snprintf(url, sizeof(url), "http://127.0.0.1:%d", ms->port);
	setenv("HW_CAPTCHA_URL", url, 1);
	unsetenv("HW_CAPTCHA_SOCKET");
}

static int count_tool_cb(const char *schema_json, void *ud) {
	int *cnt = (int *)ud;
	if (!schema_json || schema_json[0] != '{') return -1;
	(*cnt)++;
	return 0;
}

static void test_captcha_register_and_schemas(void) {
	size_t n = 0;
	const char *const *schemas = hw_ops_captcha_schemas(&n);
	CHECK_EQ(n, (size_t)6);
	CHECK(schemas != NULL, "schemas non-null");
	int reg_cnt = 0;
	CHECK_EQ(hw_ops_captcha_register(count_tool_cb, &reg_cnt), 0);
	CHECK_EQ(reg_cnt, 6);

	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_captcha_exec("captcha_unknown", "{}", &out, &is_err), -2);
	hw_buf_free(&out);
}

static void test_captcha_status(const mock_server *ms) {
	hw_ops_captcha_reset_state();
	set_mock_url(ms);
	hw_buf out;
	hw_buf_init(&out);
	int is_err = 0;
	CHECK_EQ(hw_ops_captcha_exec("captcha_status", "{}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "status ok");
	CHECK(strstr(r, "\"poolDepth\":42") != NULL, "poolDepth");
	CHECK(strstr(r, "\"generatedTotal\":100") != NULL, "generatedTotal");
	CHECK(strstr(r, "\"servedTotal\":55") != NULL, "servedTotal");
	CHECK(strstr(r, "\"droppedTotal\":3") != NULL, "droppedTotal");
	CHECK(strstr(r, "\"mode\":\"active\"") != NULL, "mode");
	CHECK(strstr(r, "\"watermarks\":{\"low\":16,\"high\":64,\"target\":48}") != NULL, "watermarks");
	CHECK(strstr(r, "leak-should-strip") == NULL, "seed stripped");
	CHECK(strstr(r, "/secret/path") == NULL, "corpusPath stripped");
	hw_buf_free(&out);

	// Non-loopback host must be refused.
	setenv("HW_CAPTCHA_URL", "http://example.com:6080", 1);
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_status("{}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "Refusing non-loopback") != NULL, "non-loopback refused");
	hw_buf_free(&out);

	// Unavailable port returns SERVICE_UNAVAILABLE.
	setenv("HW_CAPTCHA_URL", "http://127.0.0.1:1", 1);
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_status("{}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "SERVICE_UNAVAILABLE") != NULL, "service unavailable");
	hw_buf_free(&out);
}

static void test_captcha_generate_tiles(const mock_server *ms) {
	hw_ops_captcha_reset_state();
	set_mock_url(ms);
	hw_buf out;
	int is_err = 0;

	// Missing seed error.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_generate_tiles", "{\"count\":2}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "seed is required") != NULL, "seed required");
	hw_buf_free(&out);

	// Invalid count error with (got ...) parity.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_generate_tiles", "{\"seed\":\"abc123\",\"count\":1001}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "(got 1001)") != NULL, "count got parity");
	hw_buf_free(&out);

	// Happy path + privacy check.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_generate_tiles", "{\"seed\":\"my-secret-seed\",\"count\":2,\"difficulty\":5}",
	                             &out, &is_err),
	         0);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "gen ok");
	CHECK(strstr(r, "\"count\":2") != NULL, "gen count");
	CHECK(strstr(r, "\"totalBytes\":2600") != NULL, "gen totalBytes");
	CHECK(strstr(r, "\"byClass\"") != NULL, "gen byClass");
	CHECK(strstr(r, "\"avgDifficulty\":5.5") != NULL, "gen avgDifficulty");
	CHECK(strstr(r, "my-secret-seed") == NULL, "gen seed not echoed");
	CHECK(strstr(r, "secret-tile-seed") == NULL, "gen tileSeed stripped");
	hw_buf_free(&out);
}

static void test_captcha_make_challenge(const mock_server *ms) {
	hw_ops_captcha_reset_state();
	set_mock_url(ms);
	hw_buf out;
	int is_err = 0;

	// Exact baseline parity error message for invalid family.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_make_challenge", "{\"family\":\"grid\",\"difficulty\":1}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out),
	             "family must be one of: grid-select, dot-target, count, odd-one-out, sequence (got \\\"grid\\\")") !=
	          NULL,
	      "invalid family exact parity");
	hw_buf_free(&out);

	// Happy path + forbidden key stripping.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_make_challenge", "{\"family\":\"grid-select\",\"difficulty\":5}", &out,
	                             &is_err),
	         0);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "ch ok");
	CHECK(strstr(r, "\"challengeId\":\"ch-123\"") != NULL, "ch id");
	CHECK(strstr(r, "\"imageRef\":\"/captcha/image/ch-123?sig=abc\"") != NULL, "ch imageRef");
	CHECK(strstr(r, "\"query\":\"Select circles\"") != NULL, "ch query");
	CHECK(strstr(r, "\"expectedCount\":2") != NULL, "ch expectedCount");
	CHECK(strstr(r, "\"gridSize\":9") != NULL, "ch gridSize");
	CHECK(strstr(r, "answerSet") == NULL, "ch answerSet stripped");
	CHECK(strstr(r, "tileLabels") == NULL, "ch tileLabels stripped");
	hw_buf_free(&out);
}

static void test_captcha_verify(const mock_server *ms) {
	hw_ops_captcha_reset_state();
	set_mock_url(ms);
	hw_buf out;
	int is_err = 0;

	// Missing answer error.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_verify", "{\"challengeId\":\"ch-1\"}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "answer is required") != NULL, "answer required");
	hw_buf_free(&out);

	// Accepted verdict + forbidden key stripped.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_verify", "{\"challengeId\":\"ch-123\",\"answer\":[1,3]}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"accepted\":true") != NULL, "verify accepted");
	CHECK(strstr(r, "\"verdict\":\"accept\"") != NULL, "verify verdict");
	CHECK(strstr(r, "\"reasonCode\":\"OK\"") != NULL, "verify OK");
	CHECK(strstr(r, "groundTruth") == NULL, "verify groundTruth stripped");
	hw_buf_free(&out);

	// Rejected verdict.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_verify", "{\"challengeId\":\"ch-123\",\"answer\":0}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	CHECK(strstr((const char *)hw_buf_head(&out), "\"verdict\":\"reject\"") != NULL, "verify reject");
	CHECK(strstr((const char *)hw_buf_head(&out), "\"reasonCode\":\"WRONG_ANSWER\"") != NULL, "verify wrong");
	hw_buf_free(&out);
}

static void test_captcha_audit(const mock_server *ms) {
	hw_ops_captcha_reset_state();
	set_mock_url(ms);
	hw_buf out;
	int is_err = 0;

	// Record some generated tiles first so MISSING_TILE_CLASSES triggers.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_generate_tiles", "{\"seed\":\"audit-seed-1\",\"count\":2}", &out, &is_err),
	         0);
	hw_buf_free(&out);

	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_audit", "{}", &out, &is_err), 0);
	CHECK_EQ(is_err, 0);
	const char *r = (const char *)hw_buf_head(&out);
	CHECK(strstr(r, "\"ok\":true") != NULL, "audit ok");
	CHECK(strstr(r, "\"tilesPerClass\"") != NULL, "audit tilesPerClass");
	CHECK(strstr(r, "\"difficultyDistribution\"") != NULL, "audit diffDist");
	CHECK(strstr(r, "\"pendingChallenges\"") != NULL, "audit pendingChallenges");
	CHECK(strstr(r, "\"poolAgeDistribution\"") != NULL, "audit poolAge");
	CHECK(strstr(r, "MISSING_TILE_CLASSES") != NULL, "audit missing class anomaly");
	CHECK(strstr(r, "POOL_NOT_REFILLING") != NULL, "audit pool not refilling anomaly");
	CHECK(strstr(r, "/never") == NULL, "audit corpusPath stripped");
	hw_buf_free(&out);
}

static void test_captcha_export_sheet(const mock_server *ms) {
	hw_ops_captcha_reset_state();
	set_mock_url(ms);
	hw_buf out;
	int is_err = 0;

	// human_review: false must be rejected with HUMAN_REVIEW_REQUIRED.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_export_sheet",
	                             "{\"human_review\":false,\"count\":1,\"columns\":1,\"difficulty\":1,\"seed\":1}",
	                             &out, &is_err),
	         0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "HUMAN_REVIEW_REQUIRED") != NULL, "human review gate");
	hw_buf_free(&out);

	// Happy path writes private 0600 PNG.
	char exported_path[512] = "";
	for (int i = 0; i < 5; i++) {
		hw_buf_init(&out);
		CHECK_EQ(hw_ops_captcha_exec("captcha_export_sheet",
		                             "{\"human_review\":true,\"count\":4,\"columns\":2,\"difficulty\":5,"
		                             "\"seed\":\"sheet-secret-seed\"}",
		                             &out, &is_err),
		         0);
		CHECK_EQ(is_err, 0);
		const char *r = (const char *)hw_buf_head(&out);
		CHECK(strstr(r, "\"ok\":true") != NULL, "sheet ok");
		CHECK(strstr(r, "\"notWebServable\":true") != NULL, "sheet notWebServable");
		CHECK(strstr(r, "sheet-secret-seed") == NULL, "sheet seed not echoed");
		const char *sp = strstr(r, "\"sheetPath\":\"");
		if (sp) {
			sp += 13;
			const char *ep = strchr(sp, '"');
			if (ep && (size_t)(ep - sp) < sizeof(exported_path)) {
				memcpy(exported_path, sp, (size_t)(ep - sp));
				exported_path[ep - sp] = '\0';
				struct stat st;
				CHECK_EQ(stat(exported_path, &st), 0);
				CHECK_EQ((unsigned)(st.st_mode & 0777), 0600U);
				(void)unlink(exported_path);
			}
		}
		hw_buf_free(&out);
	}

	// 6th call within window hits RATE_LIMITED.
	hw_buf_init(&out);
	CHECK_EQ(hw_ops_captcha_exec("captcha_export_sheet", "{\"human_review\":true}", &out, &is_err), 0);
	CHECK_EQ(is_err, 1);
	CHECK(strstr((const char *)hw_buf_head(&out), "RATE_LIMITED") != NULL, "sheet rate limited");
	hw_buf_free(&out);

	// Clean up private review dir.
	char dir[320];
	snprintf(dir, sizeof(dir), "/tmp/holywisp-captcha-review-%lu", (unsigned long)getpid());
	(void)rmdir(dir);
}

int main(void) {
	mock_server ms;
	CHECK_EQ(mock_server_start(&ms), 0);

	test_captcha_register_and_schemas();
	test_captcha_status(&ms);
	test_captcha_generate_tiles(&ms);
	test_captcha_make_challenge(&ms);
	test_captcha_verify(&ms);
	test_captcha_audit(&ms);
	test_captcha_export_sheet(&ms);

	mock_server_stop(&ms);
	unsetenv("HW_CAPTCHA_URL");
	printf("ok test_hw_ops_captcha\n");
	return 0;
}
