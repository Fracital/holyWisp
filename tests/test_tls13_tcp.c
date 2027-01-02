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
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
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
	uint8_t secret[48];
	size_t secret_len = (cipher == HW_TLS_CIPHER_AES256GCM) ? 48 : 32;
	for (size_t i = 0; i < sizeof secret; i++) secret[i] = (uint8_t)(0xa5 ^ i);

	hw_tls13_keys tx, rx;
	CHECK(hw_tls13_keys_init_len(&tx, cipher, secret, secret_len) == 0, "keys_init tx %#x", cipher);
	CHECK(hw_tls13_keys_init_len(&rx, cipher, secret, secret_len) == 0, "keys_init rx %#x", cipher);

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
	} else if (cipher == HW_TLS_CIPHER_AES256GCM) {
		hw_aes256gcm_seal(&tx.gcm256, nonce, rec, 5, padded_in, sizeof padded_in, rec + 5);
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
	test_record_seal_open_cipher(HW_TLS_CIPHER_AES256GCM);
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
	int one = 1;
	(void)setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);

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
	int one = 1;
	(void)setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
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

static size_t build_std_ch(uint8_t *out, size_t cap, uint16_t tls_ver, uint16_t cipher, int with_x25519_share,
                           int with_early_data, const char *sni, const char *alpn) {
	uint8_t body[512];
	size_t p = 0;
	body[p++] = 0x03;
	body[p++] = 0x03; // legacy_version
	memset(body + p, 0x11, 32);
	p += 32;
	// non-empty 32-byte legacy_session_id (middlebox compat)
	body[p++] = 32;
	memset(body + p, 0x22, 32);
	p += 32;
	// cipher suites
	body[p++] = 0x00;
	body[p++] = 0x02;
	body[p++] = (uint8_t)(cipher >> 8);
	body[p++] = (uint8_t)(cipher & 0xff);
	// compression methods
	body[p++] = 0x01;
	body[p++] = 0x00;

	size_t ext_len_pos = p;
	p += 2;
	size_t ext_start = p;
	// supported_versions
	body[p++] = 0x00;
	body[p++] = 0x2b;
	body[p++] = 0x00;
	body[p++] = 0x03;
	body[p++] = 0x02;
	body[p++] = (uint8_t)(tls_ver >> 8);
	body[p++] = (uint8_t)(tls_ver & 0xff);
	// supported_groups: x25519
	body[p++] = 0x00;
	body[p++] = 0x0a;
	body[p++] = 0x00;
	body[p++] = 0x04;
	body[p++] = 0x00;
	body[p++] = 0x02;
	body[p++] = 0x00;
	body[p++] = 0x1d;
	// signature_algorithms: ecdsa_secp256r1_sha256
	body[p++] = 0x00;
	body[p++] = 0x0d;
	body[p++] = 0x00;
	body[p++] = 0x04;
	body[p++] = 0x00;
	body[p++] = 0x02;
	body[p++] = 0x04;
	body[p++] = 0x03;
	if (with_x25519_share) {
		body[p++] = 0x00;
		body[p++] = 0x33;
		body[p++] = 0x00;
		body[p++] = 38;
		body[p++] = 0x00;
		body[p++] = 36;
		body[p++] = 0x00;
		body[p++] = 0x1d;
		body[p++] = 0x00;
		body[p++] = 32;
		memset(body + p, 0x33, 32);
		p += 32;
	}
	if (with_early_data) {
		body[p++] = 0x00;
		body[p++] = 0x2a;
		body[p++] = 0x00;
		body[p++] = 0x00;
	}
	if (sni) {
		size_t sl = strlen(sni);
		body[p++] = 0x00;
		body[p++] = 0x00;
		body[p++] = (uint8_t)((sl + 5) >> 8);
		body[p++] = (uint8_t)(sl + 5);
		body[p++] = (uint8_t)((sl + 3) >> 8);
		body[p++] = (uint8_t)(sl + 3);
		body[p++] = 0x00;
		body[p++] = (uint8_t)(sl >> 8);
		body[p++] = (uint8_t)sl;
		memcpy(body + p, sni, sl);
		p += sl;
	}
	if (alpn) {
		size_t al = strlen(alpn);
		body[p++] = 0x00;
		body[p++] = 0x10;
		body[p++] = (uint8_t)((al + 3) >> 8);
		body[p++] = (uint8_t)(al + 3);
		body[p++] = (uint8_t)((al + 1) >> 8);
		body[p++] = (uint8_t)(al + 1);
		body[p++] = (uint8_t)al;
		memcpy(body + p, alpn, al);
		p += al;
	}
	size_t exts_len = p - ext_start;
	body[ext_len_pos] = (uint8_t)(exts_len >> 8);
	body[ext_len_pos + 1] = (uint8_t)exts_len;
	size_t hs_len = 4 + p;
	CHECK(5 + hs_len <= cap, "ch buf");
	out[0] = 0x16;
	out[1] = 0x03;
	out[2] = 0x01;
	out[3] = (uint8_t)(hs_len >> 8);
	out[4] = (uint8_t)hs_len;
	out[5] = 0x01;
	out[6] = (uint8_t)(p >> 16);
	out[7] = (uint8_t)(p >> 8);
	out[8] = (uint8_t)p;
	memcpy(out + 9, body, p);
	return 5 + hs_len;
}

