/*
 * tests/test_tls13_tcp.c - Unit and loopback TCP integration tests for the zero-OpenSSL
 * TLS 1.3 TCP record layer (include/holywisp/tls13_tcp.h, src/quic/tls13_tcp.c).
 */
#include "holywisp/aead.h"
#include "holywisp/cert.h"
#include "holywisp/ecc.h"
#include "holywisp/net.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"
#include "holywisp/tls13.h"
#include "holywisp/tls13_tcp.h"

#include "test.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static uint8_t g_priv[HW_P256_PRIV_LEN];
static uint8_t g_pub[HW_P256_PUB_LEN];
static hw_der g_cert;
static uint8_t g_pin[32];

static void init_fixture_cert(void) {
	if (g_cert.der) return;
	CHECK(hw_p256_keygen(g_priv, g_pub) == 0, "p256 keygen");
	int64_t now = (int64_t)time(NULL);
	CHECK(hw_cert_selfsigned(g_priv, g_pub, "localhost", now - 60, now + 86400, &g_cert) == 0, "selfsigned cert");
	hw_sha256(g_cert.der, g_cert.len, g_pin);
}

static void test_record_seal_open_cipher(uint16_t cipher) {
	uint8_t secret[32];
	for (size_t i = 0; i < sizeof secret; i++) secret[i] = (uint8_t)(0xa5 ^ i);

	hw_tls13_keys tx, rx;
	CHECK(hw_tls13_keys_init(&tx, cipher, secret) == 0, "keys_init tx %#x", cipher);
	CHECK(hw_tls13_keys_init(&rx, cipher, secret) == 0, "keys_init rx %#x", cipher);

	// Test multiple records including empty, small, and max plaintext (16384 bytes).
	size_t sizes[] = {0, 1, 13, 127, 4096, HW_TLS13_TCP_MAX_PLAINTEXT};
	uint8_t *pt = malloc(HW_TLS13_TCP_MAX_PLAINTEXT);
	uint8_t *rec = malloc(HW_TLS13_TCP_MAX_CIPHERTEXT + HW_TLS13_TCP_HEADER_LEN);
	uint8_t *dec = malloc(HW_TLS13_TCP_MAX_CIPHERTEXT);
	CHECK(pt && rec && dec, "alloc");
	for (size_t i = 0; i < HW_TLS13_TCP_MAX_PLAINTEXT; i++) pt[i] = (uint8_t)((i * 31 + 7) & 0xff);

	for (size_t s = 0; s < sizeof sizes / sizeof sizes[0]; s++) {
		size_t n = sizes[s];
		size_t rec_len = 0, dec_len = 0;
		uint8_t inner_ct = 0;
		CHECK(hw_tls13_record_seal(&tx, HW_TLS13_CT_APP, pt, n, rec, HW_TLS13_TCP_MAX_CIPHERTEXT + 5, &rec_len) == 0,
		      "seal len=%zu", n);
		CHECK_EQ(rec[0], HW_TLS13_CT_APP);
		CHECK_EQ(rec[1], 0x03);
		CHECK_EQ(rec[2], 0x03);
		CHECK_EQ(rec_len, (size_t)HW_TLS13_TCP_HEADER_LEN + n + 1 + HW_AEAD_TAG);

		// Verify tamper rejection without advancing rx.seq.
		rec[rec_len - 1] ^= 0x01;
		uint64_t seq_before = rx.seq;
		CHECK(hw_tls13_record_open(&rx, rec, rec_len, &inner_ct, dec, HW_TLS13_TCP_MAX_CIPHERTEXT, &dec_len) == -1,
		      "tampered record must fail");
		CHECK_EQ(rx.seq, seq_before);
		rec[rec_len - 1] ^= 0x01;

		CHECK(hw_tls13_record_open(&rx, rec, rec_len, &inner_ct, dec, HW_TLS13_TCP_MAX_CIPHERTEXT, &dec_len) == 0,
		      "open len=%zu", n);
		CHECK_EQ(inner_ct, HW_TLS13_CT_APP);
		CHECK_EQ(dec_len, n);
		if (n > 0) CHECK(memcmp(dec, pt, n) == 0, "roundtrip mismatch len=%zu", n);
		CHECK_EQ(tx.seq, rx.seq);
	}

	// Verify in-place seal (pt == out + 5).
	const char msg[] = "in-place tls13 record check";
	memcpy(rec + HW_TLS13_TCP_HEADER_LEN, msg, sizeof msg - 1);
	size_t rec_len = 0, dec_len = 0;
	uint8_t inner_ct = 0;
	CHECK(hw_tls13_record_seal(&tx, HW_TLS13_CT_HANDSHAKE, rec + HW_TLS13_TCP_HEADER_LEN, sizeof msg - 1, rec,
	                           HW_TLS13_TCP_MAX_CIPHERTEXT + 5, &rec_len) == 0,
	      "seal in-place");
	CHECK(hw_tls13_record_open(&rx, rec, rec_len, &inner_ct, dec, HW_TLS13_TCP_MAX_CIPHERTEXT, &dec_len) == 0,
	      "open in-place");
	CHECK_EQ(inner_ct, HW_TLS13_CT_HANDSHAKE);
	CHECK_EQ(dec_len, sizeof msg - 1);
	CHECK(memcmp(dec, msg, sizeof msg - 1) == 0, "in-place mismatch");

	// Verify trailing zero padding stripping per RFC 8446 section 5.4.
	uint8_t padded_in[32];
	memset(padded_in, 0, sizeof padded_in);
	memcpy(padded_in, "hi", 2);
	padded_in[2] = HW_TLS13_CT_APP; // remaining 29 bytes are zero padding
	uint8_t nonce[HW_AEAD_NONCE];
	memcpy(nonce, tx.iv, HW_AEAD_NONCE);
	for (int i = 0; i < 8; i++) nonce[11 - i] ^= (uint8_t)(tx.seq >> (8 * i));
	size_t ct_len = sizeof padded_in + HW_AEAD_TAG;
	rec[0] = HW_TLS13_CT_APP;
	rec[1] = 0x03;
	rec[2] = 0x03;
	rec[3] = (uint8_t)(ct_len >> 8);
	rec[4] = (uint8_t)(ct_len & 0xff);
	if (cipher == HW_TLS_CIPHER_AES128GCM) {
		hw_aes128gcm_seal(&tx.gcm, nonce, rec, 5, padded_in, sizeof padded_in, rec + 5);
	} else {
		hw_chacha20poly1305_seal(tx.key, nonce, rec, 5, padded_in, sizeof padded_in, rec + 5);
	}
	tx.seq++;
	CHECK(hw_tls13_record_open(&rx, rec, 5 + ct_len, &inner_ct, dec, HW_TLS13_TCP_MAX_CIPHERTEXT, &dec_len) == 0,
	      "open padded");
	CHECK_EQ(inner_ct, HW_TLS13_CT_APP);
	CHECK_EQ(dec_len, 2);
	CHECK(memcmp(dec, "hi", 2) == 0, "padded payload mismatch");

	hw_tls13_keys_wipe(&tx);
	hw_tls13_keys_wipe(&rx);
	free(pt);
	free(rec);
	free(dec);
}

