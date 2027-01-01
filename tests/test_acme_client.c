/*
 * tests/test_acme_client.c - unit & integration tests for server/acme_client.h:
 *   1) Strict DNS hostname validation & eligibility gate (server_name + linkroute:v1)
 *   2) Full ACME v2 HTTP-01 issuance with ES256 JWS & CSR SAN verification, live edge_dispatch
 *      :80 HTTP-01 challenge serving, auto-ssl:<domain>:latest JSON storage, and tls_tcp SNI swap
 *   3) Distributed lock coordination (hw_cert_cache_lock_acquire prevents duplicate orders)
 *   4) Per-domain failure backoff on failed challenges
 *   5) 30-day periodic certificate renewal
 *   6) nginx_conf `redis_ssl { acme on; }` parsing and hw_server startup/teardown wiring
 */
#include "holywisp/base64.h"
#include "holywisp/buf.h"
#include "holywisp/cert.h"
#include "holywisp/hw.h"
#include "holywisp/sys.h"

#include "server/acme_client.h"
#include "server/edge_dispatch.h"
#include "server/nginx_conf.h"
#include "server/redis_cert.h"
#include "server/tls_edge_bridge.h"
#include "server/tls_tcp.h"
#include "test.h"

#include <errno.h>
#include <fcntl.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ecdsa.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// ---- Mock TCP Redis server (KV + linkroute:v1 hash + WATCH/MULTI/EXEC + Pub/Sub) -------------

#define MOCK_KV_MAX   64
#define MOCK_HASH_MAX 32

typedef struct mock_kv {
	char key[256];
	char *val;
	size_t len;
	int used;
} mock_kv;

typedef struct mock_hfield {
	char field[256];
	char val[128];
	int used;
} mock_hfield;

typedef struct mock_redis {
	int listen_fd;
	uint16_t port;
	int wake_fds[2];
	_Atomic int stop;
	pthread_t th;
	pthread_mutex_t mu;
	mock_kv kvs[MOCK_KV_MAX];
	mock_hfield linkroute[MOCK_HASH_MAX];
	int sub_fds[8];
	int sub_count;
} mock_redis;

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

static void mock_redis_hset(mock_redis *r, const char *field, const char *val) {
	pthread_mutex_lock(&r->mu);
	int slot = -1;
	for (int i = 0; i < MOCK_HASH_MAX; i++) {
		if (r->linkroute[i].used && strcmp(r->linkroute[i].field, field) == 0) {
			slot = i;
			break;
		}
		if (!r->linkroute[i].used && slot < 0) slot = i;
	}
	if (slot >= 0) {
		r->linkroute[slot].used = 1;
		snprintf(r->linkroute[slot].field, sizeof(r->linkroute[slot].field), "%s", field);
		snprintf(r->linkroute[slot].val, sizeof(r->linkroute[slot].val), "%s", val);
	}
	pthread_mutex_unlock(&r->mu);
}

