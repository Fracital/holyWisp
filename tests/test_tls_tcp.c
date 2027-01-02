/*
 * tests/test_tls_tcp.c - unit tests for server/tls_tcp.h (OpenSSL 3.5 non-blocking TLS 1.2/1.3
 * listener + dynamic SNI + client TLS) and server/stream_sni.h (ClientHello SNI parser + epoll
 * TCP SNI passthrough splitter).
 */
#if !defined(_GNU_SOURCE) && defined(__linux__)
#define _GNU_SOURCE
#endif

#include "holywisp/hw.h"
#include "holywisp/server.h"

#include "server/stream_sni.h"
#include "server/tls_tcp.h"
#include "test.h"

#include <errno.h>
#include <fcntl.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// ---- Helper: build a synthetic TLS ClientHello record ----------------------------------------

static size_t build_client_hello(uint8_t *out, size_t cap, const char *sni, int add_dummy_exts) {
	uint8_t body[1024];
	size_t p = 0;

	// client_version: TLS 1.2 (0x0303)
	body[p++] = 0x03;
	body[p++] = 0x03;
	// random (32 bytes)
	memset(body + p, 0x42, 32);
	p += 32;
	// session_id (0 bytes)
	body[p++] = 0x00;
	// cipher_suites: 2 suites (4 bytes)
	body[p++] = 0x00;
	body[p++] = 0x04;
	body[p++] = 0x13;
	body[p++] = 0x01; // TLS_AES_128_GCM_SHA256
	body[p++] = 0x13;
	body[p++] = 0x02; // TLS_AES_256_GCM_SHA384
	// compression_methods: 1 byte (null)
	body[p++] = 0x01;
	body[p++] = 0x00;

	if (sni || add_dummy_exts) {
		size_t ext_len_pos = p;
		p += 2; // reserve extensions length
		size_t ext_start = p;

		if (add_dummy_exts) {
			// supported_versions (0x002b): 3 bytes -> [0x02, 0x03, 0x04]
			body[p++] = 0x00;
			body[p++] = 0x2b;
			body[p++] = 0x00;
			body[p++] = 0x03;
			body[p++] = 0x02;
			body[p++] = 0x03;
			body[p++] = 0x04;

			// ALPN (0x0010): "http/1.1"
			body[p++] = 0x00;
			body[p++] = 0x10;
			body[p++] = 0x00;
			body[p++] = 0x0b;
			body[p++] = 0x00;
			body[p++] = 0x09;
			body[p++] = 0x08;
			memcpy(body + p, "http/1.1", 8);
			p += 8;
		}

		if (sni) {
			size_t slen = strlen(sni);
			uint16_t list_len = (uint16_t)(3 + slen);
			uint16_t ext_len = (uint16_t)(2 + list_len);
			body[p++] = 0x00;
			body[p++] = 0x00; // server_name
			body[p++] = (uint8_t)(ext_len >> 8);
			body[p++] = (uint8_t)(ext_len & 0xff);
			body[p++] = (uint8_t)(list_len >> 8);
			body[p++] = (uint8_t)(list_len & 0xff);
			body[p++] = 0x00; // host_name
			body[p++] = (uint8_t)(slen >> 8);
			body[p++] = (uint8_t)(slen & 0xff);
			memcpy(body + p, sni, slen);
			p += slen;
		}

		uint16_t total_ext = (uint16_t)(p - ext_start);
		body[ext_len_pos] = (uint8_t)(total_ext >> 8);
		body[ext_len_pos + 1] = (uint8_t)(total_ext & 0xff);
	}

	size_t hs_total = 4 + p;
	size_t total = 5 + hs_total;
	CHECK(total <= cap, "client hello buffer too small");

	// TLS record header
	out[0] = 0x16;
	out[1] = 0x03;
	out[2] = 0x01;
	out[3] = (uint8_t)(hs_total >> 8);
	out[4] = (uint8_t)(hs_total & 0xff);
	// Handshake header
	out[5] = 0x01;
	out[6] = (uint8_t)((p >> 16) & 0xff);
	out[7] = (uint8_t)((p >> 8) & 0xff);
	out[8] = (uint8_t)(p & 0xff);
	memcpy(out + 9, body, p);
	return total;
}

// ---- Test 1: ClientHello SNI parser ----------------------------------------------------------

static void test_sni_parser_valid(void) {
	uint8_t pkt[1024];
	char sni[256];

	size_t n = build_client_hello(pkt, sizeof(pkt), "mcnode.abstracteducation.loan", 1);
	int rc = hw_stream_sni_parse_client_hello(pkt, n, sni, sizeof(sni));
	CHECK_EQ(rc, 1);
	CHECK_STR(sni, "mcnode.abstracteducation.loan");

	// Mixed case + trailing dot should be lowercased and stripped.
	n = build_client_hello(pkt, sizeof(pkt), "McNode.AbstractEducation.LOAN.", 0);
	rc = hw_stream_sni_parse_client_hello(pkt, n, sni, sizeof(sni));
	CHECK_EQ(rc, 1);
	CHECK_STR(sni, "mcnode.abstracteducation.loan");
}

static void test_sni_parser_missing_and_malformed(void) {
	uint8_t pkt[1024];
	char sni[256];

	// Valid ClientHello without any extensions.
	size_t n = build_client_hello(pkt, sizeof(pkt), NULL, 0);
	CHECK_EQ(hw_stream_sni_parse_client_hello(pkt, n, sni, sizeof(sni)), -1);

	// Valid ClientHello with extensions, but no SNI extension.
	n = build_client_hello(pkt, sizeof(pkt), NULL, 1);
	CHECK_EQ(hw_stream_sni_parse_client_hello(pkt, n, sni, sizeof(sni)), -1);

	// Plain HTTP traffic must be rejected immediately.
	const char *http = "GET / HTTP/1.1\r\nHost: example.com\r\n\r\n";
	CHECK_EQ(hw_stream_sni_parse_client_hello((const uint8_t *)http, strlen(http), sni, sizeof(sni)), -1);

	// Every truncated prefix of a valid ClientHello returns 0 (incomplete) with no OOB reads.
	n = build_client_hello(pkt, sizeof(pkt), "wisp.baby", 1);
	for (size_t cut = 0; cut < n; cut++) {
		int rc = hw_stream_sni_parse_client_hello(pkt, cut, sni, sizeof(sni));
		CHECK_EQ(rc, 0);
	}

	// Corrupt handshake length exceeding record length -> -1.
	uint8_t bad[1024];
	memcpy(bad, pkt, n);
	bad[6] = 0x01;
	bad[7] = 0x00;
	CHECK_EQ(hw_stream_sni_parse_client_hello(bad, n, sni, sizeof(sni)), -1);

	// Corrupt handshake type (ServerHello 0x02 instead of ClientHello 0x01) -> -1.
	memcpy(bad, pkt, n);
	bad[5] = 0x02;
	CHECK_EQ(hw_stream_sni_parse_client_hello(bad, n, sni, sizeof(sni)), -1);

	// Corrupt tiny buffer capacity for SNI output -> -1.
	char tiny[4];
	CHECK_EQ(hw_stream_sni_parse_client_hello(pkt, n, tiny, sizeof(tiny)), -1);
}

