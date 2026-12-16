/*
 * Unit & HMR tests for Wisp 0xE7 Page Bundle, hw_stomp_edge_v1 C-ABI, atomic .so HMR,
 * SSRF egress_check_addr, async worker-pool offload, and HTTP POST /stomp/pb bridge.
 */
#include "holywisp/app.h"
#include "holywisp/stomp_edge.h"
#include "holywisp/wisp.h"

#include "server/stomp_edge.h"
#include "test.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

int main(void) {
	RUN(test_wisp_ext_0xe7_codec);
	RUN(test_pb_wire_request_framing);
	RUN(test_atomic_hmr_async_and_http_bridge);
	return 0;
}
