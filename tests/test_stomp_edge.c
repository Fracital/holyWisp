/*
 * Unit & HMR tests for Wisp 0xE7 Page Bundle, hw_stomp_edge_v1 C-ABI, atomic .so HMR,
 * SSRF egress_check_addr, async worker-pool offload, and HTTP POST /stomp/pb bridge.
 */
#include "holywisp/app.h"
#include "holywisp/client.h"
#include "holywisp/server.h"
#include "holywisp/stomp_edge.h"
#include "holywisp/wisp.h"

#include "server/stomp_edge.h"
#include "test.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/socket.h>

static void build_masked_pb_req(uint8_t *out, size_t *out_len, const char *url, const char *method,
                                uint64_t cache_hash) {
	uint8_t key[16];
	for (int i = 0; i < 16; i++) key[i] = (uint8_t)(0xA0u + i);
	memcpy(out, key, 16);

	uint8_t plain[512];
	size_t p = 0;
	plain[p++] = HW_PB_WIRE_VERSION;
	plain[p++] = 0x1Fu; // js|css|fonts|icons|scope_css
	uint16_t ulen = (uint16_t)strlen(url);
	hw_put_le16(plain + p, ulen);
	p += 2;
	memcpy(plain + p, url, ulen);
	p += ulen;
	uint16_t mlen = (uint16_t)strlen(method);
	hw_put_le16(plain + p, mlen);
	p += 2;
	memcpy(plain + p, method, mlen);
	p += mlen;
	// 1 header: Accept: text/html
	hw_put_le16(plain + p, 1);
	p += 2;
	hw_put_le16(plain + p, 6);
	p += 2;
	memcpy(plain + p, "Accept", 6);
	p += 6;
	hw_put_le16(plain + p, 9);
	p += 2;
	memcpy(plain + p, "text/html", 9);
	p += 9;
	// 1 cache hash
	hw_put_le16(plain + p, 1);
	p += 2;
	hw_put_le64(plain + p, cache_hash);
	p += 8;
	// 0-byte body
	hw_put_le32(plain + p, 0);
	p += 4;

	for (size_t i = 0; i < p; i++) out[16 + i] = plain[i] ^ key[i & 15u];
	*out_len = 16 + p;
}

static void test_wisp_ext_0xe7_codec(void) {
	uint8_t pkt[64];
	size_t n = hw_wisp_build_info(pkt, HW_WISP_MAJOR, HW_WISP_MINOR);
	uint8_t meta[2] = {HW_PB_EXT_VERSION, HW_PB_FLAG_COMPRESS | HW_PB_FLAG_STREAMING};
	n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_PAGE_BUNDLE, meta, sizeof(meta));

	hw_wisp_packet wp;
	CHECK_EQ(hw_wisp_parse(pkt, n, &wp), 0);
	hw_wisp_info info;
	CHECK_EQ(hw_wisp_parse_info(&wp, &info), 0);
	CHECK_EQ(info.has_page_bundle, 1);
	CHECK_EQ(info.page_bundle_ver, HW_PB_EXT_VERSION);
	CHECK_EQ(info.page_bundle_flags, (uint8_t)(HW_PB_FLAG_COMPRESS | HW_PB_FLAG_STREAMING));
}

static void test_pb_wire_request_framing(void) {
	uint8_t req[512];
	size_t req_len = 0;
	build_masked_pb_req(req, &req_len, "https://www.google.com/", "GET", 0x1122334455667788ULL);

	size_t exp = 0;
	// Partial prefixes return 0 (need more bytes).
	CHECK_EQ(hw_stomp_edge_req_complete(req, 10, &exp), 0);
	CHECK_EQ(hw_stomp_edge_req_complete(req, req_len - 1, &exp), 0);
	// Exact full frame returns 1 with exact byte length.
	CHECK_EQ(hw_stomp_edge_req_complete(req, req_len, &exp), 1);
	CHECK_EQ(exp, req_len);
	// Bad version byte returns -1.
	req[16] ^= 0x05u;
	CHECK_EQ(hw_stomp_edge_req_complete(req, req_len, &exp), -1);
}

typedef struct mock_acc {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	char buf[256];
	size_t len;
	int done;
	int rc;
} mock_acc;

static int acc_emit(void *ud, const uint8_t *chunk, size_t len, int is_final) {
	(void)is_final;
	mock_acc *a = (mock_acc *)ud;
	pthread_mutex_lock(&a->mu);
	if (a->len + len < sizeof(a->buf)) {
		memcpy(a->buf + a->len, chunk, len);
		a->len += len;
		a->buf[a->len] = '\0';
	}
	pthread_mutex_unlock(&a->mu);
	return 0;
}