// ---- Test 2: Non-blocking TLS 1.3 loopback handshake + I/O -----------------------------------

static void set_nonblock_fd(int fd) {
	int flags = fcntl(fd, F_GETFL, 0);
	CHECK(flags >= 0, "F_GETFL failed");
	CHECK(fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0, "F_SETFL O_NONBLOCK failed");
}

static void drive_handshake(hw_tls_tcp_conn *srv, hw_tls_tcp_conn *cli) {
	int s_done = 0;
	int c_done = 0;
	for (int iter = 0; iter < 500 && (!s_done || !c_done); iter++) {
		if (!c_done) {
			int rc = hw_tls_tcp_handshake(cli);
			CHECK(rc >= 0, "client handshake failed at iter %d", iter);
			if (rc == 1) c_done = 1;
		}
		if (!s_done) {
			int rc = hw_tls_tcp_handshake(srv);
			CHECK(rc >= 0, "server handshake failed at iter %d", iter);
			if (rc == 1) s_done = 1;
		}
		if (!s_done || !c_done) usleep(1000);
	}
	CHECK_EQ(s_done, 1);
	CHECK_EQ(c_done, 1);
}

static void test_tls_tcp_loopback_handshake(void) {
	// Default client_verify=1 must reject a self-signed fallback certificate.
	hw_tls_tcp_ctx *strict_ctx = hw_tls_tcp_ctx_new(NULL);
	CHECK(strict_ctx != NULL, "hw_tls_tcp_ctx_new(NULL) failed");
	int sfds[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sfds) == 0, "socketpair failed");
	set_nonblock_fd(sfds[0]);
	set_nonblock_fd(sfds[1]);
	hw_tls_tcp_conn *ssrv = hw_tls_tcp_conn_new(strict_ctx, sfds[0]);
	hw_tls_tcp_conn *scli = hw_tls_tcp_client_connect(strict_ctx, sfds[1], "example.test");
	CHECK(ssrv != NULL && scli != NULL, "strict conn creation failed");
	int scli_failed = 0;
	for (int iter = 0; iter < 500; iter++) {
		int crc = hw_tls_tcp_handshake(scli);
		if (crc < 0) {
			scli_failed = 1;
			break;
		}
		(void)hw_tls_tcp_handshake(ssrv);
		if (crc == 1) break;
		usleep(1000);
	}
	CHECK_EQ(scli_failed, 1);
	hw_tls_tcp_free(ssrv);
	hw_tls_tcp_free(scli);
	close(sfds[0]);
	close(sfds[1]);
	hw_tls_tcp_ctx_free(strict_ctx);

	hw_tls_tcp_config cfg;
	hw_tls_tcp_config_defaults(&cfg);
	CHECK_EQ(cfg.client_verify, 1);
	cfg.client_verify = 0; // self-signed loopback test
	hw_tls_tcp_ctx *ctx = hw_tls_tcp_ctx_new(&cfg);
	CHECK(ctx != NULL, "hw_tls_tcp_ctx_new(&cfg) failed");

	int fds[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0, "socketpair failed");
	set_nonblock_fd(fds[0]);
	set_nonblock_fd(fds[1]);

	hw_tls_tcp_conn *srv = hw_tls_tcp_conn_new(ctx, fds[0]);
	hw_tls_tcp_conn *cli = hw_tls_tcp_client_connect(ctx, fds[1], "example.test");
	CHECK(srv != NULL && cli != NULL, "conn creation failed");

	drive_handshake(srv, cli);
	CHECK_EQ(hw_tls_tcp_is_native(srv), 1);
	CHECK_EQ(hw_tls_tcp_is_handshake_done(srv), 1);
	CHECK_EQ(hw_tls_tcp_is_handshake_done(cli), 1);
	CHECK(hw_tls_tcp_sni(srv) != NULL, "server SNI should be captured");
	CHECK_STR(hw_tls_tcp_sni(srv), "example.test");

	// Client -> Server 64 KiB round-trip to exercise non-blocking writes/reads.
	const size_t total = 65536;
	uint8_t *send_buf = malloc(total);
	uint8_t *recv_buf = malloc(total);
	CHECK(send_buf != NULL && recv_buf != NULL, "malloc failed");
	for (size_t i = 0; i < total; i++) send_buf[i] = (uint8_t)((i * 31u + 7u) & 0xffu);

	size_t written = 0;
	size_t got = 0;
	for (int iter = 0; iter < 5000 && (written < total || got < total); iter++) {
		if (written < total) {
			ssize_t wn = hw_tls_tcp_write(cli, send_buf + written, total - written);
			if (wn > 0) {
				written += (size_t)wn;
			} else {
				CHECK(errno == EAGAIN, "unexpected write errno %d", errno);
			}
		}
		if (got < total) {
			ssize_t rn = hw_tls_tcp_read(srv, recv_buf + got, total - got);
			if (rn > 0) {
				got += (size_t)rn;
			} else {
				CHECK(rn < 0 && errno == EAGAIN, "unexpected read rc=%zd errno=%d", rn, errno);
			}
		}
	}
	CHECK_EQ(written, total);
	CHECK_EQ(got, total);
	CHECK(memcmp(send_buf, recv_buf, total) == 0, "client->server payload mismatch");

	// Server -> Client reply.
	const char *reply = "hello from holywisp tls_tcp";
	size_t rlen = strlen(reply);
	ssize_t wn = hw_tls_tcp_write(srv, reply, rlen);
	CHECK_EQ((size_t)wn, rlen);

	char rbuf[64];
	memset(rbuf, 0, sizeof(rbuf));
	ssize_t rn = hw_tls_tcp_read(cli, rbuf, sizeof(rbuf) - 1);
	CHECK_EQ((size_t)rn, rlen);
	CHECK_STR(rbuf, reply);

	free(send_buf);
	free(recv_buf);
	hw_tls_tcp_free(srv);
	hw_tls_tcp_free(cli);
	close(fds[0]);
	close(fds[1]);
	hw_tls_tcp_ctx_free(ctx);
}

// ---- Test 3: Dynamic per-SNI cert switching + invalidation -----------------------------------