static void test_inspect_ch(void) {
	uint8_t ch[1024];
	hw_tls13_tcp_ch_info info;
	static const char *const srv_alpn[] = {"h2", "http/1.1"};

	size_t n = build_std_ch(ch, sizeof ch, 0x0304, HW_TLS_CIPHER_CHACHA20, 1, 0, "edge.test", "http/1.1");
	CHECK_EQ(hw_tls13_tcp_inspect_ch(ch, n, srv_alpn, 2, 1, &info), 1);
	CHECK_EQ(info.chosen_cipher, HW_TLS_CIPHER_CHACHA20);
	CHECK_EQ(info.has_sni, 1);
	CHECK_STR(info.sni, "edge.test");
	CHECK_EQ(info.has_alpn, 1);
	CHECK_STR(info.alpn, "http/1.1");

	// Every truncated prefix returns 0 (incomplete).
	for (size_t cut = 0; cut < n; cut++) {
		CHECK_EQ(hw_tls13_tcp_inspect_ch(ch, cut, srv_alpn, 2, 1, &info), 0);
	}

	// Unmatched ALPN returns -1 (fallback).
	CHECK_EQ(hw_tls13_tcp_inspect_ch(ch, n, srv_alpn, 1, 1, &info), -1);

	// No ALPN allowed vs disallowed.
	n = build_std_ch(ch, sizeof ch, 0x0304, HW_TLS_CIPHER_CHACHA20, 1, 0, NULL, NULL);
	CHECK_EQ(hw_tls13_tcp_inspect_ch(ch, n, srv_alpn, 2, 1, &info), 1);
	CHECK_EQ(info.has_alpn, 0);
	CHECK_EQ(hw_tls13_tcp_inspect_ch(ch, n, srv_alpn, 2, 0, &info), -1);

	// TLS 1.2, missing X25519/P-256 share, and early_data return -1; AES-256-GCM returns 1 natively.
	n = build_std_ch(ch, sizeof ch, 0x0303, HW_TLS_CIPHER_CHACHA20, 1, 0, "a.test", "http/1.1");
	CHECK_EQ(hw_tls13_tcp_inspect_ch(ch, n, srv_alpn, 2, 1, &info), -1);
	n = build_std_ch(ch, sizeof ch, 0x0304, HW_TLS_CIPHER_AES256GCM, 1, 0, "a.test", "http/1.1");
	CHECK_EQ(hw_tls13_tcp_inspect_ch(ch, n, srv_alpn, 2, 1, &info), 1);
	CHECK_EQ(info.chosen_cipher, HW_TLS_CIPHER_AES256GCM);
	CHECK_EQ(info.chosen_group, 0x001d);
	n = build_std_ch(ch, sizeof ch, 0x0304, HW_TLS_CIPHER_CHACHA20, 0, 0, "a.test", "http/1.1");
	CHECK_EQ(hw_tls13_tcp_inspect_ch(ch, n, srv_alpn, 2, 1, &info), -1);
	n = build_std_ch(ch, sizeof ch, 0x0304, HW_TLS_CIPHER_CHACHA20, 1, 1, "a.test", "http/1.1");
	CHECK_EQ(hw_tls13_tcp_inspect_ch(ch, n, srv_alpn, 2, 1, &info), -1);

	// P-256-only ClientHello (group 0x0017, 65-byte uncompressed key_share) returns 1 natively.
	uint8_t p256_ch[512];
	size_t pp = 0;
	p256_ch[pp++] = 0x03;
	p256_ch[pp++] = 0x03;
	memset(p256_ch + pp, 0x11, 32);
	pp += 32;
	p256_ch[pp++] = 0; // empty sid
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x02;
	p256_ch[pp++] = 0x13;
	p256_ch[pp++] = 0x02; // TLS_AES_256_GCM_SHA384
	p256_ch[pp++] = 0x01;
	p256_ch[pp++] = 0x00;
	size_t pe_pos = pp;
	pp += 2;
	size_t pe_start = pp;
	// supported_versions: 0x0304
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x2b;
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x03;
	p256_ch[pp++] = 0x02;
	p256_ch[pp++] = 0x03;
	p256_ch[pp++] = 0x04;
	// supported_groups: P-256 (0x0017)
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x0a;
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x04;
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x02;
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x17;
	// signature_algorithms: ecdsa_secp256r1_sha256
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x0d;
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x04;
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x02;
	p256_ch[pp++] = 0x04;
	p256_ch[pp++] = 0x03;
	// key_share: P-256 65-byte uncompressed point
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x33;
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 71;
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 69;
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 0x17;
	p256_ch[pp++] = 0x00;
	p256_ch[pp++] = 65;
	p256_ch[pp++] = 0x04;
	memset(p256_ch + pp, 0x44, 64);
	pp += 64;
	size_t pe_len = pp - pe_start;
	p256_ch[pe_pos] = (uint8_t)(pe_len >> 8);
	p256_ch[pe_pos + 1] = (uint8_t)pe_len;
	size_t hs_len = 4 + pp;
	ch[0] = 0x16;
	ch[1] = 0x03;
	ch[2] = 0x01;
	ch[3] = (uint8_t)(hs_len >> 8);
	ch[4] = (uint8_t)hs_len;
	ch[5] = 0x01;
	ch[6] = (uint8_t)(pp >> 16);
	ch[7] = (uint8_t)(pp >> 8);
	ch[8] = (uint8_t)pp;
	memcpy(ch + 9, p256_ch, pp);
	CHECK_EQ(hw_tls13_tcp_inspect_ch(ch, 5 + hs_len, srv_alpn, 2, 1, &info), 1);
	CHECK_EQ(info.chosen_cipher, HW_TLS_CIPHER_AES256GCM);
	CHECK_EQ(info.chosen_group, 0x0017);

	// X25519MLKEM768 (0x11ec, 1216-byte client share) returns 1 natively with chosen_group == 0x11ec.
	uint8_t pq_ch[1400], pq_rec[1420];
	size_t qp = 0;
	pq_ch[qp++] = 0x03;
	pq_ch[qp++] = 0x03;
	memset(pq_ch + qp, 0x22, 32);
	qp += 32;
	pq_ch[qp++] = 0;
	pq_ch[qp++] = 0x00;
	pq_ch[qp++] = 0x02;
	pq_ch[qp++] = 0x13;
	pq_ch[qp++] = 0x02; // TLS_AES_256_GCM_SHA384
	pq_ch[qp++] = 0x01;
	pq_ch[qp++] = 0x00;
	size_t qe_pos = qp;
	qp += 2;
	size_t qe_start = qp;
	// supported_versions: 0x0304
	pq_ch[qp++] = 0x00;
	pq_ch[qp++] = 0x2b;
	pq_ch[qp++] = 0x00;
	pq_ch[qp++] = 0x03;
	pq_ch[qp++] = 0x02;
	pq_ch[qp++] = 0x03;
	pq_ch[qp++] = 0x04;
	// supported_groups: X25519MLKEM768 (0x11ec)
	pq_ch[qp++] = 0x00;
	pq_ch[qp++] = 0x0a;
	pq_ch[qp++] = 0x00;
	pq_ch[qp++] = 0x04;
	pq_ch[qp++] = 0x00;
	pq_ch[qp++] = 0x02;
	pq_ch[qp++] = 0x11;
	pq_ch[qp++] = 0xec;
	// signature_algorithms: ecdsa_secp256r1_sha256
	pq_ch[qp++] = 0x00;
	pq_ch[qp++] = 0x0d;
	pq_ch[qp++] = 0x00;
	pq_ch[qp++] = 0x04;
	pq_ch[qp++] = 0x00;
	pq_ch[qp++] = 0x02;
	pq_ch[qp++] = 0x04;
	pq_ch[qp++] = 0x03;
	// key_share: X25519MLKEM768 (1216 B)
	uint16_t ks_list_len = 2 + 2 + 1216;
	uint16_t ks_ext_len = 2 + ks_list_len;
	pq_ch[qp++] = 0x00;
	pq_ch[qp++] = 0x33;
	pq_ch[qp++] = (uint8_t)(ks_ext_len >> 8);
	pq_ch[qp++] = (uint8_t)ks_ext_len;
	pq_ch[qp++] = (uint8_t)(ks_list_len >> 8);
	pq_ch[qp++] = (uint8_t)ks_list_len;
	pq_ch[qp++] = 0x11;
	pq_ch[qp++] = 0xec;
	pq_ch[qp++] = (uint8_t)(1216 >> 8);
	pq_ch[qp++] = (uint8_t)(1216 & 0xff);
	memset(pq_ch + qp, 0x55, 1216);
	qp += 1216;
	size_t qe_len = qp - qe_start;
	pq_ch[qe_pos] = (uint8_t)(qe_len >> 8);
	pq_ch[qe_pos + 1] = (uint8_t)qe_len;
	size_t qhs_len = 4 + qp;
	pq_rec[0] = 0x16;
	pq_rec[1] = 0x03;
	pq_rec[2] = 0x01;
	pq_rec[3] = (uint8_t)(qhs_len >> 8);
	pq_rec[4] = (uint8_t)qhs_len;
	pq_rec[5] = 0x01;
	pq_rec[6] = (uint8_t)(qp >> 16);
	pq_rec[7] = (uint8_t)(qp >> 8);
	pq_rec[8] = (uint8_t)qp;
	memcpy(pq_rec + 9, pq_ch, qp);
	CHECK_EQ(hw_tls13_tcp_inspect_ch(pq_rec, 5 + qhs_len, srv_alpn, 2, 1, &info), 1);
	CHECK_EQ(info.chosen_cipher, HW_TLS_CIPHER_AES256GCM);
	CHECK_EQ(info.chosen_group, 0x11ec);
}