static void acc_done(void *ud, int rc, const char *err) {
	(void)err;
	mock_acc *a = (mock_acc *)ud;
	pthread_mutex_lock(&a->mu);
	a->rc = rc;
	a->done = 1;
	pthread_cond_signal(&a->cv);
	pthread_mutex_unlock(&a->mu);
}

static int compile_mock_so(const char *so_path, const char *tag) {
	char c_path[256];
	snprintf(c_path, sizeof(c_path), "%s.c", so_path);
	FILE *f = fopen(c_path, "w");
	if (!f) return -1;
	fprintf(f,
	        "#include <stddef.h>\n"
	        "#include <stdint.h>\n"
	        "#include <string.h>\n"
	        "#include <stdlib.h>\n"
	        "typedef int (*emit_fn)(void*, const uint8_t*, size_t, int);\n"
	        "typedef struct { uint32_t v; void *ctx; int (*eg)(void*, const char*);"
	        "  int (*rg)(void*, const char*, char**, size_t*);"
	        "  int (*rs)(void*, const char*, const void*, size_t, uint64_t);"
	        "  void (*fb)(void*); void (*lg)(void*, int, const char*); } host_t;\n"
	        "typedef struct { uint32_t v;"
	        "  void *(*init)(const host_t*, const char*, char*, size_t);"
	        "  int (*bp)(void*, const uint8_t*, size_t, const char*, emit_fn, void*, char*, size_t);"
	        "  void (*destroy)(void*); } mod_t;\n"
	        "static void *m_init(const host_t *h, const char *cfg, char *e, size_t ec) {\n"
	        "  (void)cfg; (void)e; (void)ec;\n"
	        "  if (h->eg(h->ctx, \"127.0.0.1\") != 0) return NULL;\n"
	        "  if (h->eg(h->ctx, \"172.16.5.65\") != 0) return NULL;\n"
	        "  if (h->eg(h->ctx, \"169.254.169.254\") != 0) return NULL;\n"
	        "  if (h->eg(h->ctx, \"1.1.1.1\") != 1) return NULL;\n"
	        "  int *s = malloc(sizeof(int)); *s = 7; return s;\n"
	        "}\n"
	        "static int m_bp(void *st, const uint8_t *rb, size_t rl, const char *ip, emit_fn em, void *ud, char *e, "
	        "size_t ec) {\n"
	        "  (void)st; (void)rb; (void)rl; (void)ip; (void)e; (void)ec;\n"
	        "  const char *msg = \"%s\";\n"
	        "  return em(ud, (const uint8_t*)msg, strlen(msg), 1);\n"
	        "}\n"
	        "static void m_destroy(void *st) { free(st); }\n"
	        "static const mod_t M = { 1U, m_init, m_bp, m_destroy };\n"
	        "const mod_t *hw_stomp_edge_v1_entry(void) { return &M; }\n",
	        tag);
	fclose(f);
	char cmd[640];
	snprintf(cmd, sizeof(cmd), "cc -shared -fPIC -O2 -o %s %s", so_path, c_path);
	int rc = system(cmd);
	(void)unlink(c_path);
	return rc == 0 ? 0 : -1;
}