static void make_pem_selfsigned(const char *cn, char *cert_out, size_t cert_cap, char *key_out, size_t key_cap) {
	EVP_PKEY *pkey = EVP_EC_gen("P-256");
	CHECK(pkey != NULL, "EVP_EC_gen failed");
	X509 *x = X509_new();
	CHECK(x != NULL, "X509_new failed");
	CHECK(X509_set_version(x, 2) == 1, "version");
	CHECK(ASN1_INTEGER_set(X509_get_serialNumber(x), 42) == 1, "serial");
	CHECK(X509_gmtime_adj(X509_getm_notBefore(x), -3600) != NULL, "notBefore");
	CHECK(X509_gmtime_adj(X509_getm_notAfter(x), 86400) != NULL, "notAfter");
	CHECK(X509_set_pubkey(x, pkey) == 1, "pubkey");
	X509_NAME *name = X509_NAME_new();
	CHECK(name != NULL, "X509_NAME_new");
	CHECK(X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)cn, -1, -1, 0) == 1, "CN");
	CHECK(X509_set_subject_name(x, name) == 1, "subject");
	CHECK(X509_set_issuer_name(x, name) == 1, "issuer");
	X509_NAME_free(name);
	CHECK(X509_sign(x, pkey, EVP_sha256()) > 0, "sign");

	BIO *cbio = BIO_new(BIO_s_mem());
	BIO *kbio = BIO_new(BIO_s_mem());
	CHECK(PEM_write_bio_X509(cbio, x) == 1, "write cert pem");
	CHECK(PEM_write_bio_PrivateKey(kbio, pkey, NULL, NULL, 0, NULL, NULL) == 1, "write key pem");

	char *cdata = NULL;
	long clen = BIO_get_mem_data(cbio, &cdata);
	CHECK(clen > 0 && (size_t)clen < cert_cap, "cert pem len");
	memcpy(cert_out, cdata, (size_t)clen);
	cert_out[clen] = '\0';

	char *kdata = NULL;
	long klen = BIO_get_mem_data(kbio, &kdata);
	CHECK(klen > 0 && (size_t)klen < key_cap, "key pem len");
	memcpy(key_out, kdata, (size_t)klen);
	key_out[klen] = '\0';

	BIO_free(cbio);
	BIO_free(kbio);
	X509_free(x);
	EVP_PKEY_free(pkey);
}

static void test_tls_tcp_dynamic_sni_switch(void) {
	hw_tls_tcp_config cfg;
	hw_tls_tcp_config_defaults(&cfg);
	cfg.client_verify = 0; // self-signed loopback test
	hw_tls_tcp_ctx *ctx = hw_tls_tcp_ctx_new(&cfg);
	CHECK(ctx != NULL, "ctx_new failed");

	char cert_pem[4096];
	char key_pem[4096];
	make_pem_selfsigned("wisp.baby", cert_pem, sizeof(cert_pem), key_pem, sizeof(key_pem));
	CHECK_EQ(hw_tls_tcp_ctx_add_sni_pem(ctx, "wisp.baby", cert_pem, strlen(cert_pem), key_pem, strlen(key_pem)), 0);

	int fds[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0, "socketpair");
	set_nonblock_fd(fds[0]);
	set_nonblock_fd(fds[1]);

	hw_tls_tcp_conn *srv = hw_tls_tcp_conn_new(ctx, fds[0]);
	hw_tls_tcp_conn *cli = hw_tls_tcp_client_connect(ctx, fds[1], "wisp.baby");
	drive_handshake(srv, cli);
	CHECK_EQ(hw_tls_tcp_is_native(srv), 1);
	CHECK_STR(hw_tls_tcp_sni(srv), "wisp.baby");

	hw_tls_tcp_free(srv);
	hw_tls_tcp_free(cli);
	close(fds[0]);
	close(fds[1]);

	// Invalidate and confirm fallback still completes handshake cleanly.
	hw_tls_tcp_ctx_invalidate_sni(ctx, "wisp.baby");
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0, "socketpair 2");
	set_nonblock_fd(fds[0]);
	set_nonblock_fd(fds[1]);

	srv = hw_tls_tcp_conn_new(ctx, fds[0]);
	cli = hw_tls_tcp_client_connect(ctx, fds[1], "wisp.baby");
	drive_handshake(srv, cli);
	CHECK_STR(hw_tls_tcp_sni(srv), "wisp.baby");

	hw_tls_tcp_free(srv);
	hw_tls_tcp_free(cli);
	close(fds[0]);
	close(fds[1]);
	hw_tls_tcp_ctx_free(ctx);
}

static void write_text_file(const char *path, const char *data) {
	FILE *f = fopen(path, "w");
	CHECK(f != NULL, "fopen %s failed", path);
	size_t n = strlen(data);
	CHECK_EQ(fwrite(data, 1, n, f), n);
	int rc = fclose(f);
	CHECK_EQ(rc, 0);
}

static void test_tls_tcp_add_sni_cert_file(void) {
	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hw-sni-file");
	CHECK(mkdtemp(dir_tmpl) != NULL, "mkdtemp");

	char def_cert[256], def_key[256], sni_cert[256], sni_key[256];
	snprintf(def_cert, sizeof(def_cert), "%s/default.crt", dir_tmpl);
	snprintf(def_key, sizeof(def_key), "%s/default.key", dir_tmpl);
	snprintf(sni_cert, sizeof(sni_cert), "%s/wispbaby.crt", dir_tmpl);
	snprintf(sni_key, sizeof(sni_key), "%s/wispbaby.key", dir_tmpl);

	char cert_pem[4096], key_pem[4096];
	make_pem_selfsigned("default.example.test", cert_pem, sizeof(cert_pem), key_pem, sizeof(key_pem));
	write_text_file(def_cert, cert_pem);
	write_text_file(def_key, key_pem);

	make_pem_selfsigned("wispbaby.fracit.al", cert_pem, sizeof(cert_pem), key_pem, sizeof(key_pem));
	write_text_file(sni_cert, cert_pem);
	write_text_file(sni_key, key_pem);

	hw_tls_tcp_config cfg;
	hw_tls_tcp_config_defaults(&cfg);
	cfg.cert_file = def_cert;
	cfg.key_file = def_key;
	cfg.redis = NULL;
	cfg.cert_cache = NULL;
	cfg.acme = NULL;
	cfg.client_verify = 0;

	hw_tls_tcp_ctx *ctx = hw_tls_tcp_ctx_new(&cfg);
	CHECK(ctx != NULL, "ctx_new failed");

	// Error cases: missing file, mismatched key, invalid SNI.
	CHECK_EQ(hw_tls_tcp_ctx_add_sni_cert_file(ctx, "wispbaby.fracit.al", "/nonexistent/cert.pem", sni_key), -1);
	CHECK_EQ(hw_tls_tcp_ctx_add_sni_cert_file(ctx, "wispbaby.fracit.al", sni_cert, def_key), -1);
	CHECK_EQ(hw_tls_tcp_ctx_add_sni_cert_file(ctx, "*.fracit.al", sni_cert, sni_key), -1);

	// Register static SNI cert with redis=NULL, cert_cache=NULL, acme=NULL.
	CHECK_EQ(hw_tls_tcp_ctx_add_sni_cert_file(ctx, "WispBaby.Fracit.Al.", sni_cert, sni_key), 0);

	// Helper check via OpenSSL client so we can inspect the exact peer certificate CN.
	const char *cases[2][2] = {
	    {"wispbaby.fracit.al", "wispbaby.fracit.al"},
	    {"other.example.test", "default.example.test"},
	};
	for (int ci = 0; ci < 2; ci++) {
		int fds[2];
		CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0, "socketpair");
		set_nonblock_fd(fds[0]);
		set_nonblock_fd(fds[1]);

		hw_tls_tcp_conn *srv = hw_tls_tcp_conn_new(ctx, fds[0]);
		SSL_CTX *cctx = SSL_CTX_new(TLS_client_method());
		CHECK(cctx != NULL, "SSL_CTX_new");
		SSL_CTX_set_verify(cctx, SSL_VERIFY_NONE, NULL);
		SSL *cli = SSL_new(cctx);
		CHECK(cli != NULL, "SSL_new");
		CHECK(SSL_set_fd(cli, fds[1]) == 1, "SSL_set_fd");
		CHECK(SSL_set_tlsext_host_name(cli, cases[ci][0]) == 1, "set SNI");
		SSL_set_connect_state(cli);

		int s_done = 0, c_done = 0;
		for (int iter = 0; iter < 500 && (!s_done || !c_done); iter++) {
			if (!c_done) {
				int rc = SSL_do_handshake(cli);
				if (rc == 1) {
					c_done = 1;
				} else {
					int err = SSL_get_error(cli, rc);
					CHECK(err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE, "cli hs err %d", err);
				}
			}
			if (!s_done) {
				int rc = hw_tls_tcp_handshake(srv);
				CHECK(rc >= 0, "srv hs err");
				if (rc == 1) s_done = 1;
			}
			if (!s_done || !c_done) usleep(1000);
		}
		CHECK_EQ(s_done, 1);
		CHECK_EQ(c_done, 1);

		X509 *peer = SSL_get1_peer_certificate(cli);
		CHECK(peer != NULL, "peer cert missing");
		char cn[256] = {0};
		const X509_NAME *subj = X509_get_subject_name(peer);
		int idx = subj ? X509_NAME_get_index_by_NID(subj, NID_commonName, -1) : -1;
		const X509_NAME_ENTRY *ent = idx >= 0 ? X509_NAME_get_entry(subj, idx) : NULL;
		const ASN1_STRING *val = ent ? X509_NAME_ENTRY_get_data(ent) : NULL;
		int vlen = val ? ASN1_STRING_length(val) : -1;
		CHECK(vlen > 0, "CN missing");
		if ((size_t)vlen >= sizeof(cn)) vlen = (int)sizeof(cn) - 1;
		memcpy(cn, ASN1_STRING_get0_data(val), (size_t)vlen);
		cn[vlen] = '\0';
		CHECK_STR(cn, cases[ci][1]);
		X509_free(peer);

		SSL_free(cli);
		SSL_CTX_free(cctx);
		hw_tls_tcp_free(srv);
		close(fds[0]);
		close(fds[1]);
	}

	hw_tls_tcp_ctx_free(ctx);
	unlink(def_cert);
	unlink(def_key);
	unlink(sni_cert);
	unlink(sni_key);
	rmdir(dir_tmpl);
}

