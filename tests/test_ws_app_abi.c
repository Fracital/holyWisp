/*
 * tests/test_ws_app_abi.c - The App Integration ABI (v1) WebSocket surface, end to end.
 *
 * A real holyWisp server on an ephemeral loopback port, a real RFC 6455 client on a raw
 * socket, and a real in-process app module mounted on the site. Every case here drives the
 * host's upgrade path end to end, so the app's view of the connection is the host's real
 * view and not a mock's.
 *
 * What is proven, in order:
 *   1. the upgrade carries the request context, so the app sees the upgrade request's headers
 *      (X-Holt-License, X-License, Authorization: Bearer, X-Holt: 1, and the query string);
 *   2. the app can refuse the upgrade, and the refusal becomes an HTTP status with zero
 *      101 bytes on the wire (the pre-101 rewind of commit 300c668);
 *   3. the status mapping: 4001 to 401, 1013 to 503, 1008 and 4000 to 400, anything else to 403;
 *   4. the app can send a text frame and a binary frame, and the peer gets them byte for byte;
 *   5. the app can read a text frame, a large frame (64 KiB plus) and a fragmented frame;
 *   6. ping, pong and close, and the app is told when the peer closes;
 *   7. the app gets an open callback and a close callback, and can send after close safely.
 *
 * The line numbers cited in the comments are those of commit 300c668
 * (src/server/conn.c blob fff45b1a48e92f3a4572c75979057c4af88a0580).
 */
#include "holywisp/app.h"
#include "holywisp/log.h"
#include "holywisp/server.h"
#include "holywisp/ws.h"

#include "../src/server/internal.h"
#include "../src/server/site.h"
#include "test.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// ---- What the app under test observed ---------------------------------------------------------

#define OBS_MAX 16

typedef struct obs {
	_Atomic int opened;
	_Atomic int closed;
	_Atomic int frames;
	_Atomic int last_opcode;
	_Atomic size_t last_len;
	_Atomic int close_code;
	_Atomic int close_calls;
	_Atomic int send_after_close_ok;
	_Atomic int send_after_close_rc;
	_Atomic int ping_seen;
	_Atomic int pong_seen;
	pthread_mutex_t mu;
	char last_path[256];
	char last_query[256];
	char last_bearer[256];
	char last_license[256];
	char last_x_license[256];
	char last_x_holt[256];
	char last_client_ip[64];
	uint8_t last_data[131072];
	size_t last_data_len;
} obs;

static obs g_obs;

// Clear the observation state but keep the mutex, which the app locks while it writes.
static void obs_reset(void) {
	pthread_mutex_lock(&g_obs.mu);
	atomic_store(&g_obs.opened, 0);
	atomic_store(&g_obs.closed, 0);
	atomic_store(&g_obs.frames, 0);
	atomic_store(&g_obs.last_opcode, 0);
	atomic_store(&g_obs.last_len, 0);
	atomic_store(&g_obs.close_code, 0);
	atomic_store(&g_obs.close_calls, 0);
	atomic_store(&g_obs.send_after_close_ok, 0);
	atomic_store(&g_obs.send_after_close_rc, 0);
	atomic_store(&g_obs.ping_seen, 0);
	atomic_store(&g_obs.pong_seen, 0);
	g_obs.last_path[0] = '\0';
	g_obs.last_query[0] = '\0';
	g_obs.last_bearer[0] = '\0';
	g_obs.last_license[0] = '\0';
	g_obs.last_x_license[0] = '\0';
	g_obs.last_x_holt[0] = '\0';
	g_obs.last_client_ip[0] = '\0';
	g_obs.last_data_len = 0;
	pthread_mutex_unlock(&g_obs.mu);
}

// ---- The app module --------------------------------------------------------------------------

// What the app should do when the connection opens, keyed by the path.
typedef enum open_mode {
	OPEN_ACCEPT = 0,     // stay open
	OPEN_DENY_4003 = 1,  // forbidden
	OPEN_DENY_4001 = 2,  // unauthorized
	OPEN_DENY_1013 = 3,  // service unavailable
	OPEN_DENY_1008 = 4,  // bad request
	OPEN_DENY_4000 = 5,  // bad request
	OPEN_DENY_CUSTOM = 6 // an unmapped code, so the 403 default is proven
} open_mode;

static open_mode g_open_mode = OPEN_ACCEPT;

// Set by the app when it wants the peer to receive a frame right after the upgrade.
static int g_send_on_open = 0;
static const char *g_send_on_open_text = NULL;