static void test_atomic_hmr_async_and_http_bridge(void) {
	char so_path[256];
	snprintf(so_path, sizeof(so_path), "/tmp/test_stomp_edge_%ld.so", (long)getpid());
	CHECK_EQ(compile_mock_so(so_path, "BUNDLE_V1"), 0);

	hw_stomp_edge_mgr *mgr = hw_stomp_edge_new(NULL, 2);
	CHECK(mgr != NULL, "mgr created");
	hw_stomp_edge_set_global(mgr);

	char err[256] = "";
	CHECK_EQ(hw_stomp_edge_load(mgr, so_path, "{}", err, sizeof(err)), 0);
	CHECK_EQ(hw_stomp_edge_is_loaded(mgr), 1);
	CHECK_EQ(hw_stomp_edge_generation(mgr), 1ULL);

	uint8_t req[512];
	size_t req_len = 0;
	build_masked_pb_req(req, &req_len, "https://www.google.com/", "GET", 0xCAFEBABEULL);

	// 1. Sync call hits V1.
	mock_acc a1;
	memset(&a1, 0, sizeof(a1));
	pthread_mutex_init(&a1.mu, NULL);
	pthread_cond_init(&a1.cv, NULL);
	CHECK_EQ(hw_stomp_edge_bundle_sync(mgr, req, req_len, "203.0.113.5", acc_emit, &a1, err, sizeof(err)), 0);
	CHECK(strcmp(a1.buf, "BUNDLE_V1") == 0, "v1 response");

	// 2. Overwrite .so on disk with V2 and atomically hot-reload!
	CHECK_EQ(compile_mock_so(so_path, "BUNDLE_V2_HMR"), 0);
	CHECK_EQ(hw_stomp_edge_reload(mgr, err, sizeof(err)), 0);
	CHECK_EQ(hw_stomp_edge_generation(mgr), 2ULL);

	// 3. Async worker-pool offload hits V2.
	mock_acc a2;
	memset(&a2, 0, sizeof(a2));
	pthread_mutex_init(&a2.mu, NULL);
	pthread_cond_init(&a2.cv, NULL);
	CHECK_EQ(hw_stomp_edge_submit(mgr, req, req_len, "203.0.113.5", acc_emit, acc_done, &a2), 0);
	pthread_mutex_lock(&a2.mu);
	while (!a2.done) pthread_cond_wait(&a2.cv, &a2.mu);
	pthread_mutex_unlock(&a2.mu);
	CHECK_EQ(a2.rc, 0);
	CHECK(strcmp(a2.buf, "BUNDLE_V2_HMR") == 0, "v2 async response after HMR");

	// 4. Obscured HTTP POST /stomp/pb bridge via hw_app_stomp_v1().
	const hw_app_module *stomp = hw_app_stomp_v1();
	hw_app_host_ctx hctx;
	memset(&hctx, 0, sizeof(hctx));
	hctx.abi_version = HW_APP_ABI_VERSION;
	void *st = stomp->init(&hctx, err, sizeof(err));
	CHECK(st != NULL, "stomp app init");

	hw_app_http_req hreq;
	memset(&hreq, 0, sizeof(hreq));
	hreq.method = "POST";
	hreq.path = "/stomp/pb";
	hreq.client_ip = "203.0.113.5";
	hreq.body = req;
	hreq.body_len = req_len;
	hw_app_http_resp hresp;
	hw_app_http_resp_init(&hresp);
	CHECK_EQ(stomp->on_http(st, &hreq, &hresp), 1);
	CHECK_EQ(hresp.status, 200);
	CHECK_EQ(hresp.body_len, strlen("BUNDLE_V2_HMR"));
	CHECK(memcmp(hresp.body, "BUNDLE_V2_HMR", hresp.body_len) == 0, "HTTP POST /stomp/pb body");
	hw_app_http_resp_free(&hresp);

	// GET /stomp/pb returns 405.
	hreq.method = "GET";
	hw_app_http_resp_init(&hresp);
	CHECK_EQ(stomp->on_http(st, &hreq, &hresp), 1);
	CHECK_EQ(hresp.status, 405);
	hw_app_http_resp_free(&hresp);

	stomp->destroy(st);
	hw_stomp_edge_free(mgr);
	(void)unlink(so_path);
	pthread_cond_destroy(&a1.cv);
	pthread_mutex_destroy(&a1.mu);
	pthread_cond_destroy(&a2.cv);
	pthread_mutex_destroy(&a2.mu);
}