// ---- Test 4: stream_sni live TCP passthrough splitter ----------------------------------------

#ifdef __linux__
typedef struct dummy_backend {
	int listen_fd;
	uint16_t port;
	const char *tag;
	int expected_conns;
	pthread_t th;
} dummy_backend;

static void *dummy_backend_main(void *arg) {
	dummy_backend *b = (dummy_backend *)arg;
	for (int i = 0; i < b->expected_conns; i++) {
		int cfd = accept(b->listen_fd, NULL, NULL);
		if (cfd < 0) break;
		uint8_t buf[1024];
		ssize_t n = recv(cfd, buf, sizeof(buf), 0);
		if (n > 0) {
			(void)send(cfd, b->tag, strlen(b->tag), 0);
		}
		close(cfd);
	}
	return NULL;
}

static void start_dummy_backend(dummy_backend *b, const char *tag, int expected_conns) {
	memset(b, 0, sizeof(*b));
	b->tag = tag;
	b->expected_conns = expected_conns;
	b->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(b->listen_fd >= 0, "backend socket");
	int one = 1;
	(void)setsockopt(b->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	CHECK(bind(b->listen_fd, (struct sockaddr *)&sin, sizeof(sin)) == 0, "backend bind");
	CHECK(listen(b->listen_fd, 8) == 0, "backend listen");
	socklen_t slen = sizeof(sin);
	CHECK(getsockname(b->listen_fd, (struct sockaddr *)&sin, &slen) == 0, "backend getsockname");
	b->port = ntohs(sin.sin_port);
	CHECK(pthread_create(&b->th, NULL, dummy_backend_main, b) == 0, "backend thread");
}

static void query_splitter(uint16_t port, const uint8_t *payload, size_t len, char *out, size_t out_cap) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "client socket");
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = htons(port);
	CHECK(connect(fd, (struct sockaddr *)&sin, sizeof(sin)) == 0, "connect splitter");
	CHECK(send(fd, payload, len, 0) == (ssize_t)len, "send payload");
	ssize_t n = recv(fd, out, out_cap - 1, 0);
	CHECK(n > 0, "recv backend tag");
	out[n] = '\0';
	close(fd);
}

static void test_stream_sni_passthrough_routing(void) {
	dummy_backend mc_backend;
	dummy_backend def_backend;
	start_dummy_backend(&mc_backend, "BACKEND_MCNODE", 1);
	start_dummy_backend(&def_backend, "BACKEND_DEFAULT", 2);

	hw_stream_sni_config cfg;
	hw_stream_sni_config_defaults(&cfg);
	snprintf(cfg.bind_host, sizeof(cfg.bind_host), "127.0.0.1");
	cfg.bind_port = 0;
	snprintf(cfg.default_host, sizeof(cfg.default_host), "127.0.0.1");
	cfg.default_port = def_backend.port;
	CHECK_EQ(hw_stream_sni_config_add_route(&cfg, "mcnode.abstracteducation.loan", "127.0.0.1", mc_backend.port), 0);

	hw_stream_sni *splitter = hw_stream_sni_start(&cfg);
	CHECK(splitter != NULL, "hw_stream_sni_start failed");
	uint16_t sport = hw_stream_sni_port(splitter);
	CHECK(sport != 0, "ephemeral splitter port");

	uint8_t hello[1024];
	char reply[64];

	// 1. Matching SNI routes to mc_backend.
	size_t n = build_client_hello(hello, sizeof(hello), "mcnode.abstracteducation.loan", 1);
	query_splitter(sport, hello, n, reply, sizeof(reply));
	CHECK_STR(reply, "BACKEND_MCNODE");

	// 2. Unmatched SNI routes to default backend.
	n = build_client_hello(hello, sizeof(hello), "other.example.com", 1);
	query_splitter(sport, hello, n, reply, sizeof(reply));
	CHECK_STR(reply, "BACKEND_DEFAULT");

	// 3. Non-TLS traffic routes to default backend.
	const char *http = "GET / HTTP/1.1\r\nHost: x\r\n\r\n";
	query_splitter(sport, (const uint8_t *)http, strlen(http), reply, sizeof(reply));
	CHECK_STR(reply, "BACKEND_DEFAULT");

	hw_stream_sni_stop(splitter);
	pthread_join(mc_backend.th, NULL);
	pthread_join(def_backend.th, NULL);
	close(mc_backend.listen_fd);
	close(def_backend.listen_fd);
}
#endif

// ---- Test 5: Large (>10 MiB) HTTPS PUT completes without EPOLLET hang -----------------------

#ifdef __linux__
static uint16_t pick_free_tcp_port(void) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "pick_free_tcp_port socket");
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	CHECK(bind(fd, (struct sockaddr *)&sin, sizeof(sin)) == 0, "pick_free_tcp_port bind");
	socklen_t slen = sizeof(sin);
	CHECK(getsockname(fd, (struct sockaddr *)&sin, &slen) == 0, "pick_free_tcp_port getsockname");
	uint16_t port = ntohs(sin.sin_port);
	close(fd);
	return port;
}