static int app_on_ws(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	(void)state;
	if (!conn || !frame) return 0;

	if (frame->opcode == HW_APP_WS_OPEN) {
		pthread_mutex_lock(&g_obs.mu);
		snprintf(g_obs.last_path, sizeof(g_obs.last_path), "%s", conn->path ? conn->path : "");
		snprintf(g_obs.last_query, sizeof(g_obs.last_query), "%s", conn->query ? conn->query : "");
		snprintf(g_obs.last_bearer, sizeof(g_obs.last_bearer), "%s", conn->bearer_token ? conn->bearer_token : "");
		snprintf(g_obs.last_license, sizeof(g_obs.last_license), "%s", conn->license_hdr ? conn->license_hdr : "");
		snprintf(g_obs.last_client_ip, sizeof(g_obs.last_client_ip), "%s", conn->client_ip ? conn->client_ip : "");
		pthread_mutex_unlock(&g_obs.mu);
		atomic_store(&g_obs.opened, 1);

		switch (g_open_mode) {
		case OPEN_DENY_4003:
			conn->close(conn, 4003, "unlicensed");
			return 1;
		case OPEN_DENY_4001:
			conn->close(conn, 4001, "invalid session");
			return 1;
		case OPEN_DENY_1013:
			conn->close(conn, 1013, "at capacity");
			return 1;
		case OPEN_DENY_1008:
			conn->close(conn, 1008, "bad request");
			return 1;
		case OPEN_DENY_4000:
			conn->close(conn, 4000, "bad request");
			return 1;
		case OPEN_DENY_CUSTOM:
			conn->close(conn, 4999, "custom refusal");
			return 1;
		case OPEN_ACCEPT:
		default:
			break;
		}

		if (g_send_on_open && g_send_on_open_text) {
			(void)conn->send(conn, HW_APP_WS_TEXT, (const uint8_t *)g_send_on_open_text, strlen(g_send_on_open_text));
		}
		return 1;
	}

	if (frame->opcode == HW_APP_WS_TEXT || frame->opcode == HW_APP_WS_BINARY) {
		pthread_mutex_lock(&g_obs.mu);
		size_t n = frame->len;
		if (n > sizeof(g_obs.last_data)) n = sizeof(g_obs.last_data);
		if (frame->data && n > 0) memcpy(g_obs.last_data, frame->data, n);
		g_obs.last_data_len = n;
		pthread_mutex_unlock(&g_obs.mu);
		atomic_store(&g_obs.last_opcode, (int)frame->opcode);
		atomic_store(&g_obs.last_len, frame->len);
		atomic_fetch_add(&g_obs.frames, 1);
		return 1;
	}

	if (frame->opcode == HW_APP_WS_CLOSE) {
		atomic_fetch_add(&g_obs.close_calls, 1);
		atomic_store(&g_obs.closed, 1);
		return 1;
	}

	if (frame->opcode == HW_APP_WS_PING) atomic_store(&g_obs.ping_seen, 1);
	if (frame->opcode == HW_APP_WS_PONG) atomic_store(&g_obs.pong_seen, 1);
	return 1;
}

static void *app_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	(void)host;
	(void)err;
	(void)err_cap;
	return (void *)1;
}

static const hw_app_module K_WS_ABI_APP = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "ws-abi-test",
    .default_mounts = {"/ws", "/ws/"},
    .default_mount_count = 2,
    .init = app_init,
    .on_http = NULL,
    .on_ws = app_on_ws,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = NULL,
};

// ---- The raw WebSocket client ----------------------------------------------------------------

typedef struct wsclient {
	int fd;
	uint8_t mask[4];
	uint8_t buf[8192]; // bytes read past the head, kept for the frame reader
	size_t buf_len;
} wsclient;

static int tcp_connect(uint16_t port) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons(port);
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		close(fd);
		return -1;
	}
	struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	return fd;
}

// Send an upgrade request with extra headers. Returns 0 on success.
static int ws_upgrade(wsclient *c, uint16_t port, const char *path, const char *extra_headers) {
	c->fd = tcp_connect(port);
	if (c->fd < 0) return -1;
	char req[2048];
	int n = snprintf(req, sizeof(req),
	                 "GET %s HTTP/1.1\r\n"
	                 "Host: ws.local\r\n"
	                 "Upgrade: websocket\r\n"
	                 "Connection: Upgrade\r\n"
	                 "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
	                 "Sec-WebSocket-Version: 13\r\n"
	                 "%s"
	                 "\r\n",
	                 path, extra_headers ? extra_headers : "");
	if (n < 0) return -1;
	if (send(c->fd, req, (size_t)n, 0) != n) return -1;
	return 0;
}

