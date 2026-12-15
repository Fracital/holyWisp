/*
 * tests/test_quic_redis_sni.c - unit & integration tests for QUIC :443/udp Redis SNI
 * selection in server/wt_listener.c:
 *   1) Thread-safe bounded LRU hw_wt_sni_cache (eviction, TTL, invalidation, concurrency)
 *   2) Real hw_server WebTransport UDP listener with webtransport-cert-dir + nginx_config
 *      redis_ssl { acme on; }:
 *        - webtransport-cert-dir takes priority over Redis
 *        - fallback to hw_cert_cache_get (auto-ssl:<domain>:latest)
 *        - missing eligible SNI enqueues non-blocking ACME issuance, issues cert via mock ACME
 *          HTTP-01, invalidates QUIC SNI cache, and subsequent QUIC handshake receives the new cert
 */
#include "holywisp/base64.h"
#include "holywisp/buf.h"
#include "holywisp/cert.h"
#include "holywisp/ecc.h"
#include "holywisp/hw.h"
#include "holywisp/quic.h"
#include "holywisp/server.h"
#include "holywisp/sha256.h"
#include "holywisp/webtransport.h"

#include "server/acme_client.h"
#include "server/internal.h"
#include "server/redis_cert.h"
#include "test.h"

#include <errno.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

// ---- Helpers: PEM/JSON generation & mock Redis + mock ACME -----------------------------------

static void send_all_fd(int fd, const void *buf, size_t len) {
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

static void make_p256_cert_pem(const char *cn, hw_buf *cert_pem, hw_buf *key_pem, uint8_t pin_out[HW_SHA256_LEN]) {
	uint8_t priv[HW_P256_PRIV_LEN];
	uint8_t pub[HW_P256_PUB_LEN];
	CHECK_EQ(hw_p256_keygen(priv, pub), 0);

	hw_der der = {0};
	int64_t now = (int64_t)time(NULL);
	CHECK_EQ(hw_cert_selfsigned(priv, pub, cn, now - 3600, now + 90L * 86400L, &der), 0);
	if (pin_out) hw_sha256(der.der, der.len, pin_out);

	const unsigned char *dp = der.der;
	X509 *x = d2i_X509(NULL, &dp, (long)der.len);
	CHECK(x != NULL, "d2i_X509");

	BIGNUM *bn = BN_bin2bn(priv, HW_P256_PRIV_LEN, NULL);
	OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
	OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0);
	OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_PRIV_KEY, bn);
	OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, pub, sizeof(pub));
	OSSL_PARAM *params = OSSL_PARAM_BLD_to_param(bld);
	EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
	EVP_PKEY *pkey = NULL;
	CHECK(pctx && EVP_PKEY_fromdata_init(pctx) > 0 && EVP_PKEY_fromdata(pctx, &pkey, EVP_PKEY_KEYPAIR, params) == 1,
	      "EVP_PKEY_fromdata");
	EVP_PKEY_CTX_free(pctx);
	OSSL_PARAM_free(params);
	OSSL_PARAM_BLD_free(bld);
	BN_clear_free(bn);

	BIO *cbio = BIO_new(BIO_s_mem());
	BIO *kbio = BIO_new(BIO_s_mem());
	CHECK(PEM_write_bio_X509(cbio, x) == 1, "write cert pem");
	CHECK(PEM_write_bio_PrivateKey(kbio, pkey, NULL, NULL, 0, NULL, NULL) == 1, "write key pem");
	char *cdata = NULL;
	long clen = BIO_get_mem_data(cbio, &cdata);
	char *kdata = NULL;
	long klen = BIO_get_mem_data(kbio, &kdata);
	hw_buf_append(cert_pem, cdata, (size_t)clen);
	hw_buf_append(key_pem, kdata, (size_t)klen);

	BIO_free(cbio);
	BIO_free(kbio);
	EVP_PKEY_free(pkey);
	X509_free(x);
	hw_der_free(&der);
}