static uint64_t mono_ms(void) {
	struct timespec ts;
	CHECK(clock_gettime(CLOCK_MONOTONIC, &ts) == 0, "clock_gettime");
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static void *run_server_thread(void *arg) {
	hw_server *srv = (hw_server *)arg;
	(void)hw_server_run(srv);
	return NULL;
}

static void test_tls_large_https_put(void) {
	uint16_t https_port = pick_free_tcp_port();
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.https_port = https_port;
	cfg.workers = 1;
	cfg.handshake_timeout_ms = 2000;

	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "hw_server_new failed for https_port=%u", (unsigned)https_port);

	pthread_t th;
	CHECK(pthread_create(&th, NULL, run_server_thread, srv) == 0, "pthread_create server");

	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "client socket");
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = htons(https_port);
	struct timeval tv;
	tv.tv_sec = 5;
	tv.tv_usec = 0;
	CHECK(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0, "SO_RCVTIMEO");
	CHECK(setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0, "SO_SNDTIMEO");
	CHECK(connect(fd, (struct sockaddr *)&sin, sizeof(sin)) == 0, "connect https");

	SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
	CHECK(ctx != NULL, "SSL_CTX_new");
	SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
	SSL *ssl = SSL_new(ctx);
	CHECK(ssl != NULL, "SSL_new");
	CHECK(SSL_set_fd(ssl, fd) == 1, "SSL_set_fd");
	CHECK(SSL_connect(ssl) == 1, "SSL_connect");

	const size_t body_len = 12u * 1024u * 1024u;
	char head[256];
	int hlen = snprintf(head, sizeof(head),
	                    "PUT /health HTTP/1.1\r\n"
	                    "Host: 127.0.0.1\r\n"
	                    "Authorization: Bearer test-token\r\n"
	                    "Content-Length: %zu\r\n"
	                    "Connection: close\r\n\r\n",
	                    body_len);
	CHECK(hlen > 0 && (size_t)hlen < sizeof(head), "snprintf head");

	uint64_t t0 = mono_ms();
	CHECK(SSL_write(ssl, head, hlen) == hlen, "SSL_write head");

	uint8_t chunk[65536];
	memset(chunk, 'A', sizeof(chunk));
	size_t sent = 0;
	while (sent < body_len) {
		size_t to_send = body_len - sent;
		if (to_send > sizeof(chunk)) to_send = sizeof(chunk);
		int wn = SSL_write(ssl, chunk, (int)to_send);
		CHECK(wn > 0, "SSL_write body failed at %zu/%zu", sent, body_len);
		sent += (size_t)wn;
	}

	char resp[512];
	size_t rpos = 0;
	while (rpos < sizeof(resp) - 1) {
		int rn = SSL_read(ssl, resp + rpos, (int)(sizeof(resp) - 1 - rpos));
		if (rn <= 0) break;
		rpos += (size_t)rn;
	}
	resp[rpos] = '\0';
	uint64_t elapsed = mono_ms() - t0;

	CHECK(rpos > 0, "empty HTTPS response after 12 MiB PUT (elapsed=%llums)", (unsigned long long)elapsed);
	CHECK(strstr(resp, "200 OK") != NULL, "expected 200 OK, got: %.80s", resp);
	CHECK(elapsed < 2000ULL, "12 MiB HTTPS PUT stalled too long: %llums", (unsigned long long)elapsed);

	SSL_shutdown(ssl);
	SSL_free(ssl);
	SSL_CTX_free(ctx);
	close(fd);

	hw_server_stop(srv);
	pthread_join(th, NULL);
	hw_server_free(srv);
}

// ---- Test 6: Single-record HTTPS POST (8898 B) through rproxy drains SSL_pending tail -------

typedef struct rproxy_post_backend {
	int listen_fd;
	uint16_t port;
	size_t expected_len;
	size_t got_body_len;
	int pattern_ok;
} rproxy_post_backend;

static void *rproxy_post_backend_thread(void *arg) {
	rproxy_post_backend *b = (rproxy_post_backend *)arg;
	int cfd = accept(b->listen_fd, NULL, NULL);
	if (cfd < 0) return NULL;
	struct timeval tv = {.tv_sec = 3, .tv_usec = 0};
	(void)setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	(void)setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

	uint8_t buf[16384];
	size_t total = 0;
	size_t head_end = 0;
	while (total < sizeof(buf)) {
		ssize_t n = recv(cfd, buf + total, sizeof(buf) - total, 0);
		if (n <= 0) break;
		total += (size_t)n;
		if (head_end == 0) {
			for (size_t i = 0; i + 3 < total; i++) {
				if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
					head_end = i + 4;
					break;
				}
			}
		}
		if (head_end > 0 && total - head_end >= b->expected_len) break;
	}

	if (head_end > 0 && total >= head_end) {
		size_t blen = total - head_end;
		b->got_body_len = blen;
		int ok = (blen == b->expected_len);
		for (size_t i = 0; ok && i < blen; i++) {
			uint8_t exp = (i == 0) ? (uint8_t)'S' : (i + 1 == blen ? (uint8_t)'E' : (uint8_t)('a' + (i % 26)));
			if (buf[head_end + i] != exp) ok = 0;
		}
		b->pattern_ok = ok;
	}

	char reply[256];
	char body[64];
	int blen = snprintf(body, sizeof(body), "received=%zu", b->got_body_len);
	int rlen = snprintf(reply, sizeof(reply),
	                    "HTTP/1.1 200 OK\r\n"
	                    "Content-Type: text/plain\r\n"
	                    "Content-Length: %d\r\n"
	                    "Connection: close\r\n\r\n%s",
	                    blen, body);
	if (rlen > 0) (void)send(cfd, reply, (size_t)rlen, 0);
	close(cfd);
	return NULL;
}