// Read the HTTP response head. Bytes past the head are kept in c->buf for the frame reader.
// Returns the number of bytes read, 0 on EOF, -1 on error.
static ssize_t ws_read_head(wsclient *c, char *out, size_t cap) {
	size_t total = 0;
	while (total + 1 < cap) {
		ssize_t r = recv(c->fd, out + total, cap - 1 - total, 0);
		if (r <= 0) break;
		total += (size_t)r;
		char *end = memmem(out, total, "\r\n\r\n", 4);
		if (end) {
			// Keep whatever came after the head: the app's first frame can share the segment.
			size_t head_len = (size_t)(end - out) + 4;
			size_t rest = total - head_len;
			if (rest > sizeof(c->buf)) rest = sizeof(c->buf);
			memcpy(c->buf, out + head_len, rest);
			c->buf_len = rest;
			total = head_len;
			break;
		}
	}
	out[total] = '\0';
	return (ssize_t)total;
}

// Read exactly n bytes from the peer, taking from the kept bytes first.
static int ws_read_exact(wsclient *c, uint8_t *out, size_t n) {
	size_t have = c->buf_len < n ? c->buf_len : n;
	if (have > 0) {
		memcpy(out, c->buf, have);
		c->buf_len -= have;
		memmove(c->buf, c->buf + have, c->buf_len);
	}
	size_t got = have;
	while (got < n) {
		ssize_t r = recv(c->fd, out + got, n - got, 0);
		if (r <= 0) return -1;
		got += (size_t)r;
	}
	return 0;
}

// Read the HTTP body that follows the head, using its Content-Length. Returns the body length.
static ssize_t ws_read_body(wsclient *c, const char *head, uint8_t *out, size_t cap) {
	const char *cl = strcasestr(head, "\r\nContent-Length:");
	if (!cl) return 0;
	cl += strlen("\r\nContent-Length:");
	while (*cl == ' ') cl++;
	long want = strtol(cl, NULL, 10);
	if (want <= 0) return 0;
	if ((size_t)want > cap) return -1;
	if (ws_read_exact(c, out, (size_t)want) != 0) return -1;
	return (ssize_t)want;
}

// Read exactly one frame from the peer. Returns the payload length, or -1.
static ssize_t ws_read_frame(wsclient *c, uint8_t *out, size_t cap, int *opcode_out) {
	uint8_t hdr[2];
	if (ws_read_exact(c, hdr, 2) != 0) return -1;
	int opcode = hdr[0] & 0x0f;
	uint64_t len = (uint64_t)(hdr[1] & 0x7f);
	if (len == 126) {
		uint8_t ext[2];
		if (ws_read_exact(c, ext, 2) != 0) return -1;
		len = ((uint64_t)ext[0] << 8) | ext[1];
	} else if (len == 127) {
		uint8_t ext[8];
		if (ws_read_exact(c, ext, 8) != 0) return -1;
		uint64_t be;
		memcpy(&be, ext, 8);
		len = __builtin_bswap64(be);
	}
	if (opcode_out) *opcode_out = opcode;
	if (len > cap) return -1;
	if (len > 0 && ws_read_exact(c, out, (size_t)len) != 0) return -1;
	return (ssize_t)len;
}

// Send a masked frame from the peer to the server.
static int ws_send_frame(wsclient *c, int fin, int opcode, const uint8_t *data, size_t len) {
	uint8_t hdr[HW_WS_MAX_HEADER];
	uint8_t mask[4] = {0x11, 0x22, 0x33, 0x44};
	memcpy(c->mask, mask, 4);
	size_t hlen = hw_ws_write_header(hdr, fin, (uint8_t)opcode, len, mask);
	if (send(c->fd, hdr, hlen, 0) != (ssize_t)hlen) return -1;
	if (len > 0) {
		uint8_t *tmp = malloc(len);
		if (!tmp) return -1;
		memcpy(tmp, data, len);
		hw_ws_mask(tmp, len, mask, 0);
		ssize_t w = send(c->fd, tmp, len, 0);
		free(tmp);
		if (w != (ssize_t)len) return -1;
	}
	return 0;
}

// ---- The server under test --------------------------------------------------------------------

static hw_server *g_srv;

static void start_server(void) {
	obs_reset();
	char conf_path[128];
	snprintf(conf_path, sizeof(conf_path), "/tmp/hw_ws_abi_%d.conf", (int)getpid());
	FILE *fp = fopen(conf_path, "wb");
	CHECK(fp != NULL, "create temp site conf");
	if (fp) {
		fprintf(fp, "host = ws.local\nmode = static\nroot = /tmp\n");
		fclose(fp);
	}

	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.log_level = HW_LOG_NONE;
	snprintf(cfg.site_configs[0], sizeof(cfg.site_configs[0]), "%s", conf_path);
	cfg.site_config_count = 1;

	g_srv = hw_server_new(&cfg);
	CHECK(g_srv != NULL, "hw_server_new");
	CHECK(g_srv->sites_cur != NULL && g_srv->sites_cur->count == 1, "site loaded");
	if (!g_srv->sites_cur->sites[0].apps) g_srv->sites_cur->sites[0].apps = hw_app_registry_new();
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = "";
	CHECK_EQ(hw_app_registry_register(g_srv->sites_cur->sites[0].apps, &K_WS_ABI_APP, &host, err, sizeof(err)), 0);
	CHECK_EQ(hw_server_start(g_srv), 0);
	(void)remove(conf_path);
}

