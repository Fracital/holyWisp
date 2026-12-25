/*
 * tests/test_almond_proxy.c - Unit tests for apps/almond_proxy.c
 * Verifies fail-closed init, static Bearer/Basic auth, 407 challenge, SSRF blocking,
 * Fracital /api/me email/user-ID allowlist verification with caching (against a local
 * mock HTTP server), CONNECT authority validation, and /tunnel WS auth.
 */
#include "holywisp/app.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define CHECK(expr)                                                                                                    \
	do {                                                                                                           \
		if (!(expr)) {                                                                                         \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                                \
			exit(1);                                                                                       \
		}                                                                                                      \
	} while (0)

static uint64_t g_fake_now_ms = 5000000ULL;

static uint64_t fake_now_ms(void *ud) {
	(void)ud;
	return g_fake_now_ms;
}

typedef struct mock_auth_srv {
	int listen_fd;
	int port;
	int hit_count;
	pthread_t thread;
	volatile int stop;
} mock_auth_srv;

static void *mock_auth_main(void *arg) {
	mock_auth_srv *srv = (mock_auth_srv *)arg;
	while (!srv->stop) {
		int cfd = accept(srv->listen_fd, NULL, NULL);
		if (cfd < 0) break;
		char req[4096];
		ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
		if (n > 0) {
			req[n] = '\0';
			srv->hit_count++;
			const char *resp = NULL;
			if (strstr(req, "Authorization: Bearer tok-email-ok")) {
				resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
				       "{\"user\":{\"email\":\"Dev@Example.COM\",\"id\":\"usr_other\"}}";
			} else if (strstr(req, "Authorization: Bearer tok-uid-ok")) {
				resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
				       "{\"data\":{\"user\":{\"email\":\"nope@other.org\",\"user_id\":\"usr_42\"}}}";
			} else if (strstr(req, "Authorization: Bearer tok-denied")) {
				resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n"
				       "{\"user\":{\"email\":\"stranger@evil.test\",\"id\":\"usr_999\"}}";
			} else {
				resp = "HTTP/1.1 401 Unauthorized\r\nConnection: close\r\n\r\n{\"error\":\"invalid\"}";
			}
			send(cfd, resp, strlen(resp), 0);
		}
		close(cfd);
	}
	return NULL;
}