static void test_tls_rproxy_single_record_post(void) {
	const size_t body_len = 8898u;
	rproxy_post_backend backend;
	memset(&backend, 0, sizeof(backend));
	backend.expected_len = body_len;

	backend.listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(backend.listen_fd >= 0, "backend socket");
	int one = 1;
	(void)setsockopt(backend.listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in bsin;
	memset(&bsin, 0, sizeof(bsin));
	bsin.sin_family = AF_INET;
	bsin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bsin.sin_port = 0;
	CHECK(bind(backend.listen_fd, (struct sockaddr *)&bsin, sizeof(bsin)) == 0, "backend bind");
	socklen_t bslen = sizeof(bsin);
	CHECK(getsockname(backend.listen_fd, (struct sockaddr *)&bsin, &bslen) == 0, "backend getsockname");
	backend.port = ntohs(bsin.sin_port);
	CHECK(listen(backend.listen_fd, 4) == 0, "backend listen");

	pthread_t bth;
	CHECK(pthread_create(&bth, NULL, rproxy_post_backend_thread, &backend) == 0, "pthread_create backend");

	char conf_path[128];
	snprintf(conf_path, sizeof(conf_path), "/tmp/hw_test_tls_rproxy_%ld.conf", (long)getpid());
	FILE *cf = fopen(conf_path, "w");
	CHECK(cf != NULL, "fopen temp nginx conf");
	fprintf(cf,
	        "server {\n"
	        "    listen 443 ssl;\n"
	        "    server_name 127.0.0.1;\n"
	        "    location /webhook/ {\n"
	        "        proxy_pass http://127.0.0.1:%u;\n"
	        "    }\n"
	        "}\n",
	        (unsigned)backend.port);
	fclose(cf);

	uint16_t https_port = pick_free_tcp_port();
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.https_port = https_port;
	cfg.workers = 1;
	cfg.handshake_timeout_ms = 2000;
	snprintf(cfg.nginx_config, sizeof(cfg.nginx_config), "%s", conf_path);

	hw_server *srv = hw_server_new(&cfg);
	CHECK(srv != NULL, "hw_server_new failed for rproxy https_port=%u", (unsigned)https_port);

	pthread_t sth;
	CHECK(pthread_create(&sth, NULL, run_server_thread, srv) == 0, "pthread_create server");

	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "client socket");
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = htons(https_port);
	struct timeval tv = {.tv_sec = 4, .tv_usec = 0};
	CHECK(setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0, "SO_RCVTIMEO");
	CHECK(setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0, "SO_SNDTIMEO");
	CHECK(connect(fd, (struct sockaddr *)&sin, sizeof(sin)) == 0, "connect https");

	SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
	CHECK(ctx != NULL, "SSL_CTX_new");
	SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
	SSL *ssl = SSL_new(ctx);
	CHECK(ssl != NULL, "SSL_new");
	CHECK(SSL_set_fd(ssl, fd) == 1, "SSL_set_fd");
	CHECK(SSL_connect(ssl) == 1, "SSL_connect");

	// Pack headers + full 8898-byte body into a single SSL_write() call so they arrive in one TLS
	// record and the body tail sits in OpenSSL SSL_pending() on conn_start_rproxy() handoff.
	uint8_t *req = malloc(body_len + 512u);
	CHECK(req != NULL, "malloc req");
	int hlen = snprintf((char *)req, 512u,
	                    "POST /webhook/github HTTP/1.1\r\n"
	                    "Host: 127.0.0.1\r\n"
	                    "Content-Type: application/json\r\n"
	                    "Content-Length: %zu\r\n"
	                    "Connection: close\r\n\r\n",
	                    body_len);
	CHECK(hlen > 0 && hlen < 512, "snprintf post head");
	for (size_t i = 0; i < body_len; i++) {
		req[(size_t)hlen + i] = (i == 0) ? (uint8_t)'S'
		                                 : (i + 1 == body_len ? (uint8_t)'E' : (uint8_t)('a' + (i % 26)));
	}
	size_t total_req = (size_t)hlen + body_len;

	uint64_t t0 = mono_ms();
	int wn = SSL_write(ssl, req, (int)total_req);
	CHECK(wn == (int)total_req, "single SSL_write failed: %d != %zu", wn, total_req);
	free(req);

	char resp[512];
	size_t rpos = 0;
	while (rpos < sizeof(resp) - 1) {
		int rn = SSL_read(ssl, resp + rpos, (int)(sizeof(resp) - 1 - rpos));
		if (rn <= 0) break;
		rpos += (size_t)rn;
	}
	resp[rpos] = '\0';
	uint64_t elapsed = mono_ms() - t0;

	CHECK(rpos > 0, "empty HTTPS response after 8898 B single-record POST (elapsed=%llums)",
	      (unsigned long long)elapsed);
	CHECK(strstr(resp, "200 OK") != NULL, "expected 200 OK, got: %.120s", resp);
	CHECK(strstr(resp, "received=8898") != NULL, "expected received=8898, got: %.120s", resp);
	CHECK(elapsed < 2000ULL, "8898 B single-record HTTPS POST stalled: %llums", (unsigned long long)elapsed);

	SSL_shutdown(ssl);
	SSL_free(ssl);
	SSL_CTX_free(ctx);
	close(fd);

	hw_server_stop(srv);
	pthread_join(sth, NULL);
	hw_server_free(srv);
	pthread_join(bth, NULL);
	close(backend.listen_fd);
	unlink(conf_path);

	CHECK_EQ(backend.got_body_len, body_len);
	CHECK_EQ(backend.pattern_ok, 1);
}
#endif

static void run_openssl_client_case(hw_tls_tcp_ctx *ctx, int min_ver, int max_ver, const char *ciphersuites,
                                    const char *groups, const uint8_t *alpn_wire, unsigned alpn_len,
                                    int expect_native, const char *expect_alpn) {
	int fds[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0, "socketpair");
	set_nonblock_fd(fds[0]);
	set_nonblock_fd(fds[1]);

	hw_tls_tcp_conn *srv = hw_tls_tcp_conn_new(ctx, fds[0]);
	SSL_CTX *cctx = SSL_CTX_new(TLS_client_method());
	CHECK(cctx != NULL, "SSL_CTX_new");
	SSL_CTX_set_verify(cctx, SSL_VERIFY_NONE, NULL);
	if (min_ver) CHECK(SSL_CTX_set_min_proto_version(cctx, min_ver) == 1, "min_ver");
	if (max_ver) CHECK(SSL_CTX_set_max_proto_version(cctx, max_ver) == 1, "max_ver");
	if (ciphersuites) CHECK(SSL_CTX_set_ciphersuites(cctx, ciphersuites) == 1, "ciphersuites");
	if (groups) CHECK(SSL_CTX_set1_groups_list(cctx, groups) == 1, "groups");
	if (alpn_wire && alpn_len > 0) CHECK(SSL_CTX_set_alpn_protos(cctx, alpn_wire, alpn_len) == 0, "alpn");

	SSL *cli = SSL_new(cctx);
	CHECK(cli != NULL, "SSL_new");
	CHECK(SSL_set_fd(cli, fds[1]) == 1, "SSL_set_fd");
	CHECK(SSL_set_tlsext_host_name(cli, "example.test") == 1, "set SNI");
	SSL_set_connect_state(cli);

	int s_done = 0, c_done = 0;
	for (int iter = 0; iter < 500 && (!s_done || !c_done); iter++) {
		if (!c_done) {
			int rc = SSL_do_handshake(cli);
			if (rc == 1) {
				c_done = 1;
			} else {
				int err = SSL_get_error(cli, rc);
				CHECK(err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE, "cli hs err %d", err);
			}
		}
		if (!s_done) {
			int rc = hw_tls_tcp_handshake(srv);
			CHECK(rc >= 0, "srv hs err");
			if (rc == 1) s_done = 1;
		}
		if (!s_done || !c_done) usleep(1000);
	}
	CHECK_EQ(s_done, 1);
	CHECK_EQ(c_done, 1);
	CHECK_EQ(hw_tls_tcp_is_native(srv), expect_native);

	if (expect_alpn) {
		const unsigned char *sel = NULL;
		unsigned sel_len = 0;
		SSL_get0_alpn_selected(cli, &sel, &sel_len);
		CHECK_EQ((size_t)sel_len, strlen(expect_alpn));
		CHECK(memcmp(sel, expect_alpn, sel_len) == 0, "ALPN mismatch");
	}

	// Verify 64 KiB bidirectional round-trip (client -> server and server -> client).
	const size_t total = 65536;
	uint8_t *tx = malloc(total);
	uint8_t *rx = malloc(total);
	CHECK(tx && rx, "malloc");
	for (size_t i = 0; i < total; i++) tx[i] = (uint8_t)((i * 29u + 5u) & 0xffu);
	size_t sent = 0, got = 0;
	for (int iter = 0; iter < 5000 && (sent < total || got < total); iter++) {
		if (sent < total) {
			int wn = SSL_write(cli, tx + sent, (int)(total - sent));
			if (wn > 0) sent += (size_t)wn;
		}
		if (got < total) {
			ssize_t rn = hw_tls_tcp_read(srv, rx + got, total - got);
			if (rn > 0) got += (size_t)rn;
		}
	}
	CHECK_EQ(sent, total);
	CHECK_EQ(got, total);
	CHECK(memcmp(tx, rx, total) == 0, "c->s payload mismatch");

	memset(rx, 0, total);
	sent = 0;
	got = 0;
	for (int iter = 0; iter < 5000 && (sent < total || got < total); iter++) {
		if (sent < total) {
			ssize_t wn = hw_tls_tcp_write(srv, tx + sent, total - sent);
			if (wn > 0) sent += (size_t)wn;
		}
		if (got < total) {
			int rn = SSL_read(cli, rx + got, (int)(total - got));
			if (rn > 0) got += (size_t)rn;
		}
	}
	CHECK_EQ(sent, total);
	CHECK_EQ(got, total);
	CHECK(memcmp(tx, rx, total) == 0, "s->c payload mismatch");
	free(tx);
	free(rx);

	SSL_free(cli);
	SSL_CTX_free(cctx);
	hw_tls_tcp_free(srv);
	close(fds[0]);
	close(fds[1]);
}