typedef struct {
	int listen_fd;
	int failed;
	size_t first_len;
	size_t second_len;
	uint8_t first_buf[16384];
	uint8_t second_buf[128];
	hw_tls13_tcp_ktls_info ktls_after_hs;
	hw_tls13_tcp_ktls_info ktls_after_read1;
	int pending_after_hs;
	pthread_mutex_t mu;
	pthread_cond_t cv;
	int srv_sent_flight;
	int cli_sent_fin_and_app;
} pipe_ctx;

static int set_nb_fd(int fd) {
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl < 0) return -1;
	return fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static void *pipe_server_thread(void *arg) {
	pipe_ctx *ctx = arg;
	int fd = accept_wait(ctx->listen_fd, 5000);
	if (fd < 0 || set_nb_fd(fd) != 0) {
		ctx->failed = 1;
		return NULL;
	}
	static const char *const alpn[] = {"wisp-v2"};
	hw_tls13_tcp_config cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.is_server = 1;
	cfg.enable_ktls = 1;
	cfg.chain = &g_cert;
	cfg.chain_len = 1;
	cfg.key = g_priv;
	cfg.alpn = alpn;
	cfg.alpn_count = 1;

	hw_tls13_tcp *s = hw_tls13_tcp_new(fd, &cfg);
	if (!s) {
		close(fd);
		ctx->failed = 2;
		return NULL;
	}

	// Drive until ClientHello is consumed and ServerHello..Finished is flushed.
	for (int iter = 0; iter < 500; iter++) {
		int rc = hw_tls13_tcp_handshake(s);
		if (rc == 0) break;
		if (rc != HW_TLS13_TCP_AGAIN) {
			ctx->failed = 3;
			hw_tls13_tcp_free(s);
			close(fd);
			return NULL;
		}
		if (hw_tls13_tcp_cipher(s) != 0 && !hw_tls13_tcp_want_write(s)) break;
		usleep(1000);
	}

	pthread_mutex_lock(&ctx->mu);
	ctx->srv_sent_flight = 1;
	pthread_cond_signal(&ctx->cv);
	while (!ctx->cli_sent_fin_and_app) pthread_cond_wait(&ctx->cv, &ctx->mu);
	pthread_mutex_unlock(&ctx->mu);

	// Now Finished + first app record are already queued together in the kernel recv buffer.
	int hr = HW_TLS13_TCP_AGAIN;
	for (int iter = 0; iter < 500 && hr == HW_TLS13_TCP_AGAIN; iter++) {
		hr = hw_tls13_tcp_handshake(s);
		if (hr == HW_TLS13_TCP_AGAIN) usleep(1000);
	}
	if (hr != 0) {
		ctx->failed = 4;
		hw_tls13_tcp_free(s);
		close(fd);
		return NULL;
	}
	(void)hw_tls13_tcp_get_ktls_info(s, &ctx->ktls_after_hs);
	ctx->pending_after_hs = hw_tls13_tcp_has_pending_rx(s);

	size_t got = 0;
	for (int iter = 0; iter < 2000 && got < ctx->first_len; iter++) {
		ssize_t n = hw_tls13_tcp_read(s, ctx->first_buf + got, ctx->first_len - got);
		if (n > 0) got += (size_t)n;
		else if (n == HW_TLS13_TCP_AGAIN) usleep(1000);
		else {
			ctx->failed = 5;
			break;
		}
	}
	(void)hw_tls13_tcp_get_ktls_info(s, &ctx->ktls_after_read1);
	if (got != ctx->first_len) ctx->failed = 6;

	size_t got2 = 0;
	for (int iter = 0; iter < 2000 && got2 < ctx->second_len; iter++) {
		ssize_t n = hw_tls13_tcp_read(s, ctx->second_buf + got2, ctx->second_len - got2);
		if (n > 0) got2 += (size_t)n;
		else if (n == HW_TLS13_TCP_AGAIN) usleep(1000);
		else {
			ctx->failed = 7;
			break;
		}
	}
	if (got2 != ctx->second_len) ctx->failed = 8;

	(void)hw_tls13_tcp_shutdown(s);
	hw_tls13_tcp_free(s);
	close(fd);
	return NULL;
}