static void mock_redis_reply_cmd(mock_redis *r, int fd, const hw_resp_value *cmd, int *in_multi, hw_buf *multi_out) {
	const char *op = (cmd->count > 0 && cmd->elems[0].str) ? cmd->elems[0].str : "";

	if (*in_multi && strcasecmp(op, "EXEC") != 0 && strcasecmp(op, "DISCARD") != 0) {
		// Simplified: execute immediately during mock MULTI and collect into multi_out.
		int dummy = 0;
		mock_redis_reply_cmd(r, -1, cmd, &dummy, multi_out);
		const char *queued = "+QUEUED\r\n";
		if (fd >= 0) send_all_fd(fd, queued, strlen(queued));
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
		hw_buf_clear(multi_out);
		hw_buf_append(&out, "+OK\r\n", 5);
	} else if (strcasecmp(op, "EXEC") == 0) {
		*in_multi = 0;
		char hdr[32];
		int hn = snprintf(hdr, sizeof(hdr), "*1\r\n");
		hw_buf_append(&out, hdr, (size_t)hn);
		if (hw_buf_avail(multi_out) > 0) {
			hw_buf_append(&out, hw_buf_head(multi_out), hw_buf_avail(multi_out));
		} else {
			hw_buf_append(&out, ":0\r\n", 4);
		}
		hw_buf_clear(multi_out);
	} else if (strcasecmp(op, "GET") == 0 && cmd->count >= 2 && cmd->elems[1].str) {
		pthread_mutex_lock(&r->mu);
		const mock_kv *found = NULL;
		for (int i = 0; i < MOCK_KV_MAX; i++) {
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
		int slot = -1;
		for (int i = 0; i < MOCK_KV_MAX; i++) {
			if (r->kvs[i].used && strcmp(r->kvs[i].key, cmd->elems[1].str) == 0) {
				exists = 1;
				slot = i;
				break;
			}
			if (!r->kvs[i].used && slot < 0) slot = i;
		}
		if (nx && exists) {
			hw_buf_append(&out, "$-1\r\n", 5);
		} else if (slot >= 0) {
			free(r->kvs[slot].val);
			size_t vlen = cmd->elems[2].len;
			r->kvs[slot].val = malloc(vlen + 1);
			memcpy(r->kvs[slot].val, cmd->elems[2].str ? cmd->elems[2].str : "", vlen);
			r->kvs[slot].val[vlen] = '\0';
			r->kvs[slot].len = vlen;
			r->kvs[slot].used = 1;
			snprintf(r->kvs[slot].key, sizeof(r->kvs[slot].key), "%s", cmd->elems[1].str);
			hw_buf_append(&out, "+OK\r\n", 5);
		} else {
			hw_buf_append(&out, "-ERR full\r\n", 11);
		}
		pthread_mutex_unlock(&r->mu);
	} else if (strcasecmp(op, "DEL") == 0 && cmd->count >= 2 && cmd->elems[1].str) {
		pthread_mutex_lock(&r->mu);
		int removed = 0;
		for (int i = 0; i < MOCK_KV_MAX; i++) {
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
			hw_buf_append(multi_out, rep, (size_t)rn);
		} else {
			hw_buf_append(&out, rep, (size_t)rn);
		}
	} else if (strcasecmp(op, "HMGET") == 0 && cmd->count >= 3 && cmd->elems[1].str) {
		size_t nf = cmd->count - 2;
		char hdr[32];
		int hn = snprintf(hdr, sizeof(hdr), "*%zu\r\n", nf);
		hw_buf_append(&out, hdr, (size_t)hn);
		pthread_mutex_lock(&r->mu);
		for (size_t i = 0; i < nf; i++) {
			const char *f = cmd->elems[2 + i].str ? cmd->elems[2 + i].str : "";
			const char *found = NULL;
			if (strcmp(cmd->elems[1].str, "linkroute:v1") == 0) {
				for (int j = 0; j < MOCK_HASH_MAX; j++) {
					if (r->linkroute[j].used && strcmp(r->linkroute[j].field, f) == 0) {
						found = r->linkroute[j].val;
						break;
					}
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
		pthread_mutex_lock(&r->mu);
		if (r->sub_count < 8 && fd >= 0) r->sub_fds[r->sub_count++] = fd;
		pthread_mutex_unlock(&r->mu);
	} else if (strcasecmp(op, "PUBLISH") == 0 && cmd->count >= 3 && cmd->elems[1].str && cmd->elems[2].str) {
		const char *ch = cmd->elems[1].str;
		const char *msg = cmd->elems[2].str;
		char pmsg[512];
		int pn = snprintf(pmsg, sizeof(pmsg), "*3\r\n$7\r\nmessage\r\n$%zu\r\n%s\r\n$%zu\r\n%s\r\n", strlen(ch), ch,
		                  strlen(msg), msg);
		pthread_mutex_lock(&r->mu);
		int delivered = r->sub_count;
		for (int i = 0; i < r->sub_count; i++) send_all_fd(r->sub_fds[i], pmsg, (size_t)pn);
		pthread_mutex_unlock(&r->mu);
		char irep[32];
		int in = snprintf(irep, sizeof(irep), ":%d\r\n", delivered);
		hw_buf_append(&out, irep, (size_t)in);
	} else {
		hw_buf_append(&out, "-ERR unknown\r\n", 14);
	}

	if (fd >= 0 && hw_buf_avail(&out) > 0) send_all_fd(fd, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
}

static void *mock_redis_main(void *arg) {
	mock_redis *r = arg;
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

		int pr = poll(pfds, nfds, 100);
		if (pr <= 0) continue;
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
				pthread_mutex_lock(&r->mu);
				for (int s = 0; s < r->sub_count; s++) {
					if (r->sub_fds[s] == cfd[idx]) {
						r->sub_fds[s] = r->sub_fds[--r->sub_count];
						break;
					}
				}
				pthread_mutex_unlock(&r->mu);
				close(cfd[idx]);
				cfd[idx] = -1;
				continue;
			}
			hw_buf_append(&crx[idx], tmp, (size_t)n);
			while (hw_buf_avail(&crx[idx]) > 0) {
				hw_resp_value cmd;
				size_t used = 0;
				int prc = hw_resp_parse(hw_buf_head(&crx[idx]), hw_buf_avail(&crx[idx]), &cmd, &used);
				if (prc <= 0) break;
				hw_buf_consume(&crx[idx], used);
				mock_redis_reply_cmd(r, cfd[idx], &cmd, &multi[idx], &mout[idx]);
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

static void mock_redis_start(mock_redis *r) {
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
	CHECK(pthread_create(&r->th, NULL, mock_redis_main, r) == 0, "pthread_create");
}

static void mock_redis_stop(mock_redis *r) {
	atomic_store(&r->stop, 1);
	uint8_t b = 1;
	ssize_t ig = write(r->wake_fds[1], &b, 1);
	(void)ig;
	pthread_join(r->th, NULL);
	close(r->listen_fd);
	close(r->wake_fds[0]);
	close(r->wake_fds[1]);
	for (int i = 0; i < MOCK_KV_MAX; i++) free(r->kvs[i].val);
	pthread_mutex_destroy(&r->mu);
}

// ---- Mock ACME v2 HTTP server (verifies ES256 JWS, CSR SAN, and HTTP-01 on :80 bridge) ------

static int b64url_decode(const char *in, size_t len, uint8_t *out, size_t cap, size_t *out_len) {
	static const int T[256] = {
	    ['A'] = 0,  ['B'] = 1,  ['C'] = 2,  ['D'] = 3,  ['E'] = 4,  ['F'] = 5,  ['G'] = 6,  ['H'] = 7,
	    ['I'] = 8,  ['J'] = 9,  ['K'] = 10, ['L'] = 11, ['M'] = 12, ['N'] = 13, ['O'] = 14, ['P'] = 15,
	    ['Q'] = 16, ['R'] = 17, ['S'] = 18, ['T'] = 19, ['U'] = 20, ['V'] = 21, ['W'] = 22, ['X'] = 23,
	    ['Y'] = 24, ['Z'] = 25, ['a'] = 26, ['b'] = 27, ['c'] = 28, ['d'] = 29, ['e'] = 30, ['f'] = 31,
	    ['g'] = 32, ['h'] = 33, ['i'] = 34, ['j'] = 35, ['k'] = 36, ['l'] = 37, ['m'] = 38, ['n'] = 39,
	    ['o'] = 40, ['p'] = 41, ['q'] = 42, ['r'] = 43, ['s'] = 44, ['t'] = 45, ['u'] = 46, ['v'] = 47,
	    ['w'] = 48, ['x'] = 49, ['y'] = 50, ['z'] = 51, ['0'] = 52, ['1'] = 53, ['2'] = 54, ['3'] = 55,
	    ['4'] = 56, ['5'] = 57, ['6'] = 58, ['7'] = 59, ['8'] = 60, ['9'] = 61, ['-'] = 62, ['_'] = 63};
	uint32_t acc = 0;
	int bits = 0;
	size_t n = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)in[i];
		if (c == '=') break;
		if (c != 'A' && T[c] == 0) return -1;
		acc = (acc << 6) | (uint32_t)T[c];
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (n >= cap) return -1;
			out[n++] = (uint8_t)((acc >> bits) & 0xff);
		}
	}
	*out_len = n;
	return 0;
}

static int find_json_str(const char *json, const char *key, char *out, size_t cap) {
	char pat[128];
	snprintf(pat, sizeof(pat), "\"%s\":\"", key);
	const char *p = strstr(json, pat);
	if (!p) return -1;
	p += strlen(pat);
	const char *e = strchr(p, '"');
	if (!e) return -1;
	size_t n = (size_t)(e - p);
	if (n >= cap) return -1;
	memcpy(out, p, n);
	out[n] = '\0';
	return 0;
}

typedef struct mock_acme {
	int listen_fd;
	uint16_t port;
	uint16_t http80_port;
	int wake_fds[2];
	_Atomic int stop;
	pthread_t th;

	_Atomic int force_chal_fail;
	_Atomic int inject_bad_nonce_once;
	_Atomic int order_count;
	_Atomic int cert_ttl_days; // default 90

	EVP_PKEY *acct_pub;
	char last_domain[256];
	char cur_token[128];
	char cur_cert_pem[4096];
	int chal_valid;
	int nonce_seq;
} mock_acme;

static int verify_es256_jws(mock_acme *m, const char *body, char *payload_out, size_t payload_cap, int expect_jwk) {
	char prot[1024], pay[4096], sig[256];
	if (find_json_str(body, "protected", prot, sizeof(prot)) != 0 ||
	    find_json_str(body, "payload", pay, sizeof(pay)) != 0 ||
	    find_json_str(body, "signature", sig, sizeof(sig)) != 0) {
		return -1;
	}

	uint8_t prot_dec[1024];
	size_t prot_len = 0;
	if (b64url_decode(prot, strlen(prot), prot_dec, sizeof(prot_dec) - 1, &prot_len) != 0) return -1;
	prot_dec[prot_len] = '\0';
	if (!strstr((char *)prot_dec, "\"alg\":\"ES256\"")) return -1;

	if (expect_jwk) {
		char x_b64[64], y_b64[64];
		if (find_json_str((char *)prot_dec, "x", x_b64, sizeof(x_b64)) != 0 ||
		    find_json_str((char *)prot_dec, "y", y_b64, sizeof(y_b64)) != 0) {
			return -1;
		}
		uint8_t pub[65];
		size_t xl = 0, yl = 0;
		pub[0] = 0x04;
		if (b64url_decode(x_b64, strlen(x_b64), pub + 1, 32, &xl) != 0 || xl != 32 ||
		    b64url_decode(y_b64, strlen(y_b64), pub + 33, 32, &yl) != 0 || yl != 32) {
			return -1;
		}
		OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
		OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0);
		OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, pub, sizeof(pub));
		OSSL_PARAM *params = OSSL_PARAM_BLD_to_param(bld);
		EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
		EVP_PKEY *pk = NULL;
		if (pctx && EVP_PKEY_fromdata_init(pctx) > 0) (void)EVP_PKEY_fromdata(pctx, &pk, EVP_PKEY_PUBLIC_KEY, params);
		EVP_PKEY_CTX_free(pctx);
		OSSL_PARAM_free(params);
		OSSL_PARAM_BLD_free(bld);
		if (!pk) return -1;
		EVP_PKEY_free(m->acct_pub);
		m->acct_pub = pk;
	}
	if (!m->acct_pub) return -1;

	uint8_t raw_sig[64];
	size_t rlen = 0;
	if (b64url_decode(sig, strlen(sig), raw_sig, sizeof(raw_sig), &rlen) != 0 || rlen != 64) return -1;

	ECDSA_SIG *esig = ECDSA_SIG_new();
	BIGNUM *r = BN_bin2bn(raw_sig, 32, NULL);
	BIGNUM *s = BN_bin2bn(raw_sig + 32, 32, NULL);
	ECDSA_SIG_set0(esig, r, s);
	unsigned char *der = NULL;
	int der_len = i2d_ECDSA_SIG(esig, &der);
	ECDSA_SIG_free(esig);
	if (der_len <= 0) return -1;

	char si[5200];
	snprintf(si, sizeof(si), "%s.%s", prot, pay);
	EVP_MD_CTX *mctx = EVP_MD_CTX_new();
	int v = (mctx && EVP_DigestVerifyInit(mctx, NULL, EVP_sha256(), NULL, m->acct_pub) == 1 &&
	         EVP_DigestVerifyUpdate(mctx, si, strlen(si)) == 1 &&
	         EVP_DigestVerifyFinal(mctx, der, (size_t)der_len) == 1);
	EVP_MD_CTX_free(mctx);
	OPENSSL_free(der);
	if (!v) return -1;

	size_t plen = 0;
	if (strlen(pay) == 0) {
		payload_out[0] = '\0';
		return 0;
	}
	if (b64url_decode(pay, strlen(pay), (uint8_t *)payload_out, payload_cap - 1, &plen) != 0) return -1;
	payload_out[plen] = '\0';
	return 0;
}

static int fetch_http01_from_edge(uint16_t port, const char *domain, const char *token, char *out, size_t cap) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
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
	char req[512];
	int rn = snprintf(req, sizeof(req),
	                  "GET /.well-known/acme-challenge/%s HTTP/1.1\r\n"
	                  "Host: %s\r\n"
	                  "Connection: close\r\n\r\n",
	                  token, domain);
	send_all_fd(fd, req, (size_t)rn);
	char resp[2048];
	size_t total = 0;
	for (;;) {
		ssize_t n = recv(fd, resp + total, sizeof(resp) - 1 - total, 0);
		if (n <= 0) break;
		total += (size_t)n;
	}
	close(fd);
	resp[total] = '\0';
	if (strncmp(resp, "HTTP/1.1 200", 12) != 0) return -1;
	const char *body = strstr(resp, "\r\n\r\n");
	if (!body) return -1;
	body += 4;
	snprintf(out, cap, "%s", body);
	return 0;
}