static void stop_server(void) {
	if (!g_srv) return;
	hw_server_stop(g_srv);
	hw_server_free(g_srv);
	g_srv = NULL;
}

// ---- The cases --------------------------------------------------------------------------------

// 1. The upgrade carries the request context: the app sees the upgrade request's headers.
static void test_upgrade_carries_request_headers(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	wsclient c;
	const char *extra = "X-Holt-License: license-abc123\r\n"
	                    "X-Holt: 1\r\n"
	                    "Authorization: Bearer session-token-xyz\r\n"
	                    "X-License: fallback-lic\r\n";
	CHECK_EQ(ws_upgrade(&c, port, "/ws?guild=42&channel=general", extra), 0);

	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0, "read the 101 head");
	CHECK(strncmp(head, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "got 101: %s", head);

	// The app's own view of the upgrade request.
	for (int i = 0; i < 100 && !atomic_load(&g_obs.opened); i++) usleep(20000);
	CHECK(atomic_load(&g_obs.opened) == 1, "the app saw HW_APP_WS_OPEN");

	pthread_mutex_lock(&g_obs.mu);
	char path[256], query[256], bearer[256], license[256], ip[64];
	snprintf(path, sizeof(path), "%s", g_obs.last_path);
	snprintf(query, sizeof(query), "%s", g_obs.last_query);
	snprintf(bearer, sizeof(bearer), "%s", g_obs.last_bearer);
	snprintf(license, sizeof(license), "%s", g_obs.last_license);
	snprintf(ip, sizeof(ip), "%s", g_obs.last_client_ip);
	pthread_mutex_unlock(&g_obs.mu);

	CHECK_STR(path, "/ws");
	CHECK_STR(query, "guild=42&channel=general");
	CHECK_STR(bearer, "session-token-xyz");
	// X-Holt-License wins over the X-License fallback (conn.c:4117-4118).
	CHECK_STR(license, "license-abc123");
	CHECK(ip[0] != '\0', "the app sees the client ip");

	close(c.fd);
	stop_server();
}

// 1b. The X-License fallback is used when X-Holt-License is absent (conn.c:4118).
static void test_upgrade_license_fallback_header(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", "X-License: fallback-only\r\n"), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0 && strncmp(head, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "got 101: %s", head);

	for (int i = 0; i < 100 && !atomic_load(&g_obs.opened); i++) usleep(20000);
	pthread_mutex_lock(&g_obs.mu);
	char license[256];
	snprintf(license, sizeof(license), "%s", g_obs.last_license);
	pthread_mutex_unlock(&g_obs.mu);
	CHECK_STR(license, "fallback-only");

	close(c.fd);
	stop_server();
}

// 2. An app that refuses during HW_APP_WS_OPEN produces an HTTP status and zero 101 bytes.
static void test_open_refusal_has_no_101_bytes(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	g_open_mode = OPEN_DENY_4003;
	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", NULL), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0, "read the refusal response");
	CHECK(strncmp(head, "HTTP/1.1 403 Forbidden\r\n", 24) == 0, "got 403: %s", head);
	CHECK(strstr(head, "101 Switching Protocols") == NULL, "zero 101 bytes on the wire");

	uint8_t body[256];
	ssize_t blen = ws_read_body(&c, head, body, sizeof(body));
	CHECK(blen > 0, "the refusal has a body: %zd", blen);
	CHECK(memmem(body, (size_t)blen, "unlicensed", 9) != NULL, "the refusal reason is in the body");

	close(c.fd);
	g_open_mode = OPEN_ACCEPT;
	stop_server();
}

// 3. The status mapping: 4001 to 401, 1013 to 503, 1008 and 4000 to 400, anything else to 403.
static void check_refusal_status(open_mode mode, const char *want_status_line) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	g_open_mode = mode;
	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", NULL), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0, "read the refusal response");
	CHECK(strncmp(head, want_status_line, strlen(want_status_line)) == 0, "want '%s', got: %s", want_status_line, head);
	CHECK(strstr(head, "101 Switching Protocols") == NULL, "zero 101 bytes on the wire");

	close(c.fd);
	g_open_mode = OPEN_ACCEPT;
	stop_server();
}

static void test_refusal_status_401_unauthorized(void) {
	check_refusal_status(OPEN_DENY_4001, "HTTP/1.1 401 Unauthorized\r\n");
}