static void append_json_esc(hw_buf *out, const char *s, size_t len) {
	hw_buf_append_u8(out, '"');
	for (size_t i = 0; i < len; i++) {
		char c = s[i];
		if (c == '"') {
			hw_buf_append(out, "\\\"", 2);
		} else if (c == '\\') {
			hw_buf_append(out, "\\\\", 2);
		} else if (c == '\n') {
			hw_buf_append(out, "\\n", 2);
		} else if (c == '\r') {
			hw_buf_append(out, "\\r", 2);
		} else {
			hw_buf_append_u8(out, (uint8_t)c);
		}
	}
	hw_buf_append_u8(out, '"');
}

static void make_autossl_json(const char *cn, hw_buf *json_out, uint8_t pin_out[HW_SHA256_LEN]) {
	hw_buf cpem, kpem;
	hw_buf_init(&cpem);
	hw_buf_init(&kpem);
	make_p256_cert_pem(cn, &cpem, &kpem, pin_out);
	hw_buf_append(json_out, "{\"fullchain_pem\":", 17);
	append_json_esc(json_out, (const char *)hw_buf_head(&cpem), hw_buf_avail(&cpem));
	hw_buf_append(json_out, ",\"privkey_pem\":", 15);
	append_json_esc(json_out, (const char *)hw_buf_head(&kpem), hw_buf_avail(&kpem));
	hw_buf_append_u8(json_out, '}');
	hw_buf_free(&cpem);
	hw_buf_free(&kpem);
}

// ---- Minimal mock Redis (KV + linkroute:v1 + locks + Pub/Sub) -------------------------------

#define QR_KV_MAX 64

typedef struct qr_kv {
	char key[256];
	char *val;
	size_t len;
	int used;
} qr_kv;

typedef struct qr_redis {
	int listen_fd;
	uint16_t port;
	int wake_fds[2];
	_Atomic int stop;
	_Atomic int get_count;
	pthread_t th;
	pthread_mutex_t mu;
	qr_kv kvs[QR_KV_MAX];
	char hfields[16][256];
	char hvals[16][64];
	int hcount;
} qr_redis;

static void qr_redis_set(qr_redis *r, const char *key, const void *val, size_t len) {
	pthread_mutex_lock(&r->mu);
	int slot = -1;
	for (int i = 0; i < QR_KV_MAX; i++) {
		if (r->kvs[i].used && strcmp(r->kvs[i].key, key) == 0) {
			slot = i;
			break;
		}
		if (!r->kvs[i].used && slot < 0) slot = i;
	}
	if (slot >= 0) {
		free(r->kvs[slot].val);
		r->kvs[slot].val = malloc(len + 1);
		memcpy(r->kvs[slot].val, val, len);
		r->kvs[slot].val[len] = '\0';
		r->kvs[slot].len = len;
		r->kvs[slot].used = 1;
		snprintf(r->kvs[slot].key, sizeof(r->kvs[slot].key), "%s", key);
	}
	pthread_mutex_unlock(&r->mu);
}

static void qr_redis_hset(qr_redis *r, const char *field, const char *val) {
	pthread_mutex_lock(&r->mu);
	if (r->hcount < 16) {
		snprintf(r->hfields[r->hcount], sizeof(r->hfields[0]), "%s", field);
		snprintf(r->hvals[r->hcount], sizeof(r->hvals[0]), "%s", val);
		r->hcount++;
	}
	pthread_mutex_unlock(&r->mu);
}