static void test_record_layer_both_ciphers(void) {
	test_record_seal_open_cipher(HW_TLS_CIPHER_CHACHA20);
	test_record_seal_open_cipher(HW_TLS_CIPHER_AES128GCM);
}

static void test_ktls_probe(void) {
	int tx_err = -1, rx_err = -1;
	int ok = hw_tls13_tcp_probe_ktls(&tx_err, &rx_err);
	printf("  ktls_probe: available=%d tx_errno=%d (%s) rx_errno=%d (%s)\n", ok, tx_err, strerror(tx_err), rx_err,
	       strerror(rx_err));
	CHECK(ok == 0 || ok == 1, "probe returns bool");
	if (!ok) CHECK(tx_err != 0 || rx_err != 0, "unavailable probe reports errno");
}

typedef struct {
	int listen_fd;
	int enable_ktls;
	int bad_result;
	size_t total_echoed;
	uint16_t cipher;
	hw_tls13_tcp_ktls_info ktls;
	char alpn[64];
	char sni[64];
} server_ctx;

static int write_all(hw_tls13_tcp *s, const uint8_t *buf, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t n = hw_tls13_tcp_write(s, buf + off, len - off);
		if (n == HW_TLS13_TCP_AGAIN) {
			continue;
		}
		if (n <= 0) return -1;
		off += (size_t)n;
	}
	return hw_tls13_tcp_flush(s);
}