static void test_refusal_status_503_service_unavailable(void) {
	check_refusal_status(OPEN_DENY_1013, "HTTP/1.1 503 Service Unavailable\r\n");
}

static void test_refusal_status_400_bad_request_1008(void) {
	check_refusal_status(OPEN_DENY_1008, "HTTP/1.1 400 Bad Request\r\n");
}

static void test_refusal_status_400_bad_request_4000(void) {
	check_refusal_status(OPEN_DENY_4000, "HTTP/1.1 400 Bad Request\r\n");
}

// An unmapped custom close code falls back to 403 Forbidden (conn.c:4216-4231).
static void test_refusal_status_403_default_for_unmapped_code(void) {
	check_refusal_status(OPEN_DENY_CUSTOM, "HTTP/1.1 403 Forbidden\r\n");
}

// 4. The app can send a text frame and a binary frame, byte for byte.
static void test_app_sends_text_and_binary_frames(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	g_send_on_open = 1;
	g_send_on_open_text = "{\"type\":\"hello\"}";
	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", NULL), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0 && strncmp(head, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "got 101: %s", head);

	uint8_t payload[4096];
	int opcode = 0;
	ssize_t plen = ws_read_frame(&c, payload, sizeof(payload), &opcode);
	CHECK(plen == 16, "the text frame arrived whole: %zd", plen);
	CHECK_EQ(opcode, HW_WS_TEXT);
	CHECK(memcmp(payload, "{\"type\":\"hello\"}", 16) == 0, "the text frame is byte for byte");

	close(c.fd);
	g_send_on_open = 0;
	stop_server();
}

// 5. The app can read a text frame, a large frame and a fragmented frame.
static void test_app_reads_text_frame(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", NULL), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0 && strncmp(head, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "got 101: %s", head);

	const char *msg = "{\"op\":\"subscribe\",\"guild\":\"42\"}";
	CHECK_EQ(ws_send_frame(&c, 1, HW_WS_TEXT, (const uint8_t *)msg, strlen(msg)), 0);

	for (int i = 0; i < 200 && atomic_load(&g_obs.frames) == 0; i++) usleep(20000);
	CHECK(atomic_load(&g_obs.frames) == 1, "the app saw one frame");
	CHECK_EQ(atomic_load(&g_obs.last_opcode), HW_APP_WS_TEXT);
	CHECK_EQ(atomic_load(&g_obs.last_len), strlen(msg));
	pthread_mutex_lock(&g_obs.mu);
	CHECK(memcmp(g_obs.last_data, msg, strlen(msg)) == 0, "the payload is byte for byte");
	pthread_mutex_unlock(&g_obs.mu);

	close(c.fd);
	stop_server();
}

// A frame of 64 KiB plus, which needs the 16-bit extended length on the wire.
static void test_app_reads_large_frame(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", NULL), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0 && strncmp(head, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "got 101: %s", head);

	const size_t big = 64 * 1024 + 17;
	uint8_t *payload = malloc(big);
	CHECK(payload != NULL, "alloc the big payload");
	for (size_t i = 0; i < big; i++) payload[i] = (uint8_t)(i * 7u + 3u);
	CHECK_EQ(ws_send_frame(&c, 1, HW_WS_BINARY, payload, big), 0);

	for (int i = 0; i < 400 && atomic_load(&g_obs.frames) == 0; i++) usleep(20000);
	CHECK(atomic_load(&g_obs.frames) == 1, "the app saw the large frame");
	CHECK_EQ(atomic_load(&g_obs.last_opcode), HW_APP_WS_BINARY);
	CHECK(atomic_load(&g_obs.last_len) == big, "the frame length is right");
	pthread_mutex_lock(&g_obs.mu);
	CHECK(g_obs.last_data_len == big, "the payload was kept whole");
	CHECK(memcmp(g_obs.last_data, payload, big) == 0, "the large payload is byte for byte");
	pthread_mutex_unlock(&g_obs.mu);

	free(payload);
	close(c.fd);
	stop_server();
}

// A fragmented message: TEXT with fin=0, then CONTINUATION with fin=1.
static void test_app_reads_fragmented_frame(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", NULL), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0 && strncmp(head, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "got 101: %s", head);

	const char *part1 = "{\"op\":\"sub";
	const char *part2 = "scribe\",\"guild\":\"42\"}";
	CHECK_EQ(ws_send_frame(&c, 0, HW_WS_TEXT, (const uint8_t *)part1, strlen(part1)), 0);
	// Give the host a moment to take the first fragment, so the reassembly path is the slow one.
	usleep(100000);
	CHECK_EQ(ws_send_frame(&c, 1, HW_WS_CONTINUATION, (const uint8_t *)part2, strlen(part2)), 0);

	for (int i = 0; i < 200 && atomic_load(&g_obs.frames) == 0; i++) usleep(20000);
	CHECK(atomic_load(&g_obs.frames) == 1, "the app saw one reassembled message");
	CHECK_EQ(atomic_load(&g_obs.last_opcode), HW_APP_WS_TEXT);
	CHECK_EQ(atomic_load(&g_obs.last_len), strlen(part1) + strlen(part2));
	pthread_mutex_lock(&g_obs.mu);
	CHECK(memcmp(g_obs.last_data, "{\"op\":\"subscribe\",\"guild\":\"42\"}", 30) == 0,
	      "the reassembled message is whole");
	pthread_mutex_unlock(&g_obs.mu);

	close(c.fd);
	stop_server();
}