static int compile_ws_handoff_mock_so(const char *so_path) {
	char c_path[256];
	snprintf(c_path, sizeof(c_path), "%s.c", so_path);
	FILE *f = fopen(c_path, "w");
	if (!f) return -1;
	fprintf(f, "#define _GNU_SOURCE\n"
	           "#include <fcntl.h>\n"
	           "#include <pthread.h>\n"
	           "#include <stddef.h>\n"
	           "#include <stdint.h>\n"
	           "#include <stdlib.h>\n"
	           "#include <string.h>\n"
	           "#include <sys/socket.h>\n"
	           "#include <unistd.h>\n"
	           "typedef int (*emit_fn)(void*, const uint8_t*, size_t, int);\n"
	           "typedef struct { uint32_t v; void *ctx; int (*eg)(void*, const char*);"
	           "  int (*rg)(void*, const char*, char**, size_t*);"
	           "  int (*rs)(void*, const char*, const void*, size_t, uint64_t);"
	           "  void (*fb)(void*); void (*lg)(void*, int, const char*); } host_t;\n"
	           "typedef struct { uint32_t v;"
	           "  void *(*init)(const host_t*, const char*, char*, size_t);"
	           "  int (*bp)(void*, const uint8_t*, size_t, const char*, emit_fn, void*, char*, size_t);"
	           "  void (*destroy)(void*); } mod_t;\n"
	           "typedef struct { pthread_mutex_t mu; int claimed_a; int claimed_b; pthread_t th[4]; int nth; } st_t;\n"
	           "static void *echo_pump(void *arg) {\n"
	           "  int fd = *(int *)arg; free(arg);\n"
	           "  const char *hello = \"HELLO_FROM_STOMP_EDGE\";\n"
	           "  (void)send(fd, hello, strlen(hello), MSG_NOSIGNAL);\n"
	           "  uint8_t buf[256];\n"
	           "  for (;;) {\n"
	           "    ssize_t n = recv(fd, buf, sizeof(buf), 0);\n"
	           "    if (n <= 0) break;\n"
	           "    ssize_t off = 0;\n"
	           "    while (off < n) {\n"
	           "      ssize_t w = send(fd, buf + off, (size_t)(n - off), MSG_NOSIGNAL);\n"
	           "      if (w <= 0) goto out;\n"
	           "      off += w;\n"
	           "    }\n"
	           "  }\n"
	           "out:\n"
	           "  close(fd);\n"
	           "  return NULL;\n"
	           "}\n"
	           "static void *m_init(const host_t *h, const char *cfg, char *e, size_t ec) {\n"
	           "  (void)h; (void)cfg; (void)e; (void)ec;\n"
	           "  st_t *s = calloc(1, sizeof(*s));\n"
	           "  pthread_mutex_init(&s->mu, NULL);\n"
	           "  return s;\n"
	           "}\n"
	           "static int m_bp(void *st, const uint8_t *rb, size_t rl, const char *ip, emit_fn em, void *ud, char *e, "
	           "size_t ec) {\n"
	           "  (void)st; (void)rb; (void)rl; (void)ip; (void)em; (void)ud; (void)e; (void)ec;\n"
	           "  return 0;\n"
	           "}\n"
	           "static void m_destroy(void *st) {\n"
	           "  st_t *s = (st_t *)st;\n"
	           "  pthread_mutex_lock(&s->mu);\n"
	           "  int n = s->nth;\n"
	           "  pthread_mutex_unlock(&s->mu);\n"
	           "  for (int i = 0; i < n; i++) pthread_join(s->th[i], NULL);\n"
	           "  pthread_mutex_destroy(&s->mu);\n"
	           "  free(s);\n"
	           "}\n"
	           "int hw_stomp_edge_ws_take_v1(void *state, const char *token, int *out_fd) {\n"
	           "  st_t *s = (st_t *)state;\n"
	           "  if (!s || !token || !out_fd) return -1;\n"
	           "  int *flag = NULL;\n"
	           "  if (strcmp(token, \"0123456789abcdef0123456789abcdef\") == 0) flag = &s->claimed_a;\n"
	           "  else if (strcmp(token, \"fedcba9876543210fedcba9876543210\") == 0) flag = &s->claimed_b;\n"
	           "  else return -1;\n"
	           "  pthread_mutex_lock(&s->mu);\n"
	           "  if (*flag) { pthread_mutex_unlock(&s->mu); return -1; }\n"
	           "  *flag = 1;\n"
	           "  pthread_mutex_unlock(&s->mu);\n"
	           "  int sp[2];\n"
	           "  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sp) != 0) return -1;\n"
	           "  int fl = fcntl(sp[0], F_GETFL, 0);\n"
	           "  (void)fcntl(sp[0], F_SETFL, fl | O_NONBLOCK);\n"
	           "  int *pfd = malloc(sizeof(int));\n"
	           "  *pfd = sp[1];\n"
	           "  pthread_t th;\n"
	           "  if (pthread_create(&th, NULL, echo_pump, pfd) != 0) {\n"
	           "    free(pfd); close(sp[0]); close(sp[1]); return -1;\n"
	           "  }\n"
	           "  pthread_mutex_lock(&s->mu);\n"
	           "  if (s->nth < 4) s->th[s->nth++] = th;\n"
	           "  pthread_mutex_unlock(&s->mu);\n"
	           "  *out_fd = sp[0];\n"
	           "  return 0;\n"
	           "}\n"
	           "static const mod_t M = { 1U, m_init, m_bp, m_destroy };\n"
	           "const mod_t *hw_stomp_edge_v1_entry(void) { return &M; }\n");
	fclose(f);
	char cmd[640];
	snprintf(cmd, sizeof(cmd), "cc -shared -fPIC -O2 -pthread -o %s %s", so_path, c_path);
	int rc = system(cmd);
	(void)unlink(c_path);
	return rc == 0 ? 0 : -1;
}