static int accept_wait(int listen_fd, int timeout_ms) {
	struct pollfd pfd = {.fd = listen_fd, .events = POLLIN, .revents = 0};
	for (;;) {
		int r = poll(&pfd, 1, timeout_ms);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		int fd = accept(listen_fd, NULL, NULL);
		if (fd < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
		return fd;
	}
}

static void *server_thread(void *arg) {
	server_ctx *ctx = arg;
	int fd = accept_wait(ctx->listen_fd, 5000);
	if (fd < 0) {
		ctx->bad_result = 1;
		return NULL;
	}
	static const char *const alpn[] = {"wisp-v2", "h2"};
	hw_tls13_tcp_config cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.is_server = 1;
	cfg.enable_ktls = ctx->enable_ktls;
	cfg.chain = &g_cert;
	cfg.chain_len = 1;
	cfg.key = g_priv;
	cfg.alpn = alpn;
	cfg.alpn_count = 2;

	hw_tls13_tcp *s = hw_tls13_tcp_new(fd, &cfg);
	if (!s) {
		close(fd);
		ctx->bad_result = 2;
		return NULL;
	}
	if (hw_tls13_tcp_handshake(s) != 0) {
		hw_tls13_tcp_free(s);
		close(fd);
		ctx->bad_result = 3;
		return NULL;
	}
	ctx->cipher = hw_tls13_tcp_cipher(s);
	(void)hw_tls13_tcp_get_ktls_info(s, &ctx->ktls);
	if (hw_tls13_tcp_alpn(s)) snprintf(ctx->alpn, sizeof ctx->alpn, "%s", hw_tls13_tcp_alpn(s));
	if (hw_tls13_tcp_server_name(s)) snprintf(ctx->sni, sizeof ctx->sni, "%s", hw_tls13_tcp_server_name(s));

	uint8_t buf[32768];
	for (;;) {
		ssize_t n = hw_tls13_tcp_read(s, buf, sizeof buf);
		if (n == 0) break;
		if (n < 0) {
			ctx->bad_result = 4;
			break;
		}
		if (write_all(s, buf, (size_t)n) != 0) {
			ctx->bad_result = 5;
			break;
		}
		ctx->total_echoed += (size_t)n;
	}
	(void)hw_tls13_tcp_shutdown(s);
	hw_tls13_tcp_free(s);
	close(fd);
	return NULL;
}

static void run_loopback_echo(int enable_ktls) {
	init_fixture_cert();
	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0 && port > 0, "listen tcp");

	server_ctx sctx;
	memset(&sctx, 0, sizeof sctx);
	sctx.listen_fd = lfd;
	sctx.enable_ktls = enable_ktls;

	pthread_t th;
	CHECK(pthread_create(&th, NULL, server_thread, &sctx) == 0, "pthread_create");

	int cfd = hw_connect_tcp("127.0.0.1", port, 3000);
	CHECK(cfd >= 0, "connect tcp");

	static const char *const alpn[] = {"wisp-v2"};
	hw_tls13_tcp_config ccfg;
	memset(&ccfg, 0, sizeof ccfg);
	ccfg.is_server = 0;
	ccfg.enable_ktls = enable_ktls;
	ccfg.alpn = alpn;
	ccfg.alpn_count = 1;
	ccfg.server_name = "localhost";
	ccfg.pin_sha256 = g_pin;

	hw_tls13_tcp *c = hw_tls13_tcp_new(cfd, &ccfg);
	CHECK(c != NULL, "client new");
	CHECK(hw_tls13_tcp_handshake(c) == 0, "client handshake alert=%u errno=%d", hw_tls13_tcp_alert(c),
	      hw_tls13_tcp_last_errno(c));
	CHECK(hw_tls13_tcp_done(c) == 1, "client done");
	CHECK_STR(hw_tls13_tcp_alpn(c), "wisp-v2");

	hw_tls13_tcp_ktls_info cktls;
	CHECK(hw_tls13_tcp_get_ktls_info(c, &cktls) == 0, "client ktls info");

	// Send 100 KiB across multiple TLS 1.3 records (>6x max plaintext of 16384 bytes).
	const size_t total = 100 * 1024;
	uint8_t *txbuf = malloc(total);
	uint8_t *rxbuf = malloc(total);
	CHECK(txbuf && rxbuf, "alloc buffers");
	for (size_t i = 0; i < total; i++) txbuf[i] = (uint8_t)((i * 73 + 19) & 0xff);

	CHECK(write_all(c, txbuf, total) == 0, "client write_all 100KiB");
	size_t got = 0;
	while (got < total) {
		ssize_t n = hw_tls13_tcp_read(c, rxbuf + got, total - got);
		CHECK(n > 0, "client read got=%zu rc=%zd alert=%u errno=%d", got, n, hw_tls13_tcp_alert(c),
		      hw_tls13_tcp_last_errno(c));
		got += (size_t)n;
	}
	CHECK(memcmp(txbuf, rxbuf, total) == 0, "100KiB echo data mismatch");

	CHECK(hw_tls13_tcp_shutdown(c) == 0, "client shutdown");
	hw_tls13_tcp_free(c);
	close(cfd);

	pthread_join(th, NULL);
	close(lfd);

	CHECK_EQ(sctx.bad_result, 0);
	CHECK_EQ(sctx.total_echoed, total);
	CHECK_STR(sctx.alpn, "wisp-v2");
	CHECK_STR(sctx.sni, "localhost");
	CHECK_EQ(sctx.cipher, HW_TLS_CIPHER_AES128GCM == sctx.cipher ? HW_TLS_CIPHER_AES128GCM : HW_TLS_CIPHER_CHACHA20);

	printf("  echo(ktls_req=%d): cipher=%#x client_ktls=(tx:%d/e%d rx:%d/e%d) server_ktls=(tx:%d/e%d rx:%d/e%d)\n",
	       enable_ktls, sctx.cipher, cktls.tx_enabled, cktls.tx_errno, cktls.rx_enabled, cktls.rx_errno,
	       sctx.ktls.tx_enabled, sctx.ktls.tx_errno, sctx.ktls.rx_enabled, sctx.ktls.rx_errno);

	free(txbuf);
	free(rxbuf);
}