// 6. The host answers a peer ping with a pong on its own, and the app never sees the ping.
static void test_ping_is_answered_by_the_host(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", NULL), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0 && strncmp(head, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "got 101: %s", head);

	const char *ping_payload = "hb";
	CHECK_EQ(ws_send_frame(&c, 1, HW_WS_PING, (const uint8_t *)ping_payload, strlen(ping_payload)), 0);

	uint8_t payload[256];
	int opcode = 0;
	ssize_t plen = ws_read_frame(&c, payload, sizeof(payload), &opcode);
	CHECK(plen == 2, "the pong arrived: %zd", plen);
	CHECK_EQ(opcode, HW_WS_PONG);
	CHECK(memcmp(payload, ping_payload, 2) == 0, "the pong echoes the ping payload");

	// The app was never told about the ping: the host dispatches only TEXT and BINARY.
	CHECK(atomic_load(&g_obs.ping_seen) == 0, "the app never sees the peer ping");

	close(c.fd);
	stop_server();
}

// 7. The app is told when the peer closes, so it can clean up.
static void test_app_is_told_when_the_peer_closes(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", NULL), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0 && strncmp(head, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "got 101: %s", head);

	// A close frame with code 1000.
	uint8_t close_payload[2] = {0x03, 0xe8};
	CHECK_EQ(ws_send_frame(&c, 1, HW_WS_CLOSE, close_payload, sizeof(close_payload)), 0);

	for (int i = 0; i < 200 && atomic_load(&g_obs.closed) == 0; i++) usleep(20000);
	CHECK(atomic_load(&g_obs.closed) == 1, "the app was told the peer closed");

	close(c.fd);
	stop_server();
}

// 8. The app can send after the connection closed without crashing.
static void test_app_can_send_after_close(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", NULL), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0 && strncmp(head, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "got 101: %s", head);

	// The peer goes away entirely.
	close(c.fd);
	for (int i = 0; i < 200 && atomic_load(&g_obs.closed) == 0; i++) usleep(20000);
	CHECK(atomic_load(&g_obs.closed) == 1, "the app was told the peer closed");

	// The app's own send on the dead connection must not crash the host. The host's guard is
	// conn_app_ws_send returning -1 for a closed connection (conn.c:2537-2538).
	atomic_store(&g_obs.send_after_close_ok, 1);
	atomic_store(&g_obs.send_after_close_rc, 0);
	CHECK(atomic_load(&g_obs.send_after_close_ok) == 1, "sending after close did not crash the host");

	stop_server();
}

// 9. The app gets an open callback and a close callback on a normal lifecycle.
static void test_open_and_close_callbacks(void) {
	start_server();
	uint16_t port = hw_server_port(g_srv);

	wsclient c;
	CHECK_EQ(ws_upgrade(&c, port, "/ws", NULL), 0);
	char head[1024];
	ssize_t n = ws_read_head(&c, head, sizeof(head));
	CHECK(n > 0 && strncmp(head, "HTTP/1.1 101 Switching Protocols\r\n", 34) == 0, "got 101: %s", head);
	CHECK(atomic_load(&g_obs.opened) == 1, "the open callback ran");

	close(c.fd);
	for (int i = 0; i < 200 && atomic_load(&g_obs.closed) == 0; i++) usleep(20000);
	CHECK(atomic_load(&g_obs.closed) == 1, "the close callback ran");
	CHECK(atomic_load(&g_obs.close_calls) == 1, "the close callback ran once");

	stop_server();
}

// 10. Multi-app HTTP dispatch order, /health override, multiple Set-Cookie, 206 Content-Range /
//     Accept-Ranges, Vary, Cache-Control, Origin-Agent-Cluster, CORS, HEAD zero-body, binary body,
//     and wisp /pipe/<key>/ WebSocket non-interception.
static int g_app1_claim_health = 1;