static void test_ws_handoff_socketpair_and_wisp_stream(void) {
	char so_path[256];
	snprintf(so_path, sizeof(so_path), "/tmp/test_stomp_ws_handoff_%ld.so", (long)getpid());
	CHECK_EQ(compile_ws_handoff_mock_so(so_path), 0);

	hw_stomp_edge_mgr *mgr = hw_stomp_edge_new(NULL, 1);
	CHECK(mgr != NULL, "mgr created");
	hw_stomp_edge_set_global(mgr);

	char err[256] = "";
	CHECK_EQ(hw_stomp_edge_load(mgr, so_path, "{}", err, sizeof(err)), 0);

	// 1. Direct C API validation: bad token / wrong case rejected, valid token claimed once.
	int fd = -1;
	void *gen = NULL;
	CHECK_EQ(hw_stomp_edge_ws_take(mgr, "not-a-valid-token", &fd, &gen), -1);
	CHECK_EQ(hw_stomp_edge_ws_take(mgr, "0123456789ABCDEF0123456789ABCDEF", &fd, &gen), -1);
	CHECK_EQ(hw_stomp_edge_ws_take(mgr, "0123456789abcdef0123456789abcdef", &fd, &gen), 0);
	CHECK(fd >= 0 && gen != NULL, "claimed handoff fd + gen");
	// Single-use: second claim of same token fails.
	int fd2 = -1;
	void *gen2 = NULL;
	CHECK_EQ(hw_stomp_edge_ws_take(mgr, "0123456789abcdef0123456789abcdef", &fd2, &gen2), -1);
	close(fd);
	hw_stomp_edge_ws_release(gen);

	// 2. Full end-to-end Wisp CONNECT to <32-hex>.ws-handoff.stomp.internal:443.
	hw_server_config scfg;
	hw_server_config_defaults(&scfg);
	snprintf(scfg.host, sizeof(scfg.host), "127.0.0.1");
	scfg.port = 0;
	scfg.workers = 1;
	hw_server *srv = hw_server_new(&scfg);
	CHECK(srv != NULL, "hw_server_new");
	CHECK_EQ(hw_server_start(srv), 0);
	uint16_t port = hw_server_port(srv);
	CHECK(port != 0, "ephemeral port");

	hw_client_opts ccfg;
	hw_client_opts_defaults(&ccfg);
	ccfg.host = "127.0.0.1";
	ccfg.port = port;
	ccfg.v2 = 1;
	ccfg.stream_confirm = 1;
	hw_client *cli = hw_client_connect(&ccfg, err, sizeof(err));
	CHECK(cli != NULL, "hw_client_connect: %s", err);

	// Claim token B over Wisp stream.
	uint32_t sid = 0;
	CHECK_EQ(
	    hw_client_open(cli, HW_STREAM_TCP, "fedcba9876543210fedcba9876543210.ws-handoff.stomp.internal", 443, &sid), 0);

	// Expect stream-confirm CONTINUE, then initial greeting pushed by the mock stomp-edge pump.
	hw_client_event ev;
	int got_confirm = 0;
	char greet[64];
	size_t greet_len = 0;
	while (greet_len < strlen("HELLO_FROM_STOMP_EDGE")) {
		CHECK_EQ(hw_client_poll(cli, 2000, &ev), 1);
		if (ev.stream_id != sid) continue;
		if (ev.type == HW_CEV_CONTINUE) {
			got_confirm = 1;
			continue;
		}
		CHECK_EQ(ev.type, HW_CEV_DATA);
		if (greet_len + ev.len < sizeof(greet)) {
			memcpy(greet + greet_len, ev.data, ev.len);
			greet_len += ev.len;
		}
	}
	greet[greet_len] = '\0';
	CHECK_EQ(got_confirm, 1);
	CHECK(strcmp(greet, "HELLO_FROM_STOMP_EDGE") == 0, "greeting matches");

	// Send a framed payload and verify echo round-trip through the socketpair.
	const uint8_t frame[] = {0x01, 0x04, 0x00, 0x00, 0x00, 'P', 'I', 'N', 'G'};
	CHECK_EQ(hw_client_send(cli, sid, frame, sizeof(frame)), 0);
	uint8_t rx[64];
	size_t rx_len = 0;
	while (rx_len < sizeof(frame)) {
		CHECK_EQ(hw_client_poll(cli, 2000, &ev), 1);
		if (ev.stream_id != sid || ev.type == HW_CEV_CONTINUE) continue;
		CHECK_EQ(ev.type, HW_CEV_DATA);
		if (rx_len + ev.len <= sizeof(rx)) {
			memcpy(rx + rx_len, ev.data, ev.len);
			rx_len += ev.len;
		}
	}
	CHECK_EQ(rx_len, sizeof(frame));
	CHECK(memcmp(rx, frame, sizeof(frame)) == 0, "framed echo matches");

	CHECK_EQ(hw_client_close_stream(cli, sid, HW_CLOSE_VOLUNTARY), 0);

	// Reusing token B must fail closed with HW_CLOSE_UNREACHABLE (0x42).
	uint32_t bad_sid = 0;
	CHECK_EQ(
	    hw_client_open(cli, HW_STREAM_TCP, "fedcba9876543210fedcba9876543210.ws-handoff.stomp.internal", 443, &bad_sid),
	    0);
	for (;;) {
		CHECK_EQ(hw_client_poll(cli, 2000, &ev), 1);
		if (ev.stream_id != bad_sid) continue;
		CHECK_EQ(ev.type, HW_CEV_CLOSE);
		CHECK_EQ(ev.reason, HW_CLOSE_UNREACHABLE);
		break;
	}

	hw_client_free(cli);
	hw_server_stop(srv);
	hw_server_free(srv);
	hw_stomp_edge_free(mgr);
	(void)unlink(so_path);
}