static void make_rsa_pem_selfsigned(const char *cn, char *cert_out, size_t cert_cap, char *key_out, size_t key_cap) {
	EVP_PKEY *pkey = EVP_RSA_gen(2048);
	CHECK(pkey != NULL, "EVP_RSA_gen");
	X509 *x = X509_new();
	CHECK(x != NULL, "X509_new");
	CHECK(X509_set_version(x, 2) == 1, "version");
	CHECK(ASN1_INTEGER_set(X509_get_serialNumber(x), 7) == 1, "serial");
	CHECK(X509_gmtime_adj(X509_getm_notBefore(x), -3600) != NULL, "notBefore");
	CHECK(X509_gmtime_adj(X509_getm_notAfter(x), 86400) != NULL, "notAfter");
	CHECK(X509_set_pubkey(x, pkey) == 1, "pubkey");
	X509_NAME *name = X509_NAME_new();
	CHECK(X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)cn, -1, -1, 0) == 1, "CN");
	CHECK(X509_set_subject_name(x, name) == 1, "subject");
	CHECK(X509_set_issuer_name(x, name) == 1, "issuer");
	X509_NAME_free(name);
	CHECK(X509_sign(x, pkey, EVP_sha256()) > 0, "sign");
	BIO *cbio = BIO_new(BIO_s_mem());
	BIO *kbio = BIO_new(BIO_s_mem());
	CHECK(PEM_write_bio_X509(cbio, x) == 1, "write cert");
	CHECK(PEM_write_bio_PrivateKey(kbio, pkey, NULL, NULL, 0, NULL, NULL) == 1, "write key");
	char *cdata = NULL, *kdata = NULL;
	long clen = BIO_get_mem_data(cbio, &cdata);
	long klen = BIO_get_mem_data(kbio, &kdata);
	CHECK(clen > 0 && (size_t)clen < cert_cap && klen > 0 && (size_t)klen < key_cap, "pem cap");
	memcpy(cert_out, cdata, (size_t)clen);
	cert_out[clen] = '\0';
	memcpy(key_out, kdata, (size_t)klen);
	key_out[klen] = '\0';
	BIO_free(cbio);
	BIO_free(kbio);
	X509_free(x);
	EVP_PKEY_free(pkey);
}

static void test_tls_tcp_native_and_fallbacks(void) {
	hw_tls_tcp_config cfg;
	hw_tls_tcp_config_defaults(&cfg);
	cfg.alpn_protos = "h2,http/1.1";
	cfg.client_verify = 0;
	hw_tls_tcp_ctx *ctx = hw_tls_tcp_ctx_new(&cfg);
	CHECK(ctx != NULL, "ctx_new");

	uint64_t nat0 = hw_tls_tcp_native_handshakes();
	uint64_t fb0 = hw_tls_tcp_openssl_fallbacks();

	// 1. Native TLS 1.3 AES-128-GCM with ALPN matching.
	static const uint8_t alpn_match[] = {8, 'h', 't', 't', 'p', '/', '1', '.', '1', 2, 'h', '2'};
	run_openssl_client_case(ctx, TLS1_3_VERSION, TLS1_3_VERSION, "TLS_AES_128_GCM_SHA256", "X25519", alpn_match,
	                        sizeof alpn_match, 1, "h2");

	// 2. Native TLS 1.3 ChaCha20-Poly1305.
	run_openssl_client_case(ctx, TLS1_3_VERSION, TLS1_3_VERSION, "TLS_CHACHA20_POLY1305_SHA256", "X25519", NULL, 0, 1,
	                        NULL);

	// 3. Fallback: unmatched ALPN.
	static const uint8_t alpn_miss[] = {6, 's', 'p', 'd', 'y', '/', '3'};
	run_openssl_client_case(ctx, TLS1_3_VERSION, TLS1_3_VERSION, "TLS_AES_128_GCM_SHA256", "X25519", alpn_miss,
	                        sizeof alpn_miss, 0, NULL);

	// 4. Fallback: TLS 1.2 client.
	run_openssl_client_case(ctx, TLS1_2_VERSION, TLS1_2_VERSION, NULL, NULL, NULL, 0, 0, NULL);

	// 5. Native: AES-256-GCM-only TLS 1.3 client (X25519).
	run_openssl_client_case(ctx, TLS1_3_VERSION, TLS1_3_VERSION, "TLS_AES_256_GCM_SHA384", "X25519", NULL, 0, 1, NULL);

	// 6. Native: P-256-only key_share (no X25519) with AES-128-GCM.
	run_openssl_client_case(ctx, TLS1_3_VERSION, TLS1_3_VERSION, "TLS_AES_128_GCM_SHA256", "P-256", NULL, 0, 1, NULL);

	// 7. Native: AES-256-GCM-SHA384 + P-256-only key_share together.
	run_openssl_client_case(ctx, TLS1_3_VERSION, TLS1_3_VERSION, "TLS_AES_256_GCM_SHA384", "P-256", NULL, 0, 1, NULL);

	// 8. Native PQ: OpenSSL 4.0.4 X25519MLKEM768 (0x11ec) hybrid handshake across all 3 suites.
	uint64_t pq_nat0 = hw_tls_tcp_native_handshakes();
	uint64_t pq_fb0 = hw_tls_tcp_openssl_fallbacks();
	run_openssl_client_case(ctx, TLS1_3_VERSION, TLS1_3_VERSION, "TLS_AES_256_GCM_SHA384", "X25519MLKEM768", NULL, 0,
	                        1, NULL);
	run_openssl_client_case(ctx, TLS1_3_VERSION, TLS1_3_VERSION, "TLS_AES_128_GCM_SHA256", "X25519MLKEM768", NULL, 0,
	                        1, NULL);
	run_openssl_client_case(ctx, TLS1_3_VERSION, TLS1_3_VERSION, "TLS_CHACHA20_POLY1305_SHA256", "X25519MLKEM768",
	                        NULL, 0, 1, NULL);
	CHECK_EQ(hw_tls_tcp_native_handshakes() - pq_nat0, 3u);
	CHECK_EQ(hw_tls_tcp_openssl_fallbacks() - pq_fb0, 0u);

	CHECK_EQ(hw_tls_tcp_native_handshakes() - nat0, 8u);
	CHECK_EQ(hw_tls_tcp_openssl_fallbacks() - fb0, 2u);

	// 8. Fallback: RSA-2048 SNI certificate.
	char rsa_cert[8192], rsa_key[8192];
	make_rsa_pem_selfsigned("rsa.example.test", rsa_cert, sizeof rsa_cert, rsa_key, sizeof rsa_key);
	CHECK_EQ(hw_tls_tcp_ctx_add_sni_pem(ctx, "example.test", rsa_cert, strlen(rsa_cert), rsa_key, strlen(rsa_key)), 0);
	run_openssl_client_case(ctx, TLS1_3_VERSION, TLS1_3_VERSION, "TLS_AES_128_GCM_SHA256", "X25519", NULL, 0, 0, NULL);

	hw_tls_tcp_ctx_free(ctx);
}