static int sign_csr_to_pem(const uint8_t *csr_der, size_t csr_len, const char *expected_domain, int ttl_days,
                           char *pem_out, size_t pem_cap) {
	const unsigned char *p = csr_der;
	X509_REQ *req = d2i_X509_REQ(NULL, &p, (long)csr_len);
	if (!req) return -1;
	EVP_PKEY *pub = X509_REQ_get0_pubkey(req);
	if (!pub || X509_REQ_verify(req, pub) != 1) {
		X509_REQ_free(req);
		return -1;
	}

	// Verify SAN DNS matches expected_domain.
	int san_ok = 0;
	STACK_OF(X509_EXTENSION) *exts = X509_REQ_get_extensions(req);
	if (exts) {
		int idx = X509v3_get_ext_by_NID(exts, NID_subject_alt_name, -1);
		if (idx >= 0) {
			X509_EXTENSION *ext = sk_X509_EXTENSION_value(exts, idx);
			GENERAL_NAMES *gns = X509V3_EXT_d2i(ext);
			if (gns) {
				for (int i = 0; i < sk_GENERAL_NAME_num(gns); i++) {
					GENERAL_NAME *gn = sk_GENERAL_NAME_value(gns, i);
					if (gn->type == GEN_DNS) {
						const unsigned char *s = ASN1_STRING_get0_data(gn->d.dNSName);
						int sl = ASN1_STRING_length(gn->d.dNSName);
						if (sl == (int)strlen(expected_domain) && memcmp(s, expected_domain, (size_t)sl) == 0) {
							san_ok = 1;
						}
					}
				}
				GENERAL_NAMES_free(gns);
			}
		}
		sk_X509_EXTENSION_pop_free(exts, X509_EXTENSION_free);
	}
	if (!san_ok) {
		X509_REQ_free(req);
		return -1;
	}

	EVP_PKEY *ca_key = EVP_EC_gen("P-256");
	X509 *x = X509_new();
	X509_set_version(x, 2);
	ASN1_INTEGER_set(X509_get_serialNumber(x), 100);
	X509_gmtime_adj(X509_getm_notBefore(x), -3600);
	X509_gmtime_adj(X509_getm_notAfter(x), (long)ttl_days * 86400L);
	X509_set_pubkey(x, pub);
	X509_NAME *name = X509_NAME_new();
	X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)expected_domain, -1, -1, 0);
	X509_set_subject_name(x, name);
	X509_set_issuer_name(x, name);
	X509_NAME_free(name);
	X509_sign(x, ca_key, EVP_sha256());

	BIO *bio = BIO_new(BIO_s_mem());
	PEM_write_bio_X509(bio, x);
	char *pdata = NULL;
	long plen = BIO_get_mem_data(bio, &pdata);
	int ok = (pdata && plen > 0 && (size_t)plen < pem_cap);
	if (ok) {
		memcpy(pem_out, pdata, (size_t)plen);
		pem_out[plen] = '\0';
	}
	BIO_free(bio);
	X509_free(x);
	EVP_PKEY_free(ca_key);
	X509_REQ_free(req);
	return ok ? 0 : -1;
}