static int compile_multi_handoff_mock_so(const char *so_path) {
	char c_path[256];
	snprintf(c_path, sizeof(c_path), "%s.c", so_path);
	FILE *f = fopen(c_path, "w");
	if (!f) return -1;
	fprintf(
	    f,
	    "#define _GNU_SOURCE\n"
	    "#include <fcntl.h>\n"
	    "#include <pthread.h>\n"
	    "#include <stddef.h>\n"
	    "#include <stdint.h>\n"
	    "#include <stdio.h>\n"
	    "#include <stdlib.h>\n"
	    "#include <string.h>\n"
	    "#include <sys/socket.h>\n"
	    "#include <unistd.h>\n"
	    "typedef int (*emit_fn)(void*, const uint8_t*, size_t, int);\n"
	    "typedef struct { uint32_t v; void *ctx; int (*eg)(void*, const char*);"
	    "  int (*rg)(void*, const char*, char**, size_t*);"
	    "  int (*rs)(void*, const char*, const void*, size_t, uint64_t);"
	    "  void (*fb)(void*); void (*lg)(void*, int, const char*); } host_t;\n"
	    "typedef struct { uint32_t v;"
	    "  void *(*init)(const host_t*, const char*, char*, size_t);"
	    "  int (*bp)(void*, const uint8_t*, size_t, const char*, emit_fn, void*, char*, size_t);"
	    "  void (*destroy)(void*); } mod_t;\n"
	    "static void *dgram_echo(void *arg) {\n"
	    "  int fd = *(int *)arg; free(arg);\n"
	    "  uint8_t buf[256];\n"
	    "  ssize_t n = recv(fd, buf, sizeof(buf), 0);\n"
	    "  if (n > 0) (void)send(fd, buf, (size_t)n, MSG_NOSIGNAL);\n"
	    "  close(fd);\n"
	    "  return NULL;\n"
	    "}\n"
	    "static void *m_init(const host_t *h, const char *cfg, char *e, size_t ec) {\n"
	    "  (void)h; (void)cfg; (void)e; (void)ec;\n"
	    "  return calloc(1, 8);\n"
	    "}\n"
	    "static int m_bp(void *st, const uint8_t *rb, size_t rl, const char *ip, emit_fn em, void *ud, char *e, "
	    "size_t ec) {\n"
	    "  (void)st; (void)rb; (void)rl; (void)ip; (void)em; (void)ud; (void)e; (void)ec;\n"
	    "  return 0;\n"
	    "}\n"
	    "static pthread_t g_th;\n"
	    "static int g_has_th = 0;\n"
	    "static void m_destroy(void *st) {\n"
	    "  if (g_has_th) { pthread_join(g_th, NULL); g_has_th = 0; }\n"
	    "  free(st);\n"
	    "}\n"
	    "int hw_stomp_edge_handoff_take_v1(void *state, uint32_t kind, const char *token, const char *range_hdr,\n"
	    "                                  int *out_fd, uint32_t *out_flags, char *meta, size_t meta_cap) {\n"
	    "  (void)state;\n"
	    "  if (strcmp(token, \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\") != 0) return -1;\n"
	    "  if (kind == 3U) {\n" // WEBRTC DGRAM
	    "    int sp[2];\n"
	    "    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, sp) != 0) return -1;\n"
	    "    int fl = fcntl(sp[0], F_GETFL, 0); (void)fcntl(sp[0], F_SETFL, fl | O_NONBLOCK);\n"
	    "    int *pfd = malloc(sizeof(int)); *pfd = sp[1];\n"
	    "    if (pthread_create(&g_th, NULL, dgram_echo, pfd) != 0) { free(pfd); close(sp[0]); close(sp[1]); return -1; }\n"
	    "    g_has_th = 1;\n"
	    "    *out_fd = sp[0]; if (out_flags) *out_flags = 1U; return 0;\n"
	    "  }\n"
	    "  int sp[2];\n"
	    "  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sp) != 0) return -1;\n"
	    "  int fl = fcntl(sp[0], F_GETFL, 0); (void)fcntl(sp[0], F_SETFL, fl | O_NONBLOCK);\n"
	    "  if (kind == 2U) {\n" // MEDIA
	    "    if (range_hdr && strcmp(range_hdr, \"bytes=0-3\") == 0) {\n"
	    "      (void)send(sp[1], \"ftyp\", 4, MSG_NOSIGNAL);\n"
	    "      if (out_flags) *out_flags = 4U;\n"
	    "      if (meta && meta_cap) snprintf(meta, meta_cap, "
	    "\"{\\\"content_type\\\":\\\"video/mp4\\\",\\\"content_range\\\":\\\"bytes 0-3/16\\\"}\");\n"
	    "    } else {\n"
	    "      (void)send(sp[1], \"0123456789abcdef\", 16, MSG_NOSIGNAL);\n"
	    "      if (meta && meta_cap) snprintf(meta, meta_cap, \"{\\\"content_type\\\":\\\"video/mp4\\\"}\");\n"
	    "    }\n"
	    "  } else if (kind == 4U) {\n" // WASM
	    "    const uint8_t wasm_hdr[8] = {0x00, 'a', 's', 'm', 0x01, 0x00, 0x00, 0x00};\n"
	    "    (void)send(sp[1], wasm_hdr, 8, MSG_NOSIGNAL);\n"
	    "  } else if (kind == 5U) {\n" // SNAPSHOT
	    "    (void)send(sp[1], \"V8SNAP01\", 8, MSG_NOSIGNAL);\n"
	    "  } else if (kind == 6U) {\n" // WORKER
	    "    const char *js = \"self.onmessage=e=>postMessage(e.data);\";\n"
	    "    (void)send(sp[1], js, strlen(js), MSG_NOSIGNAL);\n"
	    "  } else { close(sp[0]); close(sp[1]); return -1; }\n"
	    "  close(sp[1]);\n"
	    "  *out_fd = sp[0];\n"
	    "  return 0;\n"
	    "}\n"
	    "static const mod_t M = { 1U, m_init, m_bp, m_destroy };\n"
	    "const mod_t *hw_stomp_edge_v1_entry(void) { return &M; }\n");
	fclose(f);
	char cmd[640];
	snprintf(cmd, sizeof(cmd), "cc -shared -fPIC -O2 -pthread -o %s %s", so_path, c_path);
	int rc = system(cmd);
	(void)unlink(c_path);
	return rc == 0 ? 0 : -1;
}