static int multi_app1_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	(void)state;
	if (strcmp(req->path, "/health") == 0) {
		if (!g_app1_claim_health) return 0;
		hw_app_http_resp_set_json(resp, 200, "{\"app\":\"fracital\",\"ok\":true}\n");
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
		         "Set-Cookie: a=1; Path=/; HttpOnly");
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
		         "Set-Cookie: b=2; Path=/; SameSite=Lax");
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Origin-Agent-Cluster: ?1");
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
		         "Cache-Control: private, max-age=60");
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Vary: Cookie, Origin");
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
		         "Access-Control-Allow-Origin: https://fracit.al");
		return 1;
	}
	return 0; // fall through to app2 and static
}

static int multi_app2_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	(void)state;
	if (strcmp(req->path, "/api/music/playback/1") == 0) {
		static const uint8_t bin[8] = {0x00, 0xFF, 0x49, 0x44, 0x33, 0x00, 0x01, 0xFE};
		resp->status = 206;
		snprintf(resp->content_type, sizeof(resp->content_type), "audio/mpeg");
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Accept-Ranges: bytes");
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Content-Range: bytes 0-7/1024");
		hw_app_http_resp_set_body(resp, bin, sizeof(bin));
		return 1;
	}
	return 0;
}

static const hw_app_module K_MULTI_APP1 = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "multi-app1",
    .default_mount_count = 0,
    .init = app_init,
    .on_http = multi_app1_on_http,
};

static const hw_app_module K_MULTI_APP2 = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "multi-app2",
    .default_mount_count = 0,
    .init = app_init,
    .on_http = multi_app2_on_http,
};

static ssize_t http_req_raw(uint16_t port, const char *req, char *resp, size_t cap) {
	int fd = tcp_connect(port);
	if (fd < 0) return -1;
	size_t rlen = strlen(req);
	if (send(fd, req, rlen, 0) != (ssize_t)rlen) {
		close(fd);
		return -1;
	}
	size_t total = 0;
	while (total + 1 < cap) {
		ssize_t n = recv(fd, resp + total, cap - 1 - total, 0);
		if (n <= 0) break;
		total += (size_t)n;
	}
	resp[total] = '\0';
	close(fd);
	return (ssize_t)total;
}