// Reproduces the pipelined TLS 1.3 flight (client Finished + first HTTP request queued before
// server completes handshake) across all 3 TLS 1.3 suites (0x1301, 0x1302, 0x1303).
static void test_tls_tcp_pipelined_finished_all_suites(void) {
	static const char *const suites[3] = {
	    "TLS_AES_128_GCM_SHA256",
	    "TLS_AES_256_GCM_SHA384",
	    "TLS_CHACHA20_POLY1305_SHA256",
	};
	hw_tls_tcp_config cfg;
	hw_tls_tcp_config_defaults(&cfg);
	cfg.alpn_protos = "h2,http/1.1";
	cfg.client_verify = 0;
	hw_tls_tcp_ctx *ctx = hw_tls_tcp_ctx_new(&cfg);
	CHECK(ctx != NULL, "ctx_new");

	for (size_t si = 0; si < 3; si++) {
		int fds[2];
		CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0, "socketpair");
		set_nonblock_fd(fds[0]);
		set_nonblock_fd(fds[1]);

		hw_tls_tcp_conn *srv = hw_tls_tcp_conn_new(ctx, fds[0]);
		SSL_CTX *cctx = SSL_CTX_new(TLS_client_method());
		CHECK(cctx != NULL, "SSL_CTX_new");
		SSL_CTX_set_verify(cctx, SSL_VERIFY_NONE, NULL);
		CHECK(SSL_CTX_set_min_proto_version(cctx, TLS1_3_VERSION) == 1, "min_ver");
		CHECK(SSL_CTX_set_max_proto_version(cctx, TLS1_3_VERSION) == 1, "max_ver");
		CHECK(SSL_CTX_set_ciphersuites(cctx, suites[si]) == 1, "ciphersuites %s", suites[si]);
		SSL *cli = SSL_new(cctx);
		CHECK(cli != NULL, "SSL_new");
		CHECK(SSL_set_fd(cli, fds[1]) == 1, "SSL_set_fd");
		CHECK(SSL_set_tlsext_host_name(cli, "example.test") == 1, "set SNI");
		SSL_set_connect_state(cli);

		// Drive until client writes Finished (returns 1) and immediately pipeline app record 0
		// before server reads Finished.
		static const char req[] = "GET / HTTP/1.1\r\nHost: example.test\r\n\r\n";
		size_t rlen = sizeof req - 1;
		int c_done = 0, s_done = 0, c_wrote = 0;
		for (int iter = 0; iter < 500 && (!c_done || !c_wrote); iter++) {
			if (!c_done) {
				int rc = SSL_do_handshake(cli);
				if (rc == 1) {
					c_done = 1;
					int wn = SSL_write(cli, req, (int)rlen);
					CHECK_EQ((size_t)wn, rlen);
					c_wrote = 1;
				}
			}
			// Let server advance only through sending ServerHello..Finished (do not read client
			// Finished until after client has queued app data behind it).
			if (!s_done && !c_done) {
				int rc = hw_tls_tcp_handshake(srv);
				if (rc == 1) s_done = 1;
				else CHECK(rc >= 0, "srv hs err %s", suites[si]);
			}
			if (!c_done) usleep(1000);
		}
		CHECK_EQ(c_done, 1);
		CHECK_EQ(c_wrote, 1);
		for (int iter = 0; iter < 500 && !s_done; iter++) {
			int rc = hw_tls_tcp_handshake(srv);
			CHECK(rc >= 0, "srv hs finish err %s", suites[si]);
			if (rc == 1) s_done = 1;
			else usleep(1000);
		}
		CHECK_EQ(s_done, 1);
		CHECK_EQ(hw_tls_tcp_is_native(srv), 1);

		char got[128];
		memset(got, 0, sizeof got);
		ssize_t rn = hw_tls_tcp_read(srv, got, sizeof got - 1);
		CHECK_EQ((size_t)rn, rlen);
		got[rn] = '\0';
		CHECK_STR(got, req);

		static const char msg2[] = "second-record-ok";
		CHECK_EQ((size_t)SSL_write(cli, msg2, (int)(sizeof msg2 - 1)), sizeof msg2 - 1);
		memset(got, 0, sizeof got);
		for (int iter = 0; iter < 200; iter++) {
			rn = hw_tls_tcp_read(srv, got, sizeof got - 1);
			if (rn > 0) break;
			usleep(1000);
		}
		CHECK_EQ((size_t)rn, sizeof msg2 - 1);
		got[rn] = '\0';
		CHECK_STR(got, msg2);

		SSL_free(cli);
		SSL_CTX_free(cctx);
		hw_tls_tcp_free(srv);
		close(fds[0]);
		close(fds[1]);
	}
	hw_tls_tcp_ctx_free(ctx);
}

int main(void) {
	RUN(test_sni_parser_valid);
	RUN(test_sni_parser_missing_and_malformed);
	RUN(test_tls_tcp_loopback_handshake);
	RUN(test_tls_tcp_dynamic_sni_switch);
	RUN(test_tls_tcp_add_sni_cert_file);
	RUN(test_tls_tcp_native_and_fallbacks);
	RUN(test_tls_tcp_pipelined_finished_all_suites);
#ifdef __linux__
	RUN(test_stream_sni_passthrough_routing);
	RUN(test_tls_large_https_put);
	RUN(test_tls_rproxy_single_record_post);
#endif
	return 0;
}