static void test_multi_channel_handoffs(void) {
	char so_path[256];
	snprintf(so_path, sizeof(so_path), "/tmp/test_stomp_multi_handoff_%ld.so", (long)getpid());
	CHECK_EQ(compile_multi_handoff_mock_so(so_path), 0);

	hw_stomp_edge_mgr *mgr = hw_stomp_edge_new(NULL, 1);
	CHECK(mgr != NULL, "mgr created");
	hw_stomp_edge_set_global(mgr);
	char err[256] = "";
	CHECK_EQ(hw_stomp_edge_load(mgr, so_path, "{}", err, sizeof(err)), 0);

	// 1. HTTP 206 Partial Content for media, plus wasm/snap/worker pull endpoints.
	const hw_app_module *stomp = hw_app_stomp_v1();
	hw_app_host_ctx hctx;
	memset(&hctx, 0, sizeof(hctx));
	hctx.abi_version = HW_APP_ABI_VERSION;
	void *st = stomp->init(&hctx, err, sizeof(err));
	CHECK(st != NULL, "stomp init");

	hw_app_header rhdr = {.name = "Range", .value = "bytes=0-3"};
	hw_app_http_req hreq;
	memset(&hreq, 0, sizeof(hreq));
	hreq.method = "GET";
	hreq.path = "/stomp/handoff/media/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	hreq.headers = &rhdr;
	hreq.header_count = 1;
	hw_app_http_resp hresp;
	hw_app_http_resp_init(&hresp);
	CHECK_EQ(stomp->on_http(st, &hreq, &hresp), 1);
	CHECK_EQ(hresp.status, 206);
	CHECK(strcmp(hresp.content_type, "video/mp4") == 0, "media content_type");
	CHECK_EQ(hresp.body_len, 4U);
	CHECK(memcmp(hresp.body, "ftyp", 4) == 0, "media 206 body");
	hw_app_http_resp_free(&hresp);

	// WASM over /_ho/wasm/<token>
	memset(&hreq, 0, sizeof(hreq));
	hreq.method = "GET";
	hreq.path = "/_ho/wasm/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	hw_app_http_resp_init(&hresp);
	CHECK_EQ(stomp->on_http(st, &hreq, &hresp), 1);
	CHECK_EQ(hresp.status, 200);
	CHECK(strcmp(hresp.content_type, "application/wasm") == 0, "wasm content_type");
	CHECK_EQ(hresp.body_len, 8U);
	CHECK(memcmp(hresp.body, "\0asm\x01\0\0\0", 8) == 0, "wasm magic");
	hw_app_http_resp_free(&hresp);

	// Worker over /_ho/worker/<token>
	hreq.path = "/_ho/worker/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	hw_app_http_resp_init(&hresp);
	CHECK_EQ(stomp->on_http(st, &hreq, &hresp), 1);
	CHECK_EQ(hresp.status, 200);
	CHECK(strcmp(hresp.content_type, "application/javascript; charset=utf-8") == 0, "worker content_type");
	CHECK(hresp.body_len > 10, "worker js body");
	hw_app_http_resp_free(&hresp);

	// Snapshot over /_ho/snap/<token>
	hreq.path = "/_ho/snap/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	hw_app_http_resp_init(&hresp);
	CHECK_EQ(stomp->on_http(st, &hreq, &hresp), 1);
	CHECK_EQ(hresp.status, 200);
	CHECK_EQ(hresp.body_len, 8U);
	CHECK(memcmp(hresp.body, "V8SNAP01", 8) == 0, "snapshot body");
	hw_app_http_resp_free(&hresp);

	// 2. Wisp UDP datagram handoff for WebRTC (<token>.rtc-handoff.stomp.internal).
	hw_server_config scfg;
	hw_server_config_defaults(&scfg);
	snprintf(scfg.host, sizeof(scfg.host), "127.0.0.1");
	scfg.port = 0;
	scfg.workers = 1;
	scfg.allow_udp = 1;
	hw_server *srv = hw_server_new(&scfg);
	CHECK(srv != NULL, "hw_server_new");
	CHECK_EQ(hw_server_start(srv), 0);

	hw_client_opts ccfg;
	hw_client_opts_defaults(&ccfg);
	ccfg.host = "127.0.0.1";
	ccfg.port = hw_server_port(srv);
	ccfg.v2 = 1;
	hw_client *cli = hw_client_connect(&ccfg, err, sizeof(err));
	CHECK(cli != NULL, "hw_client_connect: %s", err);

	uint32_t rtc_sid = 0;
	CHECK_EQ(hw_client_open(cli, HW_STREAM_UDP, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.rtc-handoff.stomp.internal", 443,
	                        &rtc_sid),
	         0);
	const uint8_t dgram[] = {0x00, 0x01, 0x00, 0x00, 'S', 'T', 'U', 'N'};
	CHECK_EQ(hw_client_send(cli, rtc_sid, dgram, sizeof(dgram)), 0);
	hw_client_event ev;
	CHECK_EQ(hw_client_poll(cli, 2000, &ev), 1);
	CHECK_EQ(ev.stream_id, rtc_sid);
	CHECK_EQ(ev.type, HW_CEV_DATA);
	CHECK_EQ(ev.len, sizeof(dgram));
	CHECK(memcmp(ev.data, dgram, sizeof(dgram)) == 0, "rtc udp datagram echo");

	hw_client_free(cli);
	hw_server_stop(srv);
	hw_server_free(srv);
	stomp->destroy(st);
	hw_stomp_edge_free(mgr);
	(void)unlink(so_path);
}

int main(void) {
	RUN(test_wisp_ext_0xe7_codec);
	RUN(test_pb_wire_request_framing);
	RUN(test_atomic_hmr_async_and_http_bridge);
	RUN(test_ws_handoff_socketpair_and_wisp_stream);
	RUN(test_multi_channel_handoffs);
	return 0;
}