static int mock_auth_start(mock_auth_srv *srv) {
	memset(srv, 0, sizeof(*srv));
	srv->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (srv->listen_fd < 0) return -1;
	int one = 1;
	setsockopt(srv->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	if (bind(srv->listen_fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) return -1;
	if (listen(srv->listen_fd, 8) != 0) return -1;
	socklen_t len = sizeof(sin);
	if (getsockname(srv->listen_fd, (struct sockaddr *)&sin, &len) != 0) return -1;
	srv->port = ntohs(sin.sin_port);
	return pthread_create(&srv->thread, NULL, mock_auth_main, srv);
}

static void mock_auth_stop(mock_auth_srv *srv) {
	srv->stop = 1;
	shutdown(srv->listen_fd, SHUT_RDWR);
	close(srv->listen_fd);
	pthread_join(srv->thread, NULL);
}

static int dispatch_http_ip(const hw_app_module *mod, void *st, const char *method, const char *path,
                            const char *query, const char *req_host, const char *client_ip,
                            const hw_app_header *hdrs, size_t hcount, hw_app_http_resp *resp) {
	hw_app_http_req req;
	memset(&req, 0, sizeof(req));
	req.method = method;
	req.path = path;
	req.query = query;
	req.host = req_host;
	req.client_ip = client_ip;
	req.headers = hdrs;
	req.header_count = hcount;
	hw_app_http_resp_init(resp);
	return mod->on_http(st, &req, resp);
}

static int dispatch_http(const hw_app_module *mod, void *st, const char *method, const char *path, const char *query,
                         const char *req_host, const hw_app_header *hdrs, size_t hcount, hw_app_http_resp *resp) {
	return dispatch_http_ip(mod, st, method, path, query, req_host, "127.0.0.1", hdrs, hcount, resp);
}

static int has_header(const hw_app_http_resp *resp, const char *substr) {
	for (size_t i = 0; i < resp->extra_header_count; i++) {
		if (strstr(resp->extra_headers[i], substr)) return 1;
	}
	return 0;
}

static void test_fail_closed_init(const hw_app_module *mod) {
	unsetenv("ALMOND_VPN_TOKEN");
	unsetenv("ALMOND_DEV_EMAILS");
	unsetenv("ALMOND_DEV_USER_IDS");

	char err[256] = "";
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;

	CHECK(mod->init(&host, err, sizeof(err)) == NULL);
	CHECK(strstr(err, "Refusing to start") != NULL);

	printf("  [PASS] fail-closed init without token/allowlist\n");
}

static void test_static_auth_and_ssrf(const hw_app_module *mod) {
	char err[256] = "";
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = "token=almond-secret-42";
	host.now_ms = fake_now_ms;

	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL);
	hw_app_http_resp resp;

	/* GET /healthz -> 200 JSON counters without auth */
	CHECK(dispatch_http(mod, st, "GET", "/healthz", NULL, NULL, NULL, 0, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(has_header(&resp, "Cache-Control: no-store"));
	CHECK(strstr((const char *)resp.body, "\"ok\":true") != NULL);
	CHECK(strstr((const char *)resp.body, "\"uptime_sec\":") != NULL);
	CHECK(strstr((const char *)resp.body, "\"requests_total\":1") != NULL);
	hw_app_http_resp_free(&resp);

	/* No auth -> 407 Proxy-Authenticate */
	CHECK(dispatch_http(mod, st, "CONNECT", "/1.1.1.1:443", NULL, "1.1.1.1:443", NULL, 0, &resp) == 1);
	CHECK(resp.status == 407);
	CHECK(has_header(&resp, "Proxy-Authenticate: Basic realm=\"Almond Dev VPN\""));
	hw_app_http_resp_free(&resp);

	/* Wrong Bearer -> 407 */
	hw_app_header bad[] = {{"Proxy-Authorization", "Bearer nope"}};
	CHECK(dispatch_http(mod, st, "CONNECT", "/1.1.1.1:443", NULL, "1.1.1.1:443", bad, 1, &resp) == 1);
	CHECK(resp.status == 407);
	hw_app_http_resp_free(&resp);

	/* Valid Bearer -> SSRF checks */
	hw_app_header bearer_ok[] = {{"Authorization", "Bearer almond-secret-42"}};

	/* Public IP -> 200 */
	CHECK(dispatch_http(mod, st, "CONNECT", "/1.1.1.1:443", NULL, "1.1.1.1:443", bearer_ok, 1, &resp) == 1);
	CHECK(resp.status == 200);
	hw_app_http_resp_free(&resp);

	/* Valid Basic (user:almond-secret-42 -> dXNlcjphbG1vbmQtc2VjcmV0LTQy) */
	hw_app_header basic_ok[] = {{"Proxy-Authorization", "Basic dXNlcjphbG1vbmQtc2VjcmV0LTQy"}};
	CHECK(dispatch_http(mod, st, "CONNECT", "/1.1.1.1:443", NULL, "1.1.1.1:443", basic_ok, 1, &resp) == 1);
	CHECK(resp.status == 200);
	hw_app_http_resp_free(&resp);

	/* Blocked private / loopback / link-local / CGNAT / IPv4-mapped IPv6 targets -> 403 */
	const char *const blocked[] = {
	    "127.0.0.1:8080", "10.0.0.1:443", "172.16.5.4:443", "192.168.1.1:443",
	    "169.254.169.254:80", "100.64.0.1:443", "[::1]:443", "[fc00::1]:443", "[::ffff:127.0.0.1]:443",
	};
	for (size_t i = 0; i < sizeof(blocked) / sizeof(blocked[0]); i++) {
		CHECK(dispatch_http(mod, st, "CONNECT", "/", NULL, blocked[i], bearer_ok, 1, &resp) == 1);
		CHECK(resp.status == 403);
		hw_app_http_resp_free(&resp);
	}

	/* Invalid CONNECT authority -> 400 */
	CHECK(dispatch_http(mod, st, "CONNECT", "/", NULL, "no-port", bearer_ok, 1, &resp) == 1);
	CHECK(resp.status == 400);
	hw_app_http_resp_free(&resp);

	/* Forward request without absolute URL -> 400 */
	CHECK(dispatch_http(mod, st, "GET", "/relative", NULL, NULL, bearer_ok, 1, &resp) == 1);
	CHECK(resp.status == 400);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);
	printf("  [PASS] static auth (Bearer/Basic), 407 challenge, SSRF blocking, authority validation\n");
}

static uint16_t g_last_ws_close_code = 0;

static void fake_ws_close(hw_app_ws_conn *conn, uint16_t code, const char *reason) {
	(void)conn;
	(void)reason;
	g_last_ws_close_code = code;
}

static void test_fracital_allowlist_and_ws_auth(const hw_app_module *mod) {
	mock_auth_srv srv;
	CHECK(mock_auth_start(&srv) == 0);

	char arg[512];
	snprintf(arg, sizeof(arg), "auth_host=http://127.0.0.1:%d emails=dev@example.com user_ids=usr_42", srv.port);

	char err[256] = "";
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	host.now_ms = fake_now_ms;

	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL);
	hw_app_http_resp resp;

	/* Email allowlist match (case-insensitive) */
	hw_app_header h_email[] = {{"Authorization", "Bearer tok-email-ok"}};
	CHECK(dispatch_http(mod, st, "CONNECT", "/", NULL, "1.1.1.1:443", h_email, 1, &resp) == 1);
	CHECK(resp.status == 200);
	hw_app_http_resp_free(&resp);
	CHECK(srv.hit_count == 1);

	/* Second request with same token hits 5-min cache (no extra /api/me request) */
	CHECK(dispatch_http(mod, st, "CONNECT", "/", NULL, "1.1.1.1:443", h_email, 1, &resp) == 1);
	CHECK(resp.status == 200);
	hw_app_http_resp_free(&resp);
	CHECK(srv.hit_count == 1);

	/* User-ID allowlist match (nested data.user.user_id) */
	hw_app_header h_uid[] = {{"Authorization", "Bearer tok-uid-ok"}};
	CHECK(dispatch_http(mod, st, "CONNECT", "/", NULL, "1.1.1.1:443", h_uid, 1, &resp) == 1);
	CHECK(resp.status == 200);
	hw_app_http_resp_free(&resp);
	CHECK(srv.hit_count == 2);

	/* Authenticated at Fracital but not in allowlist -> 407 */
	hw_app_header h_denied[] = {{"Authorization", "Bearer tok-denied"}};
	CHECK(dispatch_http(mod, st, "CONNECT", "/", NULL, "1.1.1.1:443", h_denied, 1, &resp) == 1);
	CHECK(resp.status == 407);
	hw_app_http_resp_free(&resp);
	CHECK(srv.hit_count == 3);

	/* WS /tunnel rejects unauthorized with 4401 and blocked target with 4403 */
	hw_app_ws_conn ws;
	memset(&ws, 0, sizeof(ws));
	ws.path = "/tunnel";
	ws.query = "target=127.0.0.1:80";
	ws.bearer_token = "tok-denied";
	ws.close = fake_ws_close;
	hw_app_ws_frame f_open = {HW_APP_WS_OPEN, NULL, 0};

	g_last_ws_close_code = 0;
	CHECK(mod->on_ws(st, &ws, &f_open) == 1);
	CHECK(g_last_ws_close_code == 4401);

	ws.bearer_token = "tok-email-ok";
	g_last_ws_close_code = 0;
	CHECK(mod->on_ws(st, &ws, &f_open) == 1);
	CHECK(g_last_ws_close_code == 4403);

	mod->destroy(st);
	mock_auth_stop(&srv);
	printf("  [PASS] Fracital /api/me email/user-ID allowlist, cache hit, WS /tunnel auth & SSRF\n");
}

static void test_healthz_and_metrics(const hw_app_module *mod) {
	mock_auth_srv srv;
	CHECK(mock_auth_start(&srv) == 0);

	char arg[512];
	snprintf(arg, sizeof(arg),
	         "token=met-tok auth_host=http://127.0.0.1:%d emails=dev@example.com", srv.port);

	char err[256] = "";
	hw_app_host_ctx host;
	memset(&host, 0, sizeof(host));
	host.abi_version = HW_APP_ABI_VERSION;
	host.arg = arg;
	host.now_ms = fake_now_ms;

	g_fake_now_ms = 5000000ULL;
	void *st = mod->init(&host, err, sizeof(err));
	CHECK(st != NULL);
	hw_app_http_resp resp;
	hw_app_header static_auth[] = {{"Authorization", "Bearer met-tok"}};
	hw_app_header email_auth[] = {{"Authorization", "Bearer tok-email-ok"}};

	/* /metrics non-loopback unauthenticated -> 401 */
	CHECK(dispatch_http_ip(mod, st, "GET", "/metrics", NULL, NULL, "203.0.113.5", NULL, 0, &resp) == 1);
	CHECK(resp.status == 401);
	hw_app_http_resp_free(&resp);

	/* /metrics missing client_ip unauthenticated -> 401 */
	CHECK(dispatch_http_ip(mod, st, "GET", "/metrics", NULL, NULL, NULL, NULL, 0, &resp) == 1);
	CHECK(resp.status == 401);
	hw_app_http_resp_free(&resp);

	/* 1 CONNECT allowed (static token) */
	CHECK(dispatch_http(mod, st, "CONNECT", "/", NULL, "1.1.1.1:443", static_auth, 1, &resp) == 1);
	CHECK(resp.status == 200);
	hw_app_http_resp_free(&resp);

	/* 1 CONNECT blocked by SSRF (cache miss then cache hit) */
	CHECK(dispatch_http(mod, st, "CONNECT", "/", NULL, "127.0.0.1:8080", email_auth, 1, &resp) == 1);
	CHECK(resp.status == 403);
	hw_app_http_resp_free(&resp);

	CHECK(dispatch_http(mod, st, "CONNECT", "/", NULL, "10.0.0.1:443", email_auth, 1, &resp) == 1);
	CHECK(resp.status == 403);
	hw_app_http_resp_free(&resp);

	/* 1 WS /tunnel attempt denied */
	hw_app_ws_conn ws;
	memset(&ws, 0, sizeof(ws));
	ws.path = "/tunnel";
	ws.query = "target=1.1.1.1:443";
	ws.bearer_token = "tok-denied";
	ws.close = fake_ws_close;
	hw_app_ws_frame f_open = {HW_APP_WS_OPEN, NULL, 0};
	CHECK(mod->on_ws(st, &ws, &f_open) == 1);

	/* Advance 7s and scrape /metrics from loopback without auth -> 200 */
	g_fake_now_ms += 7000ULL;
	CHECK(dispatch_http_ip(mod, st, "GET", "/metrics", NULL, NULL, "127.0.0.1", NULL, 0, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(strcmp(resp.content_type, "text/plain; version=0.0.4; charset=utf-8") == 0);
	CHECK(has_header(&resp, "Cache-Control: no-store"));
	CHECK(strstr((const char *)resp.body, "almond_proxy_up 1\n") != NULL);
	CHECK(strstr((const char *)resp.body, "almond_proxy_uptime_seconds 7\n") != NULL);
	CHECK(strstr((const char *)resp.body, "almond_proxy_requests_total 6\n") != NULL);
	CHECK(strstr((const char *)resp.body, "almond_proxy_connect_total 3\n") != NULL);
	CHECK(strstr((const char *)resp.body, "almond_proxy_ws_tunnel_total 1\n") != NULL);
	CHECK(strstr((const char *)resp.body, "almond_proxy_auth_cache_hits_total 1\n") != NULL);
	CHECK(strstr((const char *)resp.body, "almond_proxy_auth_cache_misses_total 2\n") != NULL);
	CHECK(strstr((const char *)resp.body, "almond_proxy_ssrf_blocked_total 2\n") != NULL);
	CHECK(strstr((const char *)resp.body, "almond_proxy_auth_denied_total 3\n") != NULL);
	hw_app_http_resp_free(&resp);

	/* /metrics from non-loopback WITH valid auth -> 200 */
	CHECK(dispatch_http_ip(mod, st, "GET", "/metrics", NULL, NULL, "203.0.113.5", static_auth, 1, &resp) == 1);
	CHECK(resp.status == 200);
	hw_app_http_resp_free(&resp);

	/* /healthz JSON counters */
	CHECK(dispatch_http(mod, st, "GET", "/healthz", NULL, NULL, NULL, 0, &resp) == 1);
	CHECK(resp.status == 200);
	CHECK(has_header(&resp, "Cache-Control: no-store"));
	CHECK(strstr((const char *)resp.body, "\"uptime_sec\":7") != NULL);
	CHECK(strstr((const char *)resp.body, "\"requests_total\":8") != NULL);
	CHECK(strstr((const char *)resp.body, "\"connect_total\":3") != NULL);
	CHECK(strstr((const char *)resp.body, "\"ws_tunnel_total\":1") != NULL);
	CHECK(strstr((const char *)resp.body, "\"auth_cache_hits\":1") != NULL);
	CHECK(strstr((const char *)resp.body, "\"auth_cache_misses\":2") != NULL);
	CHECK(strstr((const char *)resp.body, "\"ssrf_blocked_total\":2") != NULL);
	CHECK(strstr((const char *)resp.body, "\"auth_denied_total\":3") != NULL);
	hw_app_http_resp_free(&resp);

	mod->destroy(st);
	mock_auth_stop(&srv);
	printf("  [PASS] /healthz JSON counters + /metrics Prometheus exposition & loopback/auth gate\n");
}

int main(void) {
	printf("test_almond_proxy\n");
	const hw_app_module *mod = hw_app_almond_proxy_v1();
	CHECK(mod != NULL);
	CHECK(mod->abi_version == HW_APP_ABI_VERSION);
	CHECK(strcmp(mod->name, "almond_proxy") == 0);

	test_fail_closed_init(mod);
	test_static_auth_and_ssrf(mod);
	test_fracital_allowlist_and_ws_auth(mod);
	test_healthz_and_metrics(mod);

	printf("test_almond_proxy: ALL PASSED\n");
	return 0;
}