static void run_pipelined_case(size_t first_len) {
	init_fixture_cert();
	int ktls_avail = hw_tls13_tcp_probe_ktls(NULL, NULL);
	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0 && port > 0, "listen tcp");

	pipe_ctx ctx;
	memset(&ctx, 0, sizeof ctx);
	ctx.listen_fd = lfd;
	ctx.first_len = first_len;
	static const char msg2[] = "after-ktls-rx-handoff";
	ctx.second_len = sizeof msg2 - 1;
	pthread_mutex_init(&ctx.mu, NULL);
	pthread_cond_init(&ctx.cv, NULL);

	pthread_t th;
	CHECK(pthread_create(&th, NULL, pipe_server_thread, &ctx) == 0, "pthread_create");

	int cfd = hw_connect_tcp("127.0.0.1", port, 3000);
	CHECK(cfd >= 0, "connect tcp");
	int one = 1;
	(void)setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	static const char *const alpn[] = {"wisp-v2"};
	hw_tls13_tcp_config ccfg;
	memset(&ccfg, 0, sizeof ccfg);
	ccfg.is_server = 0;
	ccfg.enable_ktls = 0;
	ccfg.alpn = alpn;
	ccfg.alpn_count = 1;
	ccfg.server_name = "localhost";
	ccfg.pin_sha256 = g_pin;

	hw_tls13_tcp *c = hw_tls13_tcp_new(cfd, &ccfg);
	CHECK(c != NULL, "client new");
	CHECK(hw_tls13_tcp_handshake(c) == 0, "client handshake");

	uint8_t *tx1 = malloc(first_len);
	CHECK(tx1 != NULL, "malloc tx1");
	for (size_t i = 0; i < first_len; i++) tx1[i] = (uint8_t)((i * 53u + 11u) & 0xffu);
	CHECK(write_all(c, tx1, first_len) == 0, "client write first_len=%zu", first_len);

	pthread_mutex_lock(&ctx.mu);
	ctx.cli_sent_fin_and_app = 1;
	pthread_cond_signal(&ctx.cv);
	pthread_mutex_unlock(&ctx.mu);

	// Small pause so second record arrives separately after server finishes reading first_len.
	usleep(10000);
	CHECK(write_all(c, (const uint8_t *)msg2, sizeof msg2 - 1) == 0, "client write msg2");
	(void)hw_tls13_tcp_shutdown(c);
	hw_tls13_tcp_free(c);
	close(cfd);

	pthread_join(th, NULL);
	close(lfd);
	pthread_mutex_destroy(&ctx.mu);
	pthread_cond_destroy(&ctx.cv);

	CHECK_EQ(ctx.failed, 0);
	CHECK(memcmp(ctx.first_buf, tx1, first_len) == 0, "first_len=%zu payload mismatch", first_len);
	CHECK(memcmp(ctx.second_buf, msg2, sizeof msg2 - 1) == 0, "second payload mismatch");
	if (ktls_avail) {
		CHECK_EQ(ctx.ktls_after_hs.tx_enabled, 1);
		if (first_len < 3000) {
			CHECK_EQ(ctx.ktls_after_hs.rx_enabled, 1);
			CHECK_EQ(ctx.ktls_after_hs.rx_errno, 0);
			CHECK_EQ(ctx.pending_after_hs, 1);
		} else {
			CHECK_EQ(ctx.ktls_after_hs.rx_enabled, 0);
			CHECK_EQ(ctx.ktls_after_hs.rx_errno, EAGAIN);
		}
		CHECK_EQ(ctx.ktls_after_read1.rx_enabled, 1);
		CHECK_EQ(ctx.ktls_after_read1.rx_errno, 0);
	}
	free(tx1);
}

static void test_loopback_pipelined_finished_app(void) {
	// Small complete record coalesced with Finished (drains into rx_plain before TLS_RX).
	run_pipelined_case(128);
	// Large 16 KiB record coalesced with Finished (truncated at 4 KiB handshake rx_wire cap,
	// defers TLS_RX until hw_tls13_tcp_read drains rx_wire to zero).
	run_pipelined_case(HW_TLS13_TCP_MAX_PLAINTEXT);
}

int main(void) {
	RUN(test_record_layer_both_ciphers);
	RUN(test_ktls_probe);
	RUN(test_loopback_userspace_echo);
	RUN(test_loopback_ktls_fallback_echo);
	RUN(test_loopback_pipelined_finished_app);
	RUN(test_bad_pin_rejected);
	RUN(test_inspect_ch);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