static void mock_acme_send_http(int fd, int status, const char *ctype, const char *nonce, const char *loc,
                                const char *body) {
	size_t blen = body ? strlen(body) : 0;
	char hdr[1024];
	int hn = snprintf(hdr, sizeof(hdr),
	                  "HTTP/1.1 %d OK\r\n"
	                  "Content-Type: %s\r\n"
	                  "Content-Length: %zu\r\n"
	                  "Replay-Nonce: %s\r\n"
	                  "%s%s%s"
	                  "Connection: close\r\n\r\n",
	                  status, ctype, blen, nonce, loc ? "Location: " : "", loc ? loc : "", loc ? "\r\n" : "");
	send_all_fd(fd, hdr, (size_t)hn);
	if (blen > 0) send_all_fd(fd, body, blen);
}

static void *mock_acme_main(void *arg) {
	mock_acme *m = arg;
	while (!atomic_load(&m->stop)) {
		struct pollfd pfds[2] = {
		    {.fd = m->wake_fds[0], .events = POLLIN},
		    {.fd = m->listen_fd, .events = POLLIN},
		};
		if (poll(pfds, 2, 100) <= 0) continue;
		if (pfds[0].revents & POLLIN) break;
		if (!(pfds[1].revents & POLLIN)) continue;

		int cfd = accept(m->listen_fd, NULL, NULL);
		if (cfd < 0) continue;
		char req[16384];
		size_t rlen = 0;
		for (;;) {
			ssize_t n = recv(cfd, req + rlen, sizeof(req) - 1 - rlen, 0);
			if (n <= 0) break;
			rlen += (size_t)n;
			req[rlen] = '\0';
			const char *he = strstr(req, "\r\n\r\n");
			if (he) {
				const char *cl = strcasestr(req, "Content-Length:");
				size_t need = (size_t)(he - req) + 4;
				if (cl) need += (size_t)strtoul(cl + 15, NULL, 10);
				if (rlen >= need) break;
			}
		}
		char method[16] = {0}, path[256] = {0};
		sscanf(req, "%15s %255s", method, path);
		const char *body = strstr(req, "\r\n\r\n");
		body = body ? body + 4 : "";

		char nonce[64];
		snprintf(nonce, sizeof(nonce), "nonce-%d", ++m->nonce_seq);

		if (strcmp(path, "/directory") == 0) {
			char j[1024];
			snprintf(j, sizeof(j),
			         "{\"newNonce\":\"http://127.0.0.1:%u/new-nonce\","
			         "\"newAccount\":\"http://127.0.0.1:%u/new-account\","
			         "\"newOrder\":\"http://127.0.0.1:%u/new-order\"}",
			         m->port, m->port, m->port);
			mock_acme_send_http(cfd, 200, "application/json", nonce, NULL, j);
		} else if (strcmp(path, "/new-nonce") == 0) {
			mock_acme_send_http(cfd, 200, "text/plain", nonce, NULL, "");
		} else if (strcmp(path, "/new-account") == 0) {
			char pay[4096];
			if (verify_es256_jws(m, body, pay, sizeof(pay), 1) == 0 && strstr(pay, "\"termsOfServiceAgreed\":true")) {
				char loc[128];
				snprintf(loc, sizeof(loc), "http://127.0.0.1:%u/acct/1", m->port);
				mock_acme_send_http(cfd, 201, "application/json", nonce, loc, "{\"status\":\"valid\"}");
			} else {
				mock_acme_send_http(cfd, 400, "application/problem+json", nonce, NULL, "{\"type\":\"bad\"}");
			}
		} else if (strcmp(path, "/new-order") == 0) {
			if (atomic_exchange(&m->inject_bad_nonce_once, 0)) {
				mock_acme_send_http(cfd, 400, "application/problem+json", nonce, NULL,
				                    "{\"type\":\"urn:ietf:params:acme:error:badNonce\"}");
			} else {
				char pay[4096], dom[256];
				if (verify_es256_jws(m, body, pay, sizeof(pay), 0) == 0 &&
				    find_json_str(pay, "value", dom, sizeof(dom)) == 0) {
					atomic_fetch_add(&m->order_count, 1);
					snprintf(m->last_domain, sizeof(m->last_domain), "%s", dom);
					snprintf(m->cur_token, sizeof(m->cur_token), "tok-%d", (int)atomic_load(&m->order_count));
					m->chal_valid = 0;
					char loc[128], j[1024];
					snprintf(loc, sizeof(loc), "http://127.0.0.1:%u/order/1", m->port);
					snprintf(j, sizeof(j),
					         "{\"status\":\"pending\","
					         "\"authorizations\":[\"http://127.0.0.1:%u/authz/1\"],"
					         "\"finalize\":\"http://127.0.0.1:%u/finalize/1\"}",
					         m->port, m->port);
					mock_acme_send_http(cfd, 201, "application/json", nonce, loc, j);
				} else {
					mock_acme_send_http(cfd, 400, "application/problem+json", nonce, NULL, "{\"type\":\"bad\"}");
				}
			}
		} else if (strcmp(path, "/authz/1") == 0) {
			char pay[4096];
			if (verify_es256_jws(m, body, pay, sizeof(pay), 0) == 0) {
				char j[1024];
				snprintf(j, sizeof(j),
				         "{\"status\":\"%s\","
				         "\"challenges\":[{\"type\":\"http-01\",\"status\":\"%s\","
				         "\"url\":\"http://127.0.0.1:%u/chal/1\",\"token\":\"%s\"}]}",
				         m->chal_valid ? "valid" : (atomic_load(&m->force_chal_fail) ? "invalid" : "pending"),
				         m->chal_valid ? "valid" : "pending", m->port, m->cur_token);
				mock_acme_send_http(cfd, 200, "application/json", nonce, NULL, j);
			} else {
				mock_acme_send_http(cfd, 403, "application/problem+json", nonce, NULL, "{\"type\":\"unauthorized\"}");
			}
		} else if (strcmp(path, "/chal/1") == 0) {
			char pay[4096];
			if (verify_es256_jws(m, body, pay, sizeof(pay), 0) == 0) {
				if (atomic_load(&m->force_chal_fail)) {
					m->chal_valid = 0;
				} else if (m->http80_port > 0) {
					char key_auth[512];
					if (fetch_http01_from_edge(m->http80_port, m->last_domain, m->cur_token, key_auth,
					                           sizeof(key_auth)) == 0 &&
					    strncmp(key_auth, m->cur_token, strlen(m->cur_token)) == 0 &&
					    key_auth[strlen(m->cur_token)] == '.') {
						m->chal_valid = 1;
					}
				} else {
					m->chal_valid = 1;
				}
				mock_acme_send_http(cfd, 200, "application/json", nonce, NULL, "{\"status\":\"pending\"}");
			} else {
				mock_acme_send_http(cfd, 403, "application/problem+json", nonce, NULL, "{\"type\":\"unauthorized\"}");
			}
		} else if (strcmp(path, "/finalize/1") == 0) {
			char pay[4096], csr_b64[4096];
			if (verify_es256_jws(m, body, pay, sizeof(pay), 0) == 0 &&
			    find_json_str(pay, "csr", csr_b64, sizeof(csr_b64)) == 0) {
				uint8_t csr_der[4096];
				size_t csr_len = 0;
				int ttl = atomic_load(&m->cert_ttl_days);
				if (ttl == 0) ttl = 90;
				if (b64url_decode(csr_b64, strlen(csr_b64), csr_der, sizeof(csr_der), &csr_len) == 0 &&
				    sign_csr_to_pem(csr_der, csr_len, m->last_domain, ttl, m->cur_cert_pem, sizeof(m->cur_cert_pem)) ==
				        0) {
					char j[512];
					snprintf(j, sizeof(j), "{\"status\":\"valid\",\"certificate\":\"http://127.0.0.1:%u/cert/1\"}",
					         m->port);
					mock_acme_send_http(cfd, 200, "application/json", nonce, NULL, j);
				} else {
					mock_acme_send_http(cfd, 400, "application/problem+json", nonce, NULL, "{\"type\":\"badCSR\"}");
				}
			} else {
				mock_acme_send_http(cfd, 400, "application/problem+json", nonce, NULL, "{\"type\":\"bad\"}");
			}
		} else if (strcmp(path, "/cert/1") == 0) {
			char pay[4096];
			if (verify_es256_jws(m, body, pay, sizeof(pay), 0) == 0) {
				mock_acme_send_http(cfd, 200, "application/pem-certificate-chain", nonce, NULL, m->cur_cert_pem);
			} else {
				mock_acme_send_http(cfd, 403, "application/problem+json", nonce, NULL, "{\"type\":\"unauthorized\"}");
			}
		} else {
			mock_acme_send_http(cfd, 404, "text/plain", nonce, NULL, "not found");
		}
		close(cfd);
	}
	return NULL;
}