static void test_loopback_userspace_echo(void) {
	run_loopback_echo(0);
}

static void test_loopback_ktls_fallback_echo(void) {
	run_loopback_echo(1);
}

typedef struct {
	int listen_fd;
	int failed;
} nb_server_ctx;

static void *nb_server_thread(void *arg) {
	nb_server_ctx *ctx = arg;
	int fd = accept_wait(ctx->listen_fd, 5000);
	if (fd < 0) {
		ctx->failed = 1;
		return NULL;
	}
	hw_tls13_tcp_config cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.is_server = 1;
	cfg.chain = &g_cert;
	cfg.chain_len = 1;
	cfg.key = g_priv;
	hw_tls13_tcp *s = hw_tls13_tcp_new(fd, &cfg);
	if (!s || hw_tls13_tcp_handshake(s) != 0) {
		ctx->failed = 2;
		hw_tls13_tcp_free(s);
		close(fd);
		return NULL;
	}
	uint8_t msg[64];
	ssize_t n = hw_tls13_tcp_read(s, msg, sizeof msg);
	if (n <= 0 || write_all(s, msg, (size_t)n) != 0) ctx->failed = 3;
	(void)hw_tls13_tcp_shutdown(s);
	hw_tls13_tcp_free(s);
	close(fd);
	return NULL;
}

static void test_bad_pin_rejected(void) {
	init_fixture_cert();
	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 2, &port);
	CHECK(lfd >= 0, "listen tcp");
	nb_server_ctx sctx = {.listen_fd = lfd, .failed = 0};
	pthread_t th;
	CHECK(pthread_create(&th, NULL, nb_server_thread, &sctx) == 0, "pthread_create");

	int cfd = hw_connect_tcp("127.0.0.1", port, 3000);
	CHECK(cfd >= 0, "connect tcp");
	uint8_t bad_pin[32];
	memset(bad_pin, 0xff, sizeof bad_pin);
	hw_tls13_tcp_config cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.is_server = 0;
	cfg.pin_sha256 = bad_pin;
	hw_tls13_tcp *c = hw_tls13_tcp_new(cfd, &cfg);
	CHECK(c != NULL, "client new");
	CHECK(hw_tls13_tcp_handshake(c) == -1, "bad pin must fail");
	CHECK_EQ(hw_tls13_tcp_alert(c), HW_TLS_ALERT_BAD_CERTIFICATE);
	hw_tls13_tcp_free(c);
	close(cfd);
	pthread_join(th, NULL);
	close(lfd);
	CHECK(sctx.failed != 0, "server must observe failed handshake");
}

int main(void) {
	RUN(test_record_layer_both_ciphers);
	RUN(test_ktls_probe);
	RUN(test_loopback_userspace_echo);
	RUN(test_loopback_ktls_fallback_echo);
	RUN(test_bad_pin_rejected);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