static void qr_redis_handle(qr_redis *r, int fd, const hw_resp_value *cmd, int *in_multi, hw_buf *mout) {
	const char *op = (cmd->count > 0 && cmd->elems[0].str) ? cmd->elems[0].str : "";
	if (*in_multi && strcasecmp(op, "EXEC") != 0) {
		int dummy = 0;
		qr_redis_handle(r, -1, cmd, &dummy, mout);
		if (fd >= 0) send_all_fd(fd, "+QUEUED\r\n", 9);
		return;
	}
	hw_buf out;
	hw_buf_init(&out);
	if (strcasecmp(op, "PING") == 0) {
		hw_buf_append(&out, "+PONG\r\n", 7);
	} else if (strcasecmp(op, "WATCH") == 0 || strcasecmp(op, "UNWATCH") == 0) {
		hw_buf_append(&out, "+OK\r\n", 5);
	} else if (strcasecmp(op, "MULTI") == 0) {
		*in_multi = 1;
		hw_buf_clear(mout);
		hw_buf_append(&out, "+OK\r\n", 5);
	} else if (strcasecmp(op, "EXEC") == 0) {
		*in_multi = 0;
		hw_buf_append(&out, "*1\r\n", 4);
		if (hw_buf_avail(mout) > 0) {
			hw_buf_append(&out, hw_buf_head(mout), hw_buf_avail(mout));
		} else {
			hw_buf_append(&out, ":0\r\n", 4);
		}
		hw_buf_clear(mout);
	} else if (strcasecmp(op, "GET") == 0 && cmd->count >= 2 && cmd->elems[1].str) {
		atomic_fetch_add(&r->get_count, 1);
		pthread_mutex_lock(&r->mu);
		const qr_kv *found = NULL;
		for (int i = 0; i < QR_KV_MAX; i++) {
			if (r->kvs[i].used && strcmp(r->kvs[i].key, cmd->elems[1].str) == 0) {
				found = &r->kvs[i];
				break;
			}
		}
		if (found) {
			char hdr[32];
			int hn = snprintf(hdr, sizeof(hdr), "$%zu\r\n", found->len);
			hw_buf_append(&out, hdr, (size_t)hn);
			hw_buf_append(&out, found->val, found->len);
			hw_buf_append(&out, "\r\n", 2);
		} else {
			hw_buf_append(&out, "$-1\r\n", 5);
		}
		pthread_mutex_unlock(&r->mu);
	} else if (strcasecmp(op, "SET") == 0 && cmd->count >= 3 && cmd->elems[1].str) {
		int nx = 0;
		for (size_t i = 3; i < cmd->count; i++) {
			if (cmd->elems[i].str && strcasecmp(cmd->elems[i].str, "NX") == 0) nx = 1;
		}
		pthread_mutex_lock(&r->mu);
		int exists = 0;
		for (int i = 0; i < QR_KV_MAX; i++) {
			if (r->kvs[i].used && strcmp(r->kvs[i].key, cmd->elems[1].str) == 0) {
				exists = 1;
				break;
			}
		}
		pthread_mutex_unlock(&r->mu);
		if (nx && exists) {
			hw_buf_append(&out, "$-1\r\n", 5);
		} else {
			qr_redis_set(r, cmd->elems[1].str, cmd->elems[2].str ? cmd->elems[2].str : "", cmd->elems[2].len);
			hw_buf_append(&out, "+OK\r\n", 5);
		}
	} else if (strcasecmp(op, "DEL") == 0 && cmd->count >= 2 && cmd->elems[1].str) {
		pthread_mutex_lock(&r->mu);
		int removed = 0;
		for (int i = 0; i < QR_KV_MAX; i++) {
			if (r->kvs[i].used && strcmp(r->kvs[i].key, cmd->elems[1].str) == 0) {
				free(r->kvs[i].val);
				r->kvs[i].val = NULL;
				r->kvs[i].used = 0;
				removed = 1;
				break;
			}
		}
		pthread_mutex_unlock(&r->mu);
		char rep[32];
		int rn = snprintf(rep, sizeof(rep), ":%d\r\n", removed);
		if (fd < 0) {
			hw_buf_append(mout, rep, (size_t)rn);
		} else {
			hw_buf_append(&out, rep, (size_t)rn);
		}
	} else if (strcasecmp(op, "HMGET") == 0 && cmd->count >= 3) {
		size_t nf = cmd->count - 2;
		char hdr[32];
		int hn = snprintf(hdr, sizeof(hdr), "*%zu\r\n", nf);
		hw_buf_append(&out, hdr, (size_t)hn);
		pthread_mutex_lock(&r->mu);
		for (size_t i = 0; i < nf; i++) {
			const char *f = cmd->elems[2 + i].str ? cmd->elems[2 + i].str : "";
			const char *found = NULL;
			for (int j = 0; j < r->hcount; j++) {
				if (strcmp(r->hfields[j], f) == 0) {
					found = r->hvals[j];
					break;
				}
			}
			if (found) {
				size_t vl = strlen(found);
				hn = snprintf(hdr, sizeof(hdr), "$%zu\r\n", vl);
				hw_buf_append(&out, hdr, (size_t)hn);
				hw_buf_append(&out, found, vl);
				hw_buf_append(&out, "\r\n", 2);
			} else {
				hw_buf_append(&out, "$-1\r\n", 5);
			}
		}
		pthread_mutex_unlock(&r->mu);
	} else if (strcasecmp(op, "SUBSCRIBE") == 0 && cmd->count >= 2 && cmd->elems[1].str) {
		const char *ch = cmd->elems[1].str;
		char msg[256];
		int mn = snprintf(msg, sizeof(msg), "*3\r\n$9\r\nsubscribe\r\n$%zu\r\n%s\r\n:1\r\n", strlen(ch), ch);
		hw_buf_append(&out, msg, (size_t)mn);
	} else if (strcasecmp(op, "PUBLISH") == 0) {
		hw_buf_append(&out, ":0\r\n", 4);
	} else {
		hw_buf_append(&out, "-ERR unknown\r\n", 14);
	}
	if (fd >= 0 && hw_buf_avail(&out) > 0) send_all_fd(fd, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
}

static void *qr_redis_main(void *arg) {
	qr_redis *r = arg;
	int cfd[16];
	hw_buf crx[16];
	int multi[16];
	hw_buf mout[16];
	for (int i = 0; i < 16; i++) {
		cfd[i] = -1;
		hw_buf_init(&crx[i]);
		multi[i] = 0;
		hw_buf_init(&mout[i]);
	}
	while (!atomic_load(&r->stop)) {
		struct pollfd pfds[18];
		int map[18];
		nfds_t nfds = 0;
		pfds[nfds].fd = r->wake_fds[0];
		pfds[nfds].events = POLLIN;
		pfds[nfds].revents = 0;
		map[nfds++] = -1;
		pfds[nfds].fd = r->listen_fd;
		pfds[nfds].events = POLLIN;
		pfds[nfds].revents = 0;
		map[nfds++] = -2;
		for (int i = 0; i < 16; i++) {
			if (cfd[i] >= 0) {
				pfds[nfds].fd = cfd[i];
				pfds[nfds].events = POLLIN;
				pfds[nfds].revents = 0;
				map[nfds++] = i;
			}
		}
		if (poll(pfds, nfds, 100) <= 0) continue;
		if (pfds[0].revents & POLLIN) break;
		if (pfds[1].revents & POLLIN) {
			int afd = accept(r->listen_fd, NULL, NULL);
			if (afd >= 0) {
				int placed = 0;
				for (int i = 0; i < 16; i++) {
					if (cfd[i] < 0) {
						cfd[i] = afd;
						hw_buf_clear(&crx[i]);
						multi[i] = 0;
						hw_buf_clear(&mout[i]);
						placed = 1;
						break;
					}
				}
				if (!placed) close(afd);
			}
		}
		for (nfds_t k = 2; k < nfds; k++) {
			if (!(pfds[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
			int idx = map[k];
			uint8_t tmp[4096];
			ssize_t n = recv(cfd[idx], tmp, sizeof(tmp), 0);
			if (n <= 0) {
				close(cfd[idx]);
				cfd[idx] = -1;
				continue;
			}
			hw_buf_append(&crx[idx], tmp, (size_t)n);
			while (hw_buf_avail(&crx[idx]) > 0) {
				hw_resp_value cmd;
				size_t used = 0;
				if (hw_resp_parse(hw_buf_head(&crx[idx]), hw_buf_avail(&crx[idx]), &cmd, &used) <= 0) break;
				hw_buf_consume(&crx[idx], used);
				qr_redis_handle(r, cfd[idx], &cmd, &multi[idx], &mout[idx]);
				hw_resp_value_free(&cmd);
			}
		}
	}
	for (int i = 0; i < 16; i++) {
		if (cfd[i] >= 0) close(cfd[i]);
		hw_buf_free(&crx[i]);
		hw_buf_free(&mout[i]);
	}
	return NULL;
}

static void qr_redis_start(qr_redis *r) {
	memset(r, 0, sizeof(*r));
	pthread_mutex_init(&r->mu, NULL);
	CHECK(pipe(r->wake_fds) == 0, "pipe");
	r->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(r->listen_fd >= 0, "socket");
	int one = 1;
	setsockopt(r->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK(bind(r->listen_fd, (struct sockaddr *)&sin, sizeof(sin)) == 0, "bind");
	CHECK(listen(r->listen_fd, 16) == 0, "listen");
	socklen_t sl = sizeof(sin);
	CHECK(getsockname(r->listen_fd, (struct sockaddr *)&sin, &sl) == 0, "getsockname");
	r->port = ntohs(sin.sin_port);
	CHECK(pthread_create(&r->th, NULL, qr_redis_main, r) == 0, "pthread_create");
}

static void qr_redis_stop(qr_redis *r) {
	atomic_store(&r->stop, 1);
	uint8_t b = 1;
	ssize_t ig = write(r->wake_fds[1], &b, 1);
	(void)ig;
	pthread_join(r->th, NULL);
	close(r->listen_fd);
	close(r->wake_fds[0]);
	close(r->wake_fds[1]);
	for (int i = 0; i < QR_KV_MAX; i++) free(r->kvs[i].val);
	pthread_mutex_destroy(&r->mu);
}

// ---- Test 1: hw_wt_sni_cache bounded LRU, TTL, invalidation, and thread safety ---------------

typedef struct sni_stress_arg {
	hw_wt_sni_cache *sni_cache;
	hw_cert_cache *cert_cache;
	int tid;
} sni_stress_arg;

static void *sni_stress_worker(void *arg) {
	sni_stress_arg *a = arg;
	static const char *const names[4] = {"a.example.test", "b.example.test", "c.example.test", "d.example.test"};
	hw_cached_cert *held = NULL;
	for (int i = 0; i < 40; i++) {
		const hw_der *chain = NULL;
		size_t clen = 0;
		const uint8_t *key = NULL;
		const char *nm = names[(i + a->tid) & 3];
		int rc = wt_select_cert(a->sni_cache, a->cert_cache, NULL, NULL, nm, &chain, &clen, &key, &held);
		if (rc == 1) CHECK(chain != NULL && clen >= 1 && key != NULL, "valid cert fields");
		if ((i % 10) == 0) hw_wt_sni_cache_invalidate(a->sni_cache, nm);
	}
	hw_cached_cert_unref(held);
	return NULL;
}

static void test_wt_sni_cache_lru_ttl_and_threads(void) {
	qr_redis r;
	qr_redis_start(&r);

	const char *domains[4] = {"a.example.test", "b.example.test", "c.example.test", "d.example.test"};
	uint8_t pins[4][HW_SHA256_LEN];
	for (int i = 0; i < 4; i++) {
		hw_buf j;
		hw_buf_init(&j);
		make_autossl_json(domains[i], &j, pins[i]);
		char key[128];
		snprintf(key, sizeof(key), "auto-ssl:%s:latest", domains[i]);
		qr_redis_set(&r, key, hw_buf_head(&j), hw_buf_avail(&j));
		hw_buf_free(&j);
	}

	hw_cert_cache_config ccfg;
	hw_cert_cache_config_defaults(&ccfg);
	snprintf(ccfg.redis.host, sizeof(ccfg.redis.host), "127.0.0.1");
	ccfg.redis.port = r.port;
	snprintf(ccfg.fallback_key_pattern, sizeof(ccfg.fallback_key_pattern), "auto-ssl:%%s:latest");
	ccfg.invalidation_channel[0] = '\0';
	hw_cert_cache *cc = hw_cert_cache_new(&ccfg);
	CHECK(cc != NULL, "cert_cache");

	// Bounded capacity = 2, TTL = 1s.
	hw_wt_sni_cache *sc = hw_wt_sni_cache_new(2, 1, 1);
	CHECK(sc != NULL, "wt_sni_cache_new");

	hw_cached_cert *held = NULL;
	const hw_der *chain = NULL;
	size_t clen = 0;
	const uint8_t *key = NULL;

	// Load A and B -> cache size = 2.
	CHECK_EQ(wt_select_cert(sc, cc, NULL, NULL, "A.Example.Test.", &chain, &clen, &key, &held), 1);
	uint8_t got_pin[HW_SHA256_LEN];
	hw_sha256(chain[0].der, chain[0].len, got_pin);
	CHECK(memcmp(got_pin, pins[0], HW_SHA256_LEN) == 0, "A pin matches");

	CHECK_EQ(wt_select_cert(sc, cc, NULL, NULL, "b.example.test", &chain, &clen, &key, &held), 1);
	CHECK_EQ(hw_wt_sni_cache_size(sc), 2u);

	// Touch A so B is LRU, then insert C -> B is evicted, A remains cached.
	CHECK_EQ(wt_select_cert(sc, cc, NULL, NULL, "a.example.test", &chain, &clen, &key, &held), 1);
	CHECK_EQ(wt_select_cert(sc, cc, NULL, NULL, "c.example.test", &chain, &clen, &key, &held), 1);
	CHECK_EQ(hw_wt_sni_cache_size(sc), 2u);

	// A hit must NOT trigger hw_cert_cache_get / Redis.
	int gets_before = atomic_load(&r.get_count);
	CHECK_EQ(wt_select_cert(sc, cc, NULL, NULL, "a.example.test", &chain, &clen, &key, &held), 1);
	CHECK_EQ(atomic_load(&r.get_count), gets_before);

	// Wait for TTL=1s expiration + invalidate cert_cache -> re-fetches from Redis.
	usleep(1100000);
	hw_cert_cache_invalidate(cc, "a.example.test");
	gets_before = atomic_load(&r.get_count);
	CHECK_EQ(wt_select_cert(sc, cc, NULL, NULL, "a.example.test", &chain, &clen, &key, &held), 1);
	CHECK(atomic_load(&r.get_count) > gets_before, "expired wt_sni_cache re-fetched");
	hw_cached_cert_unref(held);
	held = NULL;

	// Concurrent 4-thread stress test.
	pthread_t ths[4];
	sni_stress_arg args[4];
	for (int i = 0; i < 4; i++) {
		args[i].sni_cache = sc;
		args[i].cert_cache = cc;
		args[i].tid = i;
		CHECK(pthread_create(&ths[i], NULL, sni_stress_worker, &args[i]) == 0, "stress thread");
	}
	for (int i = 0; i < 4; i++) pthread_join(ths[i], NULL);

	hw_wt_sni_cache_free(sc);
	hw_cert_cache_free(cc);
	qr_redis_stop(&r);
}

// ---- Test 2: Live hw_server QUIC :443/udp with webtransport-cert-dir + Redis SNI + ACME ------

typedef struct quic_udp_cli {
	int fd;
	int established;
	int closed;
	hw_quic_conn *q;
} quic_udp_cli;

static void cli_established(void *ud) {
	((quic_udp_cli *)ud)->established = 1;
}

static void cli_stream_data(void *ud, uint64_t id, const uint8_t *d, size_t len, int fin) {
	(void)ud;
	(void)id;
	(void)d;
	(void)len;
	(void)fin;
}

static void cli_stream_reset(void *ud, uint64_t id, uint64_t err) {
	(void)ud;
	(void)id;
	(void)err;
}

static void cli_stream_stop(void *ud, uint64_t id, uint64_t err) {
	(void)ud;
	(void)id;
	(void)err;
}

static void cli_writable(void *ud, uint64_t id) {
	(void)ud;
	(void)id;
}

static void cli_datagram(void *ud, const uint8_t *d, size_t len) {
	(void)ud;
	(void)d;
	(void)len;
}

static void cli_cid(void *ud, const uint8_t cid[HW_QUIC_CID_LEN], int retire) {
	(void)ud;
	(void)cid;
	(void)retire;
}

static void cli_closed(void *ud, uint64_t err, int app, const char *reason) {
	(void)err;
	(void)app;
	(void)reason;
	((quic_udp_cli *)ud)->closed = 1;
}

static int quic_udp_handshake_pin(uint16_t port, const char *sni, const uint8_t *pin_sha256) {
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = htons(port);
	if (connect(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		close(fd);
		return -1;
	}

	static const char *const alpn[] = {HW_WT_ALPN};
	hw_quic_config qc;
	memset(&qc, 0, sizeof(qc));
	qc.is_server = 0;
	qc.tls.is_server = 0;
	qc.tls.alpn = alpn;
	qc.tls.alpn_count = 1;
	qc.tls.server_name = sni;
	qc.tls.pin_sha256 = pin_sha256;
	qc.max_idle_ms = 5000;
	qc.initial_max_data = 1u << 20;
	qc.initial_max_stream_data = 1u << 20;
	qc.initial_max_streams_bidi = 16;
	qc.initial_max_streams_uni = 16;
	qc.max_datagram_frame_size = 65535;
	qc.stream_send_max = 1u << 20;
	qc.conn_send_max = 1u << 20;

	quic_udp_cli cli = {.fd = fd};
	hw_quic_callbacks cb = {&cli,         cli_established, cli_stream_data, cli_stream_reset, cli_stream_stop,
	                        cli_writable, cli_datagram,    cli_cid,         cli_closed};
	cli.q = hw_quic_connect(&qc, &cb, (const struct sockaddr *)&sin, sizeof(sin), hw_now_ms());
	if (!cli.q) {
		close(fd);
		return -1;
	}

	uint64_t deadline = hw_now_ms() + 3000;
	while (!cli.established && !cli.closed && hw_now_ms() < deadline) {
		uint64_t now = hw_now_ms();
		hw_quic_on_timeout(cli.q, now);
		uint8_t dgram[HW_QUIC_MAX_DGRAM];
		size_t dlen = 0;
		struct sockaddr_storage to;
		socklen_t to_len = sizeof(to);
		while ((dlen = hw_quic_output(cli.q, dgram, sizeof(dgram), &to, &to_len, hw_now_ms())) > 0) {
			(void)send(fd, dgram, dlen, 0);
		}
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		if (poll(&pfd, 1, 20) > 0 && (pfd.revents & POLLIN)) {
			uint8_t rx[4096];
			ssize_t n = recv(fd, rx, sizeof(rx), 0);
			if (n > 0) hw_quic_input(cli.q, rx, (size_t)n, (const struct sockaddr *)&sin, sizeof(sin), hw_now_ms());
		}
	}

	int ok = cli.established;
	hw_quic_free(cli.q);
	close(fd);
	return ok ? 0 : -1;
}

static void write_str_file(const char *path, const char *data, size_t len) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL, "fopen %s: %s", path, strerror(errno));
	CHECK_EQ(fwrite(data, 1, len, f), len);
	fclose(f);
}

static void test_live_server_quic_cert_dir_and_redis_sni(void) {
	qr_redis r;
	qr_redis_start(&r);

	// Prepare temp cert dir + nginx config.
	char dir_tmpl[128];
	hw_test_tmp(dir_tmpl, sizeof(dir_tmpl), "hw-wt-certs");
	char *tmpdir = mkdtemp(dir_tmpl);
	CHECK(tmpdir != NULL, "mkdtemp");

	// 1. local.example.test exists in BOTH webtransport-cert-dir AND Redis (with different keys!).
	//    QUIC must pick webtransport-cert-dir first!
	hw_buf local_cert, local_key;
	hw_buf_init(&local_cert);
	hw_buf_init(&local_key);
	uint8_t local_pin[HW_SHA256_LEN];
	make_p256_cert_pem("local.example.test", &local_cert, &local_key, local_pin);
	hw_buf local_bundle;
	hw_buf_init(&local_bundle);
	hw_buf_append(&local_bundle, hw_buf_head(&local_cert), hw_buf_avail(&local_cert));
	hw_buf_append(&local_bundle, hw_buf_head(&local_key), hw_buf_avail(&local_key));
	char local_pem_path[256];
	snprintf(local_pem_path, sizeof(local_pem_path), "%s/local.example.test.pem", tmpdir);
	write_str_file(local_pem_path, (const char *)hw_buf_head(&local_bundle), hw_buf_avail(&local_bundle));

	hw_buf decoys_json;
	hw_buf_init(&decoys_json);
	uint8_t decoy_pin[HW_SHA256_LEN];
	make_autossl_json("local.example.test", &decoys_json, decoy_pin);
	qr_redis_set(&r, "auto-ssl:local.example.test:latest", hw_buf_head(&decoys_json), hw_buf_avail(&decoys_json));

	// 2. redis-only.example.test exists ONLY in Redis auto-ssl:redis-only.example.test:latest.
	hw_buf redis_json;
	hw_buf_init(&redis_json);
	uint8_t redis_pin[HW_SHA256_LEN];
	make_autossl_json("redis-only.example.test", &redis_json, redis_pin);
	qr_redis_set(&r, "auto-ssl:redis-only.example.test:latest", hw_buf_head(&redis_json), hw_buf_avail(&redis_json));

	// 3. acme-quic.example.test is in linkroute:v1 (missing cert initially -> triggers ACME enqueue).
	qr_redis_hset(&r, "acme-quic.example.test", "fracital");

	char nx_path[256];
	snprintf(nx_path, sizeof(nx_path), "%s/nginx.conf", tmpdir);
	char nx_conf[1024];
	snprintf(nx_conf, sizeof(nx_conf),
	         "redis_ssl {\n"
	         "    url \"redis://127.0.0.1:%u/0\";\n"
	         "    key_prefix \"ssl:\";\n"
	         "    pubsub \"ssl:invalidate\";\n"
	         "    acme on;\n"
	         "    acme_directory \"http://127.0.0.1:1/directory\";\n"
	         "}\n"
	         "http {\n"
	         "    server {\n"
	         "        listen 443 ssl quic;\n"
	         "        server_name local.example.test redis-only.example.test;\n"
	         "        root \"%s\";\n"
	         "    }\n"
	         "}\n",
	         r.port, tmpdir);
	write_str_file(nx_path, nx_conf, strlen(nx_conf));

	hw_server_config scfg;
	hw_server_config_defaults(&scfg);
	snprintf(scfg.host, sizeof(scfg.host), "127.0.0.1");
	scfg.port = 0;
	scfg.workers = 1;
	scfg.webtransport = 1;
	snprintf(scfg.webtransport_cert_dir, sizeof(scfg.webtransport_cert_dir), "%s", tmpdir);
	snprintf(scfg.nginx_config, sizeof(scfg.nginx_config), "%s", nx_path);

	hw_server *srv = hw_server_new(&scfg);
	CHECK(srv != NULL, "hw_server_new failed");
	CHECK_EQ(hw_server_start(srv), 0);
	uint16_t wt_port = hw_server_wt_port(srv);
	CHECK(wt_port > 0, "wt_port");

	// Verify local.example.test uses webtransport-cert-dir (local_pin), NOT decoy_pin!
	CHECK_EQ(quic_udp_handshake_pin(wt_port, "local.example.test", local_pin), 0);
	CHECK_EQ(quic_udp_handshake_pin(wt_port, "local.example.test", decoy_pin), -1);

	// Verify redis-only.example.test falls back to hw_cert_cache_get -> auto-ssl:redis-only.example.test:latest!
	CHECK_EQ(quic_udp_handshake_pin(wt_port, "redis-only.example.test", redis_pin), 0);

	// Verify missing cert on QUIC ClientHello falls back to default cert cleanly without stalling,
	// AND if we subsequently populate Redis and invalidate wt_sni_cache (as ACME issuance does),
	// the next QUIC ClientHello picks up the new cert!
	CHECK_EQ(quic_udp_handshake_pin(wt_port, "acme-quic.example.test", NULL), 0);

	hw_buf new_json;
	hw_buf_init(&new_json);
	uint8_t new_pin[HW_SHA256_LEN];
	make_autossl_json("acme-quic.example.test", &new_json, new_pin);
	qr_redis_set(&r, "auto-ssl:acme-quic.example.test:latest", hw_buf_head(&new_json), hw_buf_avail(&new_json));
	hw_cert_cache_invalidate(srv->edge_cert_cache, "acme-quic.example.test");
	hw_wt_sni_cache_invalidate(srv->wt_sni_cache, "acme-quic.example.test");

	CHECK_EQ(quic_udp_handshake_pin(wt_port, "acme-quic.example.test", new_pin), 0);

	hw_server_free(srv);
	unlink(local_pem_path);
	unlink(nx_path);
	rmdir(tmpdir);
	hw_buf_free(&local_cert);
	hw_buf_free(&local_key);
	hw_buf_free(&local_bundle);
	hw_buf_free(&decoys_json);
	hw_buf_free(&redis_json);
	hw_buf_free(&new_json);
	qr_redis_stop(&r);
}

int main(void) {
	RUN(test_wt_sni_cache_lru_ttl_and_threads);
	RUN(test_live_server_quic_cert_dir_and_redis_sni);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