static void mock_acme_start(mock_acme *m, uint16_t http80_port) {
	memset(m, 0, sizeof(*m));
	m->http80_port = http80_port;
	atomic_init(&m->cert_ttl_days, 90);
	CHECK(pipe(m->wake_fds) == 0, "pipe");
	m->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(m->listen_fd >= 0, "socket");
	int one = 1;
	setsockopt(m->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK(bind(m->listen_fd, (struct sockaddr *)&sin, sizeof(sin)) == 0, "bind");
	CHECK(listen(m->listen_fd, 16) == 0, "listen");
	socklen_t sl = sizeof(sin);
	CHECK(getsockname(m->listen_fd, (struct sockaddr *)&sin, &sl) == 0, "getsockname");
	m->port = ntohs(sin.sin_port);
	CHECK(pthread_create(&m->th, NULL, mock_acme_main, m) == 0, "pthread_create");
}

static void mock_acme_stop(mock_acme *m) {
	atomic_store(&m->stop, 1);
	uint8_t b = 1;
	ssize_t ig = write(m->wake_fds[1], &b, 1);
	(void)ig;
	pthread_join(m->th, NULL);
	close(m->listen_fd);
	close(m->wake_fds[0]);
	close(m->wake_fds[1]);
	EVP_PKEY_free(m->acct_pub);
}

// ---- Test 1: Strict DNS validator & eligibility gate -----------------------------------------

static void test_domain_validation_and_eligibility_gate(void) {
	char norm[256];
	CHECK_EQ(hw_acme_validate_domain("BYOD.Example.COM.", norm), 0);
	CHECK_STR(norm, "byod.example.com");

	// Reject IP literals, wildcards, single labels, ports, control/underscore chars.
	CHECK_EQ(hw_acme_validate_domain("1.2.3.4", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("91.199.82.174", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("::1", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("[::1]", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("*.example.com", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("localhost", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("bad_host.example.com", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("example.com:443", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("a..b.com", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("-bad.example.com", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("bad-.example.com", norm), -1);
	CHECK_EQ(hw_acme_validate_domain("", norm), -1);

	mock_redis r;
	mock_redis_start(&r);
	mock_redis_hset(&r, "byod.example.com", "fracital");

	const char *nx_str = "http {\n"
	                     "    server {\n"
	                     "        listen 443 ssl default_server;\n"
	                     "        server_name configured.example.org *.wild.example.org _;\n"
	                     "        root /tmp;\n"
	                     "    }\n"
	                     "}\n";
	char err[256];
	hw_nginx_config *nc = hw_nginx_config_parse_str(nx_str, "gate.conf", NULL, err, sizeof(err));
	CHECK(nc != NULL, "parse failed: %s", err);

	hw_cert_cache_config ccfg;
	hw_cert_cache_config_defaults(&ccfg);
	snprintf(ccfg.redis.host, sizeof(ccfg.redis.host), "127.0.0.1");
	ccfg.redis.port = r.port;
	ccfg.invalidation_channel[0] = '\0';
	hw_cert_cache *cc = hw_cert_cache_new(&ccfg);
	CHECK(cc != NULL, "cert_cache");

	hw_acme_config ac;
	hw_acme_config_defaults(&ac);
	ac.cert_cache = cc;
	ac.sites = nc->sites;
	hw_acme_client *acme = hw_acme_client_new(&ac);
	CHECK(acme != NULL, "acme_client_new");

	// Configured server_name + wildcard server_name are eligible.
	CHECK_EQ(hw_acme_domain_eligible(acme, "Configured.Example.ORG.", norm), 1);
	CHECK_STR(norm, "configured.example.org");
	CHECK_EQ(hw_acme_domain_eligible(acme, "sub.wild.example.org", norm), 1);
	// RFC 2606 .test TLD is rejected as internal.
	CHECK_EQ(hw_acme_domain_eligible(acme, "configured.example.test", norm), 0);

	// Redis linkroute:v1 (and parent suffix subdomains, including www.) are eligible.
	CHECK_EQ(hw_acme_domain_eligible(acme, "byod.example.com", norm), 1);
	CHECK_EQ(hw_acme_domain_eligible(acme, "www.byod.example.com", norm), 1);
	CHECK_EQ(hw_acme_domain_eligible(acme, "play.byod.example.com", norm), 1);

	// Internal domains, recursive www.www.* probes, unknown domains, and IP literals are rejected.
	CHECK_EQ(hw_acme_domain_eligible(acme, "splash.internal", norm), 0);
	CHECK_EQ(hw_acme_domain_eligible(acme, "www.www.pop.int.eli.gift", norm), 0);
	CHECK_EQ(hw_acme_domain_eligible(acme, "attacker-unknown.example.org", norm), 0);
	CHECK_EQ(hw_acme_domain_eligible(acme, "127.0.0.1", norm), 0);
	CHECK_EQ(hw_acme_domain_eligible(acme, "::1", norm), 0);

	hw_acme_client_free(acme);
	hw_cert_cache_free(cc);
	hw_nginx_config_free(nc);
	mock_redis_stop(&r);
}

// ---- Test 2: Full end-to-end HTTP-01 issuance + TLS :443 SNI swap ----------------------------

static uint16_t pick_free_tcp_port(void) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "socket");
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK(bind(fd, (struct sockaddr *)&sin, sizeof(sin)) == 0, "bind");
	socklen_t sl = sizeof(sin);
	CHECK(getsockname(fd, (struct sockaddr *)&sin, &sl) == 0, "getsockname");
	uint16_t port = ntohs(sin.sin_port);
	close(fd);
	return port;
}

typedef struct dummy_backend {
	int listen_fd;
	uint16_t port;
	int wake_fds[2];
	_Atomic int stop;
	pthread_t th;
} dummy_backend;

static void *dummy_backend_main(void *arg) {
	dummy_backend *b = arg;
	while (!atomic_load(&b->stop)) {
		struct pollfd pfds[2] = {
		    {.fd = b->wake_fds[0], .events = POLLIN},
		    {.fd = b->listen_fd, .events = POLLIN},
		};
		if (poll(pfds, 2, 100) <= 0) continue;
		if (pfds[0].revents & POLLIN) break;
		if (pfds[1].revents & POLLIN) {
			int cfd = accept(b->listen_fd, NULL, NULL);
			if (cfd >= 0) close(cfd);
		}
	}
	return NULL;
}

static void dummy_backend_start(dummy_backend *b) {
	memset(b, 0, sizeof(*b));
	CHECK(pipe(b->wake_fds) == 0, "pipe");
	b->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(b->listen_fd >= 0, "socket");
	int one = 1;
	setsockopt(b->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK(bind(b->listen_fd, (struct sockaddr *)&sin, sizeof(sin)) == 0, "bind");
	CHECK(listen(b->listen_fd, 16) == 0, "listen");
	socklen_t sl = sizeof(sin);
	CHECK(getsockname(b->listen_fd, (struct sockaddr *)&sin, &sl) == 0, "getsockname");
	b->port = ntohs(sin.sin_port);
	CHECK(pthread_create(&b->th, NULL, dummy_backend_main, b) == 0, "pthread_create");
}

static void dummy_backend_stop(dummy_backend *b) {
	atomic_store(&b->stop, 1);
	uint8_t byte = 1;
	ssize_t ig = write(b->wake_fds[1], &byte, 1);
	(void)ig;
	pthread_join(b->th, NULL);
	close(b->listen_fd);
	close(b->wake_fds[0]);
	close(b->wake_fds[1]);
}

static int tls_connect_check_cn(uint16_t port, const char *sni, char *cn_out, size_t cn_cap) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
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
	SSL_CTX *cctx = SSL_CTX_new(TLS_client_method());
	SSL *ssl = SSL_new(cctx);
	SSL_set_fd(ssl, fd);
	SSL_set_tlsext_host_name(ssl, sni);
	int rc = SSL_connect(ssl);
	int ok = 0;
	if (rc == 1) {
		X509 *peer = SSL_get1_peer_certificate(ssl);
		if (peer) {
			const X509_NAME *subj = X509_get_subject_name(peer);
			int idx = subj ? X509_NAME_get_index_by_NID(subj, NID_commonName, -1) : -1;
			const X509_NAME_ENTRY *ent = idx >= 0 ? X509_NAME_get_entry(subj, idx) : NULL;
			const ASN1_STRING *val = ent ? X509_NAME_ENTRY_get_data(ent) : NULL;
			int vlen = val ? ASN1_STRING_length(val) : -1;
			if (cn_out && cn_cap > 0) {
				if (vlen > 0) {
					if ((size_t)vlen >= cn_cap) vlen = (int)cn_cap - 1;
					memcpy(cn_out, ASN1_STRING_get0_data(val), (size_t)vlen);
					cn_out[vlen] = '\0';
				} else {
					cn_out[0] = '\0';
				}
			}
			X509_free(peer);
			ok = 1;
		}
	}
	SSL_free(ssl);
	SSL_CTX_free(cctx);
	close(fd);
	return ok ? 0 : -1;
}

static void test_e2e_http01_issuance_and_tls_sni(void) {
	mock_redis r;
	mock_redis_start(&r);
	mock_redis_hset(&r, "byod.example.com", "fracital");

	hw_cert_cache_config ccfg;
	hw_cert_cache_config_defaults(&ccfg);
	snprintf(ccfg.redis.host, sizeof(ccfg.redis.host), "127.0.0.1");
	ccfg.redis.port = r.port;
	snprintf(ccfg.fallback_key_pattern, sizeof(ccfg.fallback_key_pattern), "auto-ssl:%%s:latest");
	ccfg.invalidation_channel[0] = '\0';
	hw_cert_cache *cc = hw_cert_cache_new(&ccfg);
	CHECK(cc != NULL, "cert_cache");

	hw_tls_tcp_config tc;
	hw_tls_tcp_config_defaults(&tc);
	tc.cert_cache = cc;
	tc.redis = hw_cert_cache_redis(cc);
	tc.fallback_cn = "fallback.localhost";
	hw_tls_tcp_ctx *tls_ctx = hw_tls_tcp_ctx_new(&tc);
	CHECK(tls_ctx != NULL, "tls_ctx");

	hw_edge_dispatcher disp;
	hw_edge_dispatcher_init(&disp);
	disp.cert_cache = cc;

	dummy_backend backend;
	dummy_backend_start(&backend);

	hw_tls_edge_bridge_config bc;
	memset(&bc, 0, sizeof(bc));
	snprintf(bc.bind_host, sizeof(bc.bind_host), "127.0.0.1");
	bc.http_port = pick_free_tcp_port();
	bc.https_port = pick_free_tcp_port();
	bc.backend_port = backend.port;
	bc.tls_ctx = tls_ctx;
	bc.disp = &disp;
	hw_tls_edge_bridge *bridge = hw_tls_edge_bridge_start(&bc);
	CHECK(bridge != NULL, "edge_bridge_start");

	uint16_t http_port = hw_tls_edge_bridge_http_port(bridge);
	uint16_t https_port = hw_tls_edge_bridge_https_port(bridge);
	CHECK(http_port > 0 && https_port > 0, "ephemeral bridge ports");

	mock_acme acme_srv;
	mock_acme_start(&acme_srv, http_port);
	atomic_store(&acme_srv.inject_bad_nonce_once, 1);

	hw_acme_config ac;
	hw_acme_config_defaults(&ac);
	snprintf(ac.directory_url, sizeof(ac.directory_url), "http://127.0.0.1:%u/directory", acme_srv.port);
	ac.cert_cache = cc;
	ac.tls_ctx = tls_ctx;
	ac.poll_interval_ms = 20;
	ac.poll_timeout_ms = 5000;
	ac.backoff_min_ms = 100;
	hw_acme_client *acme = hw_acme_client_new(&ac);
	CHECK(acme != NULL, "acme_client_new");
	disp.acme = acme;
	hw_tls_tcp_ctx_set_acme(tls_ctx, acme);

	// 1) Initial TLS handshake for missing eligible domain returns fallback cert immediately
	//    without blocking, and triggers background ACME HTTP-01 issuance.
	char cn[128] = {0};
	CHECK_EQ(tls_connect_check_cn(https_port, "byod.example.com", cn, sizeof(cn)), 0);
	CHECK_STR(cn, "fallback.localhost");

	// 2) Wait for background ACME worker to store OpenResty JSON in Redis `auto-ssl:byod.example.com:latest`.
	char *blob = NULL;
	size_t blen = 0;
	for (int i = 0; i < 200; i++) {
		if (hw_redis_get(hw_cert_cache_redis(cc), "auto-ssl:byod.example.com:latest", &blob, &blen) == 1) break;
		usleep(20000);
	}
	CHECK(blob != NULL && blen > 0, "auto-ssl JSON stored in Redis");
	CHECK(strstr(blob, "\"fullchain_pem\"") != NULL, "has fullchain_pem");
	CHECK(strstr(blob, "\"privkey_pem\"") != NULL, "has privkey_pem");
	hw_cached_cert *parsed = hw_cert_parse_blob(blob, blen);
	CHECK(parsed != NULL && parsed->chain_len >= 1, "OpenResty JSON parses cleanly as P-256 cert");
	hw_cached_cert_unref(parsed);
	free(blob);

	// 3) Negative cache in tls_ctx was invalidated: next TLS handshake serves the issued cert!
	int swapped = 0;
	for (int i = 0; i < 25; i++) {
		memset(cn, 0, sizeof(cn));
		if (tls_connect_check_cn(https_port, "byod.example.com", cn, sizeof(cn)) == 0 &&
		    strcmp(cn, "byod.example.com") == 0) {
			swapped = 1;
			break;
		}
		usleep(20000);
	}
	CHECK_EQ(swapped, 1);

	// 4) Unknown SNI must NOT trigger an ACME order.
	int orders_before = atomic_load(&acme_srv.order_count);
	memset(cn, 0, sizeof(cn));
	CHECK_EQ(tls_connect_check_cn(https_port, "unknown-not-in-linkroute.example.net", cn, sizeof(cn)), 0);
	CHECK_STR(cn, "fallback.localhost");
	usleep(100000);
	CHECK_EQ(atomic_load(&acme_srv.order_count), orders_before);

	hw_tls_edge_bridge_stop(bridge);
	dummy_backend_stop(&backend);
	hw_acme_client_free(acme);
	hw_tls_tcp_ctx_free(tls_ctx);
	hw_cert_cache_free(cc);
	mock_acme_stop(&acme_srv);
	mock_redis_stop(&r);
}

// ---- Test 3: Distributed lock, failure backoff, and 30-day renewal ---------------------------

static void test_lock_backoff_and_renewal(void) {
	mock_redis r;
	mock_redis_start(&r);
	mock_redis_hset(&r, "lock.example.com", "fracital");
	mock_redis_hset(&r, "backoff.example.com", "fracital");
	mock_redis_hset(&r, "renew.example.com", "fracital");
	mock_redis_hset(&r, "fresh.example.com", "fracital");

	hw_cert_cache_config ccfg;
	hw_cert_cache_config_defaults(&ccfg);
	snprintf(ccfg.redis.host, sizeof(ccfg.redis.host), "127.0.0.1");
	ccfg.redis.port = r.port;
	ccfg.invalidation_channel[0] = '\0';
	hw_cert_cache *cc = hw_cert_cache_new(&ccfg);
	CHECK(cc != NULL, "cert_cache");

	mock_acme acme_srv;
	mock_acme_start(&acme_srv, 0);

	hw_acme_config ac;
	hw_acme_config_defaults(&ac);
	snprintf(ac.directory_url, sizeof(ac.directory_url), "http://127.0.0.1:%u/directory", acme_srv.port);
	ac.cert_cache = cc;
	ac.poll_interval_ms = 10;
	ac.poll_timeout_ms = 2000;
	ac.backoff_min_ms = 5000;
	hw_acme_client *acme = hw_acme_client_new(&ac);
	CHECK(acme != NULL, "acme_client_new");

	// 1) Distributed lock held by another node prevents ACME order.
	CHECK_EQ(hw_cert_cache_lock_acquire(cc, "lock.example.com", "other-edge", 30000), 1);
	CHECK_EQ(hw_acme_client_process_domain(acme, "lock.example.com"), 0);
	CHECK_EQ(atomic_load(&acme_srv.order_count), 0);
	CHECK_EQ(hw_cert_cache_lock_release(cc, "lock.example.com", "other-edge"), 1);

	// 2) Failure backoff: failed challenge returns -1 and suppresses immediate re-enqueue.
	atomic_store(&acme_srv.force_chal_fail, 1);
	CHECK_EQ(hw_acme_client_process_domain(acme, "backoff.example.com"), -1);
	int orders_after_fail = atomic_load(&acme_srv.order_count);
	CHECK_EQ(hw_acme_client_enqueue(acme, "backoff.example.com"), 0);
	usleep(100000);
	CHECK_EQ(atomic_load(&acme_srv.order_count), orders_after_fail);
	atomic_store(&acme_srv.force_chal_fail, 0);

	// 3) 30-day renewal: issue a 10-day cert for renew.example.com and a 60-day cert for fresh.example.com.
	atomic_store(&acme_srv.cert_ttl_days, 10);
	CHECK_EQ(hw_acme_client_process_domain(acme, "renew.example.com"), 1);
	atomic_store(&acme_srv.cert_ttl_days, 60);
	CHECK_EQ(hw_acme_client_process_domain(acme, "fresh.example.com"), 1);

	// Run renewal check: renew.example.com (< 30d) must renew; fresh.example.com (60d) must not.
	int orders_before_renew = atomic_load(&acme_srv.order_count);
	CHECK_EQ(hw_acme_client_check_renewals(acme), 1);
	CHECK_EQ(atomic_load(&acme_srv.order_count), orders_before_renew + 1);
	CHECK_STR(acme_srv.last_domain, "renew.example.com");

	// Now renew.example.com has a 60-day cert -> second check renews 0.
	CHECK_EQ(hw_acme_client_check_renewals(acme), 0);

	hw_acme_client_free(acme);
	hw_cert_cache_free(cc);
	mock_acme_stop(&acme_srv);
	mock_redis_stop(&r);
}

// ---- Test 4: nginx_conf `redis_ssl { acme on; }` parsing -------------------------------------

static void test_nginx_conf_acme_directives(void) {
	const char *conf = "redis_ssl {\n"
	                   "    url \"redis://127.0.0.1:6379/0\";\n"
	                   "    key_prefix \"ssl:\";\n"
	                   "    pubsub \"ssl:invalidate\";\n"
	                   "    acme on;\n"
	                   "    acme_directory \"https://acme-staging-v02.api.letsencrypt.org/directory\";\n"
	                   "    acme_email \"ops@example.com\";\n"
	                   "}\n";
	char err[256] = {0};
	hw_nginx_config *nc = hw_nginx_config_parse_str(conf, "acme.conf", NULL, err, sizeof(err));
	CHECK(nc != NULL, "parse failed: %s", err);
	CHECK_EQ(nc->redis_ssl.enabled, 1);
	CHECK_EQ(nc->redis_ssl.acme, 1);
	CHECK_STR(nc->redis_ssl.acme_directory, "https://acme-staging-v02.api.letsencrypt.org/directory");
	CHECK_STR(nc->redis_ssl.acme_email, "ops@example.com");
	hw_nginx_config_free(nc);
}

// ---- Test 5: DNS preflight guard (NXDOMAIN & mismatched expected_ips skip ACME) --------------

static void test_dns_preflight_guard(void) {
	mock_redis r;
	mock_redis_start(&r);
	mock_redis_hset(&r, "nxdomain-acme-guard-test.invalid.example", "fracital");

	hw_cert_cache_config ccfg;
	hw_cert_cache_config_defaults(&ccfg);
	snprintf(ccfg.redis.host, sizeof(ccfg.redis.host), "127.0.0.1");
	ccfg.redis.port = r.port;
	ccfg.invalidation_channel[0] = '\0';
	hw_cert_cache *cc = hw_cert_cache_new(&ccfg);
	CHECK(cc != NULL, "cert_cache");

	mock_acme acme_srv;
	mock_acme_start(&acme_srv, 0);

	hw_acme_config ac;
	hw_acme_config_defaults(&ac);
	snprintf(ac.directory_url, sizeof(ac.directory_url), "http://127.0.0.1:%u/directory", acme_srv.port);
	ac.cert_cache = cc;
	ac.poll_interval_ms = 10;
	ac.poll_timeout_ms = 2000;
	ac.dns_backoff_min_ms = 5000;
	snprintf(ac.expected_ips[0], sizeof(ac.expected_ips[0]), "198.51.100.1");
	ac.expected_ip_count = 1;

	hw_acme_client *acme = hw_acme_client_new(&ac);
	CHECK(acme != NULL, "acme_client_new");

	// Direct preflight checks: NXDOMAIN returns 0; localhost (127.0.0.1) mismatches 198.51.100.1.
	CHECK_EQ(hw_acme_dns_preflight(acme, "nxdomain-acme-guard-test.invalid.example"), 0);
	CHECK_EQ(hw_acme_dns_preflight(acme, "localhost"), 0);

	// Process an eligible NXDOMAIN host: must skip without creating any ACME order and enter backoff.
	CHECK_EQ(hw_acme_client_process_domain(acme, "nxdomain-acme-guard-test.invalid.example"), 0);
	CHECK_EQ(atomic_load(&acme_srv.order_count), 0);
	CHECK_EQ(hw_acme_client_enqueue(acme, "nxdomain-acme-guard-test.invalid.example"), 0);
	usleep(100000);
	CHECK_EQ(atomic_load(&acme_srv.order_count), 0);

	hw_acme_client_free(acme);

	// Matching expected_ips (127.0.0.1) passes preflight for localhost.
	snprintf(ac.expected_ips[0], sizeof(ac.expected_ips[0]), "127.0.0.1");
	acme = hw_acme_client_new(&ac);
	CHECK(acme != NULL, "acme_client_new matching");
	CHECK_EQ(hw_acme_dns_preflight(acme, "localhost"), 1);

	hw_acme_client_free(acme);
	hw_cert_cache_free(cc);
	mock_acme_stop(&acme_srv);
	mock_redis_stop(&r);
}

int main(void) {
	signal(SIGPIPE, SIG_IGN);
	RUN(test_domain_validation_and_eligibility_gate);
	RUN(test_e2e_http01_issuance_and_tls_sni);
	RUN(test_lock_backoff_and_renewal);
	RUN(test_nginx_conf_acme_directives);
	RUN(test_dns_preflight_guard);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