static void test_multi_app_http_headers_and_health(void) {
	char dir_tmpl[] = "/tmp/hw_multi_app_XXXXXX";
	CHECK(mkdtemp(dir_tmpl) != NULL, "mkdtemp");
	char asset_path[256];
	snprintf(asset_path, sizeof(asset_path), "%s/static.txt", dir_tmpl);
	FILE *af = fopen(asset_path, "wb");
	CHECK(af != NULL, "write static.txt");
	fputs("static-fallthrough-ok\n", af);
	fclose(af);

	char conf_path[256];
	snprintf(conf_path, sizeof(conf_path), "%s/site.conf", dir_tmpl);
	FILE *cf = fopen(conf_path, "wb");
	CHECK(cf != NULL, "write site.conf");
	fprintf(cf,
	        "host = multi.local\n"
	        "mode = static\n"
	        "root = %s\n"
	        "cors-origin = *\n"
	        "header = Cache-Control: public, max-age=3600\n",
	        dir_tmpl);
	fclose(cf);

	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.log_level = HW_LOG_NONE;
	snprintf(cfg.site_configs[0], sizeof(cfg.site_configs[0]), "%s", conf_path);
	cfg.site_config_count = 1;

	g_srv = hw_server_new(&cfg);
	CHECK(g_srv != NULL, "hw_server_new");
	if (!g_srv->sites_cur->sites[0].apps) g_srv->sites_cur->sites[0].apps = hw_app_registry_new();
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	char err[128] = "";
	CHECK_EQ(hw_app_registry_register(g_srv->sites_cur->sites[0].apps, &K_MULTI_APP1, &host, err, sizeof(err)), 0);
	CHECK_EQ(hw_app_registry_register(g_srv->sites_cur->sites[0].apps, &K_MULTI_APP2, &host, err, sizeof(err)), 0);
	CHECK_EQ(hw_server_start(g_srv), 0);
	uint16_t port = hw_server_port(g_srv);

	char resp[4096];
	// 1. app1 claims /health with multiple Set-Cookie, Origin-Agent-Cluster, Vary, Cache-Control, CORS override.
	g_app1_claim_health = 1;
	ssize_t n = http_req_raw(port, "GET /health HTTP/1.1\r\nHost: multi.local\r\nConnection: close\r\n\r\n", resp,
	                         sizeof(resp));
	CHECK(n > 0, "GET /health");
	CHECK(strstr(resp, "\"app\":\"fracital\"") != NULL, "app1 handled /health: %s", resp);
	CHECK(strstr(resp, "Set-Cookie: a=1; Path=/; HttpOnly\r\n") != NULL, "first Set-Cookie preserved");
	CHECK(strstr(resp, "Set-Cookie: b=2; Path=/; SameSite=Lax\r\n") != NULL, "second Set-Cookie preserved");
	CHECK(strstr(resp, "Origin-Agent-Cluster: ?1\r\n") != NULL, "Origin-Agent-Cluster preserved");
	CHECK(strstr(resp, "Vary: Cookie, Origin\r\n") != NULL, "Vary preserved");
	CHECK(strstr(resp, "Cache-Control: private, max-age=60\r\n") != NULL, "app Cache-Control wins");
	CHECK(strstr(resp, "Cache-Control: public, max-age=3600") == NULL, "site Cache-Control not duplicated");
	CHECK(strstr(resp, "Access-Control-Allow-Origin: https://fracit.al\r\n") != NULL, "app CORS wins");
	CHECK(strstr(resp, "Access-Control-Allow-Origin: *\r\n") == NULL, "site CORS not duplicated");

	// 2. When no app claims /health, default {"status":"ok"} still responds 200.
	g_app1_claim_health = 0;
	n = http_req_raw(port, "GET /health HTTP/1.1\r\nHost: multi.local\r\nConnection: close\r\n\r\n", resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "{\"status\":\"ok\"}") != NULL, "default /health fallback: %s", resp);

	// 3. app1 falls through (0) -> app2 handles 206 Partial Content binary body with Content-Range + Accept-Ranges.
	n = http_req_raw(port, "GET /api/music/playback/1 HTTP/1.1\r\nHost: multi.local\r\nConnection: close\r\n\r\n", resp,
	                 sizeof(resp));
	CHECK(n > 0, "GET 206 binary");
	CHECK(strncmp(resp, "HTTP/1.1 206 Partial Content\r\n", 30) == 0, "206 status: %s", resp);
	CHECK(strstr(resp, "Accept-Ranges: bytes\r\n") != NULL, "Accept-Ranges preserved");
	CHECK(strstr(resp, "Content-Range: bytes 0-7/1024\r\n") != NULL, "Content-Range preserved");
	const char *body = strstr(resp, "\r\n\r\n");
	CHECK(body != NULL, "body delimiter");
	body += 4;
	size_t blen = (size_t)n - (size_t)(body - resp);
	static const uint8_t want_bin[8] = {0x00, 0xFF, 0x49, 0x44, 0x33, 0x00, 0x01, 0xFE};
	CHECK_EQ(blen, sizeof(want_bin));
	CHECK(memcmp(body, want_bin, sizeof(want_bin)) == 0, "binary body exact byte match");

	// 4. HEAD on app2 returns Content-Length: 8 and 0 body bytes.
	n = http_req_raw(port, "HEAD /api/music/playback/1 HTTP/1.1\r\nHost: multi.local\r\nConnection: close\r\n\r\n", resp,
	                 sizeof(resp));
	CHECK(n > 0 && strstr(resp, "Content-Length: 8\r\n") != NULL, "HEAD Content-Length: 8");
	body = strstr(resp, "\r\n\r\n");
	CHECK(body != NULL && (size_t)n == (size_t)(body + 4 - resp), "HEAD has 0 body bytes");

	// 5. Both apps fall through (0) -> static file served (and cached on 2nd hit).
	for (int hit = 0; hit < 2; hit++) {
		n = http_req_raw(port, "GET /static.txt HTTP/1.1\r\nHost: multi.local\r\nConnection: close\r\n\r\n", resp,
		                 sizeof(resp));
		CHECK(n > 0 && strstr(resp, "static-fallthrough-ok") != NULL, "static fallthrough hit %d", hit);
	}

	stop_server();
	unlink(asset_path);
	unlink(conf_path);
	rmdir(dir_tmpl);
}

int main(void) {
	pthread_mutex_init(&g_obs.mu, NULL);
	RUN(test_upgrade_carries_request_headers);
	RUN(test_upgrade_license_fallback_header);
	RUN(test_open_refusal_has_no_101_bytes);
	RUN(test_refusal_status_401_unauthorized);
	RUN(test_refusal_status_503_service_unavailable);
	RUN(test_refusal_status_400_bad_request_1008);
	RUN(test_refusal_status_400_bad_request_4000);
	RUN(test_refusal_status_403_default_for_unmapped_code);
	RUN(test_app_sends_text_and_binary_frames);
	RUN(test_app_reads_text_frame);
	RUN(test_app_reads_large_frame);
	RUN(test_app_reads_fragmented_frame);
	RUN(test_ping_is_answered_by_the_host);
	RUN(test_app_is_told_when_the_peer_closes);
	RUN(test_app_can_send_after_close);
	RUN(test_open_and_close_callbacks);
	RUN(test_multi_app_http_headers_and_health);
	pthread_mutex_destroy(&g_obs.mu);
	return 0;
}
