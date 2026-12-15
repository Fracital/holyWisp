/*
 * tests/test_redis_cert.c - unit tests for RESP2/RESP3 codec, pipelined Redis client,
 * mock in-process TCP Redis server, LRU SNI cert cache (hit/miss/eviction/TTL/pub-sub
 * invalidation), ACME HTTP-01 challenge token store, and distributed lock.
 */
#include "holywisp/base64.h"
#include "holywisp/cert.h"
#include "holywisp/ecc.h"
#include "holywisp/hw.h"
#include "holywisp/sys.h"

#include "server/redis_cert.h"
#include "test.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// ---- Helpers to build real P-256 PEM bundles and JSON blobs ----------------------------------

static void encode_pem_block(hw_buf *out, const char *label, const uint8_t *der, size_t der_len) {
	char header[64];
	char footer[64];
	snprintf(header, sizeof(header), "-----BEGIN %s-----\n", label);
	snprintf(footer, sizeof(footer), "\n-----END %s-----\n", label);
	CHECK_EQ(hw_buf_append(out, header, strlen(header)), 0);
	size_t b64_cap = HW_BASE64_LEN(der_len);
	char *b64 = malloc(b64_cap);
	CHECK(b64 != NULL, "malloc b64");
	size_t b64_len = hw_base64_encode(der, der_len, b64, b64_cap);
	CHECK(b64_len > 0, "base64 encode");
	CHECK_EQ(hw_buf_append(out, b64, b64_len), 0);
	free(b64);
	CHECK_EQ(hw_buf_append(out, footer, strlen(footer)), 0);
}

static void make_test_pem_bundle(const char *cn, hw_buf *cert_pem, hw_buf *key_pem,
                                 uint8_t priv_out[HW_P256_PRIV_LEN]) {
	uint8_t priv[HW_P256_PRIV_LEN];
	uint8_t pub[HW_P256_PUB_LEN];
	CHECK_EQ(hw_p256_keygen(priv, pub), 0);
	if (priv_out) memcpy(priv_out, priv, HW_P256_PRIV_LEN);

	int64_t now = (int64_t)time(NULL);
	hw_der cert_der;
	memset(&cert_der, 0, sizeof(cert_der));
	CHECK_EQ(hw_cert_selfsigned(priv, pub, cn, now - 60, now + 86400, &cert_der), 0);

	// SEC 1 EC PRIVATE KEY DER for P-256: SEQUENCE { INTEGER 1, OCTET STRING priv(32), [0] OID prime256v1 }
	uint8_t sec1[51];
	static const uint8_t sec1_head[7] = {0x30, 0x31, 0x02, 0x01, 0x01, 0x04, 0x20};
	static const uint8_t sec1_tail[12] = {0xa0, 0x0a, 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
	memcpy(sec1, sec1_head, 7);
	memcpy(sec1 + 7, priv, 32);
	memcpy(sec1 + 39, sec1_tail, 12);

	encode_pem_block(cert_pem, "CERTIFICATE", cert_der.der, cert_der.len);
	encode_pem_block(key_pem, "EC PRIVATE KEY", sec1, sizeof(sec1));
	hw_der_free(&cert_der);
}

static void append_json_escaped(hw_buf *out, const char *s, size_t len) {
	CHECK_EQ(hw_buf_append_u8(out, '"'), 0);
	for (size_t i = 0; i < len; i++) {
		char ch = s[i];
		if (ch == '\n') {
			CHECK_EQ(hw_buf_append(out, "\\n", 2), 0);
		} else if (ch == '\r') {
			CHECK_EQ(hw_buf_append(out, "\\r", 2), 0);
		} else if (ch == '"' || ch == '\\') {
			CHECK_EQ(hw_buf_append_u8(out, '\\'), 0);
			CHECK_EQ(hw_buf_append_u8(out, (uint8_t)ch), 0);
		} else {
			CHECK_EQ(hw_buf_append_u8(out, (uint8_t)ch), 0);
		}
	}
	CHECK_EQ(hw_buf_append_u8(out, '"'), 0);
}

// ---- Mock in-process TCP Redis server --------------------------------------------------------

#define MOCK_MAX_KV      64
#define MOCK_MAX_CLIENTS 16

typedef struct mock_kv {
	char key[256];
	char *val;
	size_t len;
	uint64_t version;
} mock_kv;

typedef struct mock_client {
	int fd;
	hw_buf rx;
	int subscribed;
	char sub_channel[128];
	int watching;
	char watch_key[256];
	uint64_t watch_version;
	int in_multi;
	int multi_del_pending;
	char multi_del_key[256];
} mock_client;

typedef struct mock_redis {
	int listen_fd;
	uint16_t port;
	int wake_fds[2];
	_Atomic int stop;
	_Atomic int get_count;
	_Atomic int sub_ready;
	pthread_t th;
	pthread_mutex_t mu;
	mock_kv kv[MOCK_MAX_KV];
	size_t kv_count;
	mock_client clients[MOCK_MAX_CLIENTS];
} mock_redis;

static void mock_send_raw(int fd, const void *buf, size_t len) {
	const uint8_t *p = (const uint8_t *)buf;
	size_t off = 0;
	while (off < len) {
		ssize_t w = send(fd, p + off, len - off, HW_MSG_NOSIGNAL);
		if (w <= 0) break;
		off += (size_t)w;
	}
}

static void mock_send_bulk(int fd, const char *data, size_t len) {
	hw_buf out;
	hw_buf_init(&out);
	char hdr[32];
	int n = snprintf(hdr, sizeof(hdr), "$%zu\r\n", len);
	hw_buf_append(&out, hdr, (size_t)n);
	if (len > 0) hw_buf_append(&out, data, len);
	hw_buf_append(&out, "\r\n", 2);
	mock_send_raw(fd, hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
}

static mock_kv *mock_kv_find(mock_redis *m, const char *key) {
	for (size_t i = 0; i < m->kv_count; i++) {
		if (strcmp(m->kv[i].key, key) == 0) return &m->kv[i];
	}
	return NULL;
}

static int mock_kv_set(mock_redis *m, const char *key, const char *val, size_t len, int nx) {
	mock_kv *e = mock_kv_find(m, key);
	if (e) {
		if (nx) return 0;
		char *copy = malloc(len + 1);
		if (!copy) return -1;
		if (len > 0) memcpy(copy, val, len);
		copy[len] = '\0';
		free(e->val);
		e->val = copy;
		e->len = len;
		e->version++;
		return 1;
	}
	if (m->kv_count >= MOCK_MAX_KV) return -1;
	e = &m->kv[m->kv_count++];
	snprintf(e->key, sizeof(e->key), "%s", key);
	e->val = malloc(len + 1);
	if (!e->val) {
		m->kv_count--;
		return -1;
	}
	if (len > 0) memcpy(e->val, val, len);
	e->val[len] = '\0';
	e->len = len;
	e->version = 1;
	return 1;
}

static int mock_kv_del(mock_redis *m, const char *key) {
	for (size_t i = 0; i < m->kv_count; i++) {
		if (strcmp(m->kv[i].key, key) == 0) {
			free(m->kv[i].val);
			if (i + 1 < m->kv_count) memmove(&m->kv[i], &m->kv[i + 1], (m->kv_count - i - 1) * sizeof(m->kv[0]));
			m->kv_count--;
			return 1;
		}
	}
	return 0;
}

static void mock_handle_cmd(mock_redis *m, mock_client *cl, const hw_resp_value *cmd) {
	if (cmd->type != HW_RESP_ARRAY || cmd->count == 0 || !cmd->elems[0].str) {
		mock_send_raw(cl->fd, "-ERR bad cmd\r\n", 14);
		return;
	}
	const char *op = cmd->elems[0].str;

	if (strcmp(op, "PING") == 0) {
		mock_send_raw(cl->fd, "+PONG\r\n", 7);
		return;
	}
	if (strcmp(op, "AUTH") == 0 || strcmp(op, "SELECT") == 0) {
		mock_send_raw(cl->fd, "+OK\r\n", 5);
		return;
	}
	if (strcmp(op, "WATCH") == 0 && cmd->count >= 2 && cmd->elems[1].str) {
		pthread_mutex_lock(&m->mu);
		mock_kv *e = mock_kv_find(m, cmd->elems[1].str);
		cl->watching = 1;
		snprintf(cl->watch_key, sizeof(cl->watch_key), "%s", cmd->elems[1].str);
		cl->watch_version = e ? e->version : 0;
		pthread_mutex_unlock(&m->mu);
		mock_send_raw(cl->fd, "+OK\r\n", 5);
		return;
	}
	if (strcmp(op, "UNWATCH") == 0) {
		cl->watching = 0;
		mock_send_raw(cl->fd, "+OK\r\n", 5);
		return;
	}
	if (strcmp(op, "MULTI") == 0) {
		cl->in_multi = 1;
		cl->multi_del_pending = 0;
		mock_send_raw(cl->fd, "+OK\r\n", 5);
		return;
	}
	if (strcmp(op, "EXEC") == 0) {
		cl->in_multi = 0;
		pthread_mutex_lock(&m->mu);
		int conflict = 0;
		if (cl->watching) {
			mock_kv *e = mock_kv_find(m, cl->watch_key);
			uint64_t cur_v = e ? e->version : 0;
			if (cur_v != cl->watch_version) conflict = 1;
			cl->watching = 0;
		}
		if (conflict) {
			pthread_mutex_unlock(&m->mu);
			mock_send_raw(cl->fd, "*-1\r\n", 5);
			return;
		}
		int deleted = 0;
		if (cl->multi_del_pending) {
			deleted = mock_kv_del(m, cl->multi_del_key);
			cl->multi_del_pending = 0;
		}
		pthread_mutex_unlock(&m->mu);
		char rep[32];
		int n = snprintf(rep, sizeof(rep), "*1\r\n:%d\r\n", deleted);
		mock_send_raw(cl->fd, rep, (size_t)n);
		return;
	}
	if (strcmp(op, "DEL") == 0 && cmd->count >= 2 && cmd->elems[1].str) {
		if (cl->in_multi) {
			cl->multi_del_pending = 1;
			snprintf(cl->multi_del_key, sizeof(cl->multi_del_key), "%s", cmd->elems[1].str);
			mock_send_raw(cl->fd, "+QUEUED\r\n", 9);
			return;
		}
		pthread_mutex_lock(&m->mu);
		int deleted = mock_kv_del(m, cmd->elems[1].str);
		pthread_mutex_unlock(&m->mu);
		char rep[32];
		int n = snprintf(rep, sizeof(rep), ":%d\r\n", deleted);
		mock_send_raw(cl->fd, rep, (size_t)n);
		return;
	}
	if (strcmp(op, "GET") == 0 && cmd->count >= 2 && cmd->elems[1].str) {
		atomic_fetch_add(&m->get_count, 1);
		pthread_mutex_lock(&m->mu);
		mock_kv *e = mock_kv_find(m, cmd->elems[1].str);
		if (!e) {
			pthread_mutex_unlock(&m->mu);
			mock_send_raw(cl->fd, "$-1\r\n", 5);
		} else {
			char *copy = malloc(e->len + 1);
			size_t clen = e->len;
			memcpy(copy, e->val, clen + 1);
			pthread_mutex_unlock(&m->mu);
			mock_send_bulk(cl->fd, copy, clen);
			free(copy);
		}
		return;
	}
	if (strcmp(op, "MGET") == 0 && cmd->count >= 2) {
		hw_buf out;
		hw_buf_init(&out);
		char hdr[32];
		int n = snprintf(hdr, sizeof(hdr), "*%zu\r\n", cmd->count - 1);
		hw_buf_append(&out, hdr, (size_t)n);
		pthread_mutex_lock(&m->mu);
		for (size_t i = 1; i < cmd->count; i++) {
			mock_kv *e = cmd->elems[i].str ? mock_kv_find(m, cmd->elems[i].str) : NULL;
			if (!e) {
				hw_buf_append(&out, "$-1\r\n", 5);
			} else {
				int bn = snprintf(hdr, sizeof(hdr), "$%zu\r\n", e->len);
				hw_buf_append(&out, hdr, (size_t)bn);
				hw_buf_append(&out, e->val, e->len);
				hw_buf_append(&out, "\r\n", 2);
			}
		}
		pthread_mutex_unlock(&m->mu);
		mock_send_raw(cl->fd, hw_buf_head(&out), hw_buf_avail(&out));
		hw_buf_free(&out);
		return;
	}
	if (strcmp(op, "SET") == 0 && cmd->count >= 3 && cmd->elems[1].str && cmd->elems[2].str) {
		int nx = 0;
		for (size_t i = 3; i < cmd->count; i++) {
			if (cmd->elems[i].str && strcmp(cmd->elems[i].str, "NX") == 0) nx = 1;
		}
		pthread_mutex_lock(&m->mu);
		int rc = mock_kv_set(m, cmd->elems[1].str, cmd->elems[2].str, cmd->elems[2].len, nx);
		pthread_mutex_unlock(&m->mu);
		if (rc == 1) {
			mock_send_raw(cl->fd, "+OK\r\n", 5);
		} else if (rc == 0) {
			mock_send_raw(cl->fd, "$-1\r\n", 5);
		} else {
			mock_send_raw(cl->fd, "-ERR full\r\n", 11);
		}
		return;
	}
	if (strcmp(op, "SUBSCRIBE") == 0 && cmd->count >= 2 && cmd->elems[1].str) {
		cl->subscribed = 1;
		snprintf(cl->sub_channel, sizeof(cl->sub_channel), "%s", cmd->elems[1].str);
		atomic_store(&m->sub_ready, 1);
		const char *ack_argv[3] = {"subscribe", cl->sub_channel, "1"};
		hw_buf out;
		hw_buf_init(&out);
		hw_resp_encode_cmd(&out, 3, ack_argv, NULL);
		mock_send_raw(cl->fd, hw_buf_head(&out), hw_buf_avail(&out));
		hw_buf_free(&out);
		return;
	}
	if (strcmp(op, "PUBLISH") == 0 && cmd->count >= 3 && cmd->elems[1].str && cmd->elems[2].str) {
		const char *ch = cmd->elems[1].str;
		const char *msg = cmd->elems[2].str;
		size_t mlen = cmd->elems[2].len;
		const char *pub_argv[3] = {"message", ch, msg};
		size_t pub_lens[3] = {7, strlen(ch), mlen};
		hw_buf frame;
		hw_buf_init(&frame);
		hw_resp_encode_cmd(&frame, 3, pub_argv, pub_lens);
		int delivered = 0;
		for (int i = 0; i < MOCK_MAX_CLIENTS; i++) {
			if (m->clients[i].fd >= 0 && m->clients[i].subscribed && strcmp(m->clients[i].sub_channel, ch) == 0) {
				mock_send_raw(m->clients[i].fd, hw_buf_head(&frame), hw_buf_avail(&frame));
				delivered++;
			}
		}
		hw_buf_free(&frame);
		char rep[32];
		int n = snprintf(rep, sizeof(rep), ":%d\r\n", delivered);
		mock_send_raw(cl->fd, rep, (size_t)n);
		return;
	}

	mock_send_raw(cl->fd, "-ERR unknown\r\n", 14);
}

static void *mock_redis_thread(void *arg) {
	mock_redis *m = (mock_redis *)arg;
	while (!atomic_load(&m->stop)) {
		struct pollfd pfds[2 + MOCK_MAX_CLIENTS];
		int map[2 + MOCK_MAX_CLIENTS];
		nfds_t nfds = 0;

		pfds[nfds].fd = m->wake_fds[0];
		pfds[nfds].events = POLLIN;
		map[nfds++] = -1;

		pfds[nfds].fd = m->listen_fd;
		pfds[nfds].events = POLLIN;
		map[nfds++] = -2;

		for (int i = 0; i < MOCK_MAX_CLIENTS; i++) {
			if (m->clients[i].fd >= 0) {
				pfds[nfds].fd = m->clients[i].fd;
				pfds[nfds].events = POLLIN;
				map[nfds++] = i;
			}
		}

		int pr = poll(pfds, nfds, 100);
		if (pr <= 0) continue;

		for (nfds_t i = 0; i < nfds; i++) {
			if (!pfds[i].revents) continue;
			if (map[i] == -1) break;
			if (map[i] == -2) {
				int cfd = accept(m->listen_fd, NULL, NULL);
				if (cfd >= 0) {
					int placed = 0;
					for (int k = 0; k < MOCK_MAX_CLIENTS; k++) {
						if (m->clients[k].fd < 0) {
							memset(&m->clients[k], 0, sizeof(m->clients[k]));
							m->clients[k].fd = cfd;
							hw_buf_init(&m->clients[k].rx);
							placed = 1;
							break;
						}
					}
					if (!placed) close(cfd);
				}
				continue;
			}

			mock_client *cl = &m->clients[map[i]];
			if (hw_buf_reserve(&cl->rx, 4096) != 0) continue;
			ssize_t r = recv(cl->fd, hw_buf_tail(&cl->rx), hw_buf_room(&cl->rx), 0);
			if (r <= 0) {
				close(cl->fd);
				cl->fd = -1;
				hw_buf_free(&cl->rx);
				continue;
			}
			hw_buf_commit(&cl->rx, (size_t)r);
			while (hw_buf_avail(&cl->rx) > 0) {
				hw_resp_value cmd;
				size_t used = 0;
				int rc = hw_resp_parse(hw_buf_head(&cl->rx), hw_buf_avail(&cl->rx), &cmd, &used);
				if (rc <= 0) break;
				hw_buf_consume(&cl->rx, used);
				mock_handle_cmd(m, cl, &cmd);
				hw_resp_value_free(&cmd);
			}
		}
	}
	return NULL;
}

static void mock_redis_start(mock_redis *m) {
	memset(m, 0, sizeof(*m));
	pthread_mutex_init(&m->mu, NULL);
	for (int i = 0; i < MOCK_MAX_CLIENTS; i++) m->clients[i].fd = -1;
	CHECK_EQ(pipe(m->wake_fds), 0);

	m->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(m->listen_fd >= 0, "socket");
	int one = 1;
	setsockopt(m->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sin.sin_port = 0;
	CHECK_EQ(bind(m->listen_fd, (struct sockaddr *)&sin, sizeof(sin)), 0);
	socklen_t slen = sizeof(sin);
	CHECK_EQ(getsockname(m->listen_fd, (struct sockaddr *)&sin, &slen), 0);
	m->port = ntohs(sin.sin_port);
	CHECK_EQ(listen(m->listen_fd, 16), 0);
	CHECK_EQ(pthread_create(&m->th, NULL, mock_redis_thread, m), 0);
}

static void mock_redis_stop(mock_redis *m) {
	atomic_store(&m->stop, 1);
	uint8_t b = 1;
	ssize_t ignored = write(m->wake_fds[1], &b, 1);
	(void)ignored;
	pthread_join(m->th, NULL);
	for (int i = 0; i < MOCK_MAX_CLIENTS; i++) {
		if (m->clients[i].fd >= 0) {
			close(m->clients[i].fd);
			hw_buf_free(&m->clients[i].rx);
		}
	}
	for (size_t i = 0; i < m->kv_count; i++) free(m->kv[i].val);
	close(m->listen_fd);
	close(m->wake_fds[0]);
	close(m->wake_fds[1]);
	pthread_mutex_destroy(&m->mu);
}

// ---- Unit test cases -------------------------------------------------------------------------

static void test_resp_codec(void) {
	// Command encoding (including binary data with embedded NUL).
	hw_buf b;
	hw_buf_init(&b);
	const char *argv[3] = {"SET", "k", "a\0b"};
	size_t lens[3] = {3, 1, 3};
	CHECK_EQ(hw_resp_encode_cmd(&b, 3, argv, lens), 0);
	const char expect[] = "*3\r\n$3\r\nSET\r\n$1\r\nk\r\n$3\r\na\0b\r\n";
	CHECK_EQ(hw_buf_avail(&b), sizeof(expect) - 1);
	CHECK(memcmp(hw_buf_head(&b), expect, sizeof(expect) - 1) == 0, "encoded cmd matches");
	hw_buf_free(&b);

	hw_resp_value v;
	size_t used = 0;

	// Simple string
	const char *s1 = "+OK\r\n";
	CHECK_EQ(hw_resp_parse((const uint8_t *)s1, strlen(s1), &v, &used), 1);
	CHECK_EQ(v.type, HW_RESP_SIMPLE_STRING);
	CHECK_STR(v.str, "OK");
	CHECK_EQ(used, 5u);
	hw_resp_value_free(&v);

	// Error
	const char *s2 = "-ERR nope\r\n";
	CHECK_EQ(hw_resp_parse((const uint8_t *)s2, strlen(s2), &v, &used), 1);
	CHECK_EQ(v.type, HW_RESP_ERROR);
	CHECK_STR(v.str, "ERR nope");
	hw_resp_value_free(&v);

	// Integer
	const char *s3 = ":-42\r\n";
	CHECK_EQ(hw_resp_parse((const uint8_t *)s3, strlen(s3), &v, &used), 1);
	CHECK_EQ(v.type, HW_RESP_INTEGER);
	CHECK_EQ(v.integer, -42);
	hw_resp_value_free(&v);

	// Bulk string + null bulk
	const char *s4 = "$5\r\nhello\r\n";
	CHECK_EQ(hw_resp_parse((const uint8_t *)s4, strlen(s4), &v, &used), 1);
	CHECK_EQ(v.type, HW_RESP_BULK_STRING);
	CHECK_STR(v.str, "hello");
	CHECK_EQ(v.len, 5u);
	hw_resp_value_free(&v);

	const char *s5 = "$-1\r\n";
	CHECK_EQ(hw_resp_parse((const uint8_t *)s5, strlen(s5), &v, &used), 1);
	CHECK_EQ(v.type, HW_RESP_NULL);
	hw_resp_value_free(&v);

	// Array
	const char *s6 = "*2\r\n$3\r\nfoo\r\n:7\r\n";
	CHECK_EQ(hw_resp_parse((const uint8_t *)s6, strlen(s6), &v, &used), 1);
	CHECK_EQ(v.type, HW_RESP_ARRAY);
	CHECK_EQ(v.count, 2u);
	CHECK_STR(v.elems[0].str, "foo");
	CHECK_EQ(v.elems[1].integer, 7);
	hw_resp_value_free(&v);

	// RESP3: null, bool, verbatim, map
	const char *r3_null = "_\r\n";
	CHECK_EQ(hw_resp_parse((const uint8_t *)r3_null, strlen(r3_null), &v, &used), 1);
	CHECK_EQ(v.type, HW_RESP_NULL);
	hw_resp_value_free(&v);

	const char *r3_bool = "#t\r\n";
	CHECK_EQ(hw_resp_parse((const uint8_t *)r3_bool, strlen(r3_bool), &v, &used), 1);
	CHECK_EQ(v.type, HW_RESP_BOOL);
	CHECK_EQ(v.integer, 1);
	hw_resp_value_free(&v);

	const char *r3_verb = "=15\r\ntxt:Some string\r\n";
	CHECK_EQ(hw_resp_parse((const uint8_t *)r3_verb, strlen(r3_verb), &v, &used), 1);
	CHECK_EQ(v.type, HW_RESP_VERBATIM);
	CHECK_STR(v.verbatim_fmt, "txt");
	CHECK_STR(v.str, "Some string");
	hw_resp_value_free(&v);

	const char *r3_map = "%2\r\n+a\r\n:1\r\n+b\r\n:2\r\n";
	CHECK_EQ(hw_resp_parse((const uint8_t *)r3_map, strlen(r3_map), &v, &used), 1);
	CHECK_EQ(v.type, HW_RESP_MAP);
	CHECK_EQ(v.count, 2u);
	CHECK_STR(v.elems[0].str, "a");
	CHECK_EQ(v.elems[1].integer, 1);
	CHECK_STR(v.elems[2].str, "b");
	CHECK_EQ(v.elems[3].integer, 2);
	hw_resp_value_free(&v);

	// Partial frame returns 0; invalid tag returns -1.
	CHECK_EQ(hw_resp_parse((const uint8_t *)"$5\r\nhel", 7, &v, &used), 0);
	CHECK_EQ(hw_resp_parse((const uint8_t *)"?bad\r\n", 6, &v, &used), -1);
}

static void test_url_parsing(void) {
	hw_redis_config cfg;
	hw_redis_config_defaults(&cfg);
	CHECK_EQ(hw_redis_parse_url("redis://alice:secret@10.0.0.5:6380/3", &cfg), 0);
	CHECK_STR(cfg.username, "alice");
	CHECK_STR(cfg.password, "secret");
	CHECK_STR(cfg.host, "10.0.0.5");
	CHECK_EQ(cfg.port, 6380);
	CHECK_EQ(cfg.db, 3);

	hw_redis_config_defaults(&cfg);
	CHECK_EQ(hw_redis_parse_url("unix:///var/run/redis.sock", &cfg), 0);
	CHECK_STR(cfg.unix_path, "/var/run/redis.sock");

	hw_redis_config_defaults(&cfg);
	CHECK_EQ(hw_redis_parse_url("127.0.0.1:6399", &cfg), 0);
	CHECK_STR(cfg.host, "127.0.0.1");
	CHECK_EQ(cfg.port, 6399);
}

static void test_redis_pipeline_and_locks(void) {
	mock_redis srv;
	mock_redis_start(&srv);

	hw_redis_config cfg;
	hw_redis_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = srv.port;
	snprintf(cfg.password, sizeof(cfg.password), "testpass");
	cfg.db = 1;

	hw_redis *r = hw_redis_new(&cfg);
	CHECK(r != NULL, "hw_redis_new");

	// Pipelined SET + SET + MGET.
	const char *c1[3] = {"SET", "k1", "v1"};
	const char *c2[3] = {"SET", "k2", "v2"};
	const char *c3[3] = {"MGET", "k1", "k2"};
	hw_redis_cmd_spec specs[3] = {{3, c1, NULL}, {3, c2, NULL}, {3, c3, NULL}};
	hw_resp_value reps[3];
	CHECK_EQ(hw_redis_pipeline(r, specs, 3, reps), 0);
	CHECK_STR(reps[0].str, "OK");
	CHECK_STR(reps[1].str, "OK");
	CHECK_EQ(reps[2].type, HW_RESP_ARRAY);
	CHECK_EQ(reps[2].count, 2u);
	CHECK_STR(reps[2].elems[0].str, "v1");
	CHECK_STR(reps[2].elems[1].str, "v2");
	for (int i = 0; i < 3; i++) hw_resp_value_free(&reps[i]);

	// Distributed lock acquire / contention / wrong-token release / owner release.
	CHECK_EQ(hw_redis_lock_acquire(r, "lock:example.com", "node-a", 5000), 1);
	CHECK_EQ(hw_redis_lock_acquire(r, "lock:example.com", "node-b", 5000), 0);
	CHECK_EQ(hw_redis_lock_release(r, "lock:example.com", "node-b"), 0);
	CHECK_EQ(hw_redis_lock_release(r, "lock:example.com", "node-a"), 1);
	CHECK_EQ(hw_redis_lock_acquire(r, "lock:example.com", "node-b", 5000), 1);
	CHECK_EQ(hw_redis_lock_release(r, "lock:example.com", "node-b"), 1);

	hw_redis_free(r);
	mock_redis_stop(&srv);
}

static void test_cert_cache_lru_ttl_pubsub_and_acme(void) {
	mock_redis srv;
	mock_redis_start(&srv);

	// Generate three real self-signed P-256 certs.
	hw_buf cert_a, key_a, cert_b, key_b, cert_c, key_c;
	hw_buf_init(&cert_a);
	hw_buf_init(&key_a);
	hw_buf_init(&cert_b);
	hw_buf_init(&key_b);
	hw_buf_init(&cert_c);
	hw_buf_init(&key_c);
	uint8_t priv_a[HW_P256_PRIV_LEN];
	uint8_t priv_b[HW_P256_PRIV_LEN];
	make_test_pem_bundle("a.example.com", &cert_a, &key_a, priv_a);
	make_test_pem_bundle("b.example.com", &cert_b, &key_b, priv_b);
	make_test_pem_bundle("c.example.com", &cert_c, &key_c, NULL);

	// Store A as a plain PEM bundle under primary pattern.
	hw_buf bundle_a;
	hw_buf_init(&bundle_a);
	hw_buf_append(&bundle_a, hw_buf_head(&cert_a), hw_buf_avail(&cert_a));
	hw_buf_append(&bundle_a, hw_buf_head(&key_a), hw_buf_avail(&key_a));

	// Store B as lua-resty-auto-ssl JSON under fallback pattern "ssl:%s:latest".
	hw_buf json_b;
	hw_buf_init(&json_b);
	hw_buf_append(&json_b, "{\"fullchain_pem\":", 17);
	append_json_escaped(&json_b, (const char *)hw_buf_head(&cert_b), hw_buf_avail(&cert_b));
	hw_buf_append(&json_b, ",\"privkey_pem\":", 15);
	append_json_escaped(&json_b, (const char *)hw_buf_head(&key_b), hw_buf_avail(&key_b));
	hw_buf_append(&json_b, "}", 1);

	// Store C as plain PEM bundle.
	hw_buf bundle_c;
	hw_buf_init(&bundle_c);
	hw_buf_append(&bundle_c, hw_buf_head(&cert_c), hw_buf_avail(&cert_c));
	hw_buf_append(&bundle_c, hw_buf_head(&key_c), hw_buf_avail(&key_c));

	// Populate mock Redis via a separate admin client.
	hw_redis_config rcfg;
	hw_redis_config_defaults(&rcfg);
	snprintf(rcfg.host, sizeof(rcfg.host), "127.0.0.1");
	rcfg.port = srv.port;
	hw_redis *admin = hw_redis_new(&rcfg);
	CHECK(admin != NULL, "admin client");
	CHECK_EQ(hw_redis_set(admin, "holywisp:cert:a.example.com", hw_buf_head(&bundle_a), hw_buf_avail(&bundle_a), 0), 0);
	CHECK_EQ(hw_redis_set(admin, "ssl:b.example.com:latest", hw_buf_head(&json_b), hw_buf_avail(&json_b), 0), 0);
	CHECK_EQ(hw_redis_set(admin, "holywisp:cert:c.example.com", hw_buf_head(&bundle_c), hw_buf_avail(&bundle_c), 0), 0);

	// Create cert cache with max_entries=2, ttl_s=1, pubsub invalidation enabled.
	hw_cert_cache_config ccfg;
	hw_cert_cache_config_defaults(&ccfg);
	ccfg.redis = rcfg;
	ccfg.max_entries = 2;
	ccfg.ttl_s = 1;
	ccfg.negative_ttl_s = 5;
	snprintf(ccfg.fallback_key_pattern, sizeof(ccfg.fallback_key_pattern), "ssl:%%s:latest");
	hw_cert_cache *cache = hw_cert_cache_new(&ccfg);
	CHECK(cache != NULL, "hw_cert_cache_new");

	// Wait briefly for pub/sub subscriber thread to complete SUBSCRIBE.
	for (int i = 0; i < 50 && !atomic_load(&srv.sub_ready); i++) usleep(10000);
	CHECK_EQ(atomic_load(&srv.sub_ready), 1);

	// 1) Cache miss for A -> fetches from Redis; verify private key & chain.
	hw_cached_cert *cc = NULL;
	int gets_before = atomic_load(&srv.get_count);
	CHECK_EQ(hw_cert_cache_get(cache, "A.Example.Com.", &cc), 1);
	CHECK(cc != NULL && cc->chain_len == 1, "cert A loaded");
	CHECK(memcmp(cc->priv_key, priv_a, HW_P256_PRIV_LEN) == 0, "priv_a matches");
	CHECK(atomic_load(&srv.get_count) > gets_before, "miss hit Redis");
	hw_cached_cert_unref(cc);

	// 2) Cache hit for A -> does NOT hit Redis.
	gets_before = atomic_load(&srv.get_count);
	CHECK_EQ(hw_cert_cache_get(cache, "a.example.com", &cc), 1);
	CHECK_EQ(atomic_load(&srv.get_count), gets_before);
	hw_cached_cert_unref(cc);

	// 3) Fallback key pattern + JSON format for B.
	CHECK_EQ(hw_cert_cache_get(cache, "b.example.com", &cc), 1);
	CHECK(cc != NULL && cc->chain_len == 1, "cert B loaded from JSON fallback");
	CHECK(memcmp(cc->priv_key, priv_b, HW_P256_PRIV_LEN) == 0, "priv_b matches");
	hw_cached_cert_unref(cc);
	CHECK_EQ(hw_cert_cache_size(cache), 2u);

	// 4) Touch A so B becomes LRU, then insert C -> B is evicted, A remains cached.
	CHECK_EQ(hw_cert_cache_get(cache, "a.example.com", &cc), 1);
	hw_cached_cert_unref(cc);
	CHECK_EQ(hw_cert_cache_get(cache, "c.example.com", &cc), 1);
	hw_cached_cert_unref(cc);
	CHECK_EQ(hw_cert_cache_size(cache), 2u);

	gets_before = atomic_load(&srv.get_count);
	CHECK_EQ(hw_cert_cache_get(cache, "a.example.com", &cc), 1);
	CHECK_EQ(atomic_load(&srv.get_count), gets_before); // A still cached
	hw_cached_cert_unref(cc);

	// 5) Pub/Sub instant invalidation for A.
	const char *pub_argv[3] = {"PUBLISH", "holywisp:cert:invalidate", "a.example.com"};
	hw_resp_value pub_rep;
	CHECK_EQ(hw_redis_cmd(admin, 3, pub_argv, NULL, &pub_rep), 0);
	CHECK_EQ(pub_rep.type, HW_RESP_INTEGER);
	CHECK_EQ(pub_rep.integer, 1);
	hw_resp_value_free(&pub_rep);

	for (int i = 0; i < 50 && hw_cert_cache_size(cache) == 2; i++) usleep(10000);
	CHECK_EQ(hw_cert_cache_size(cache), 1u);

	// Next lookup for A hits Redis again.
	gets_before = atomic_load(&srv.get_count);
	CHECK_EQ(hw_cert_cache_get(cache, "a.example.com", &cc), 1);
	CHECK(atomic_load(&srv.get_count) > gets_before, "post-invalidation miss hit Redis");
	hw_cached_cert_unref(cc);

	// 6) Negative cache for unknown SNI.
	CHECK_EQ(hw_cert_cache_get(cache, "unknown.example.com", &cc), 0);
	gets_before = atomic_load(&srv.get_count);
	CHECK_EQ(hw_cert_cache_get(cache, "unknown.example.com", &cc), 0);
	CHECK_EQ(atomic_load(&srv.get_count), gets_before); // negative cache hit

	// 7) TTL expiration (ttl_s = 1): reload A, sleep 1100 ms, verify re-fetch.
	CHECK_EQ(hw_cert_cache_get(cache, "a.example.com", &cc), 1);
	hw_cached_cert_unref(cc);
	usleep(1150000);
	gets_before = atomic_load(&srv.get_count);
	CHECK_EQ(hw_cert_cache_get(cache, "a.example.com", &cc), 1);
	CHECK(atomic_load(&srv.get_count) > gets_before, "expired entry re-fetched");
	hw_cached_cert_unref(cc);

	// 8) ACME HTTP-01 challenge token store + distributed ACME lock.
	char auth_buf[256];
	CHECK_EQ(hw_cert_cache_acme_set(cache, "tok123", "tok123.thumbprint-xyz", 60000), 0);
	CHECK_EQ(hw_cert_cache_acme_get(cache, "tok123", auth_buf, sizeof(auth_buf)), 1);
	CHECK_STR(auth_buf, "tok123.thumbprint-xyz");
	CHECK_EQ(hw_cert_cache_acme_del(cache, "tok123"), 0);
	CHECK_EQ(hw_cert_cache_acme_get(cache, "tok123", auth_buf, sizeof(auth_buf)), 0);

	CHECK_EQ(hw_cert_cache_lock_acquire(cache, "a.example.com", "edge-1", 10000), 1);
	CHECK_EQ(hw_cert_cache_lock_acquire(cache, "a.example.com", "edge-2", 10000), 0);
	CHECK_EQ(hw_cert_cache_lock_release(cache, "a.example.com", "edge-1"), 1);

	hw_cert_cache_free(cache);
	hw_redis_free(admin);
	hw_buf_free(&cert_a);
	hw_buf_free(&key_a);
	hw_buf_free(&cert_b);
	hw_buf_free(&key_b);
	hw_buf_free(&cert_c);
	hw_buf_free(&key_c);
	hw_buf_free(&bundle_a);
	hw_buf_free(&json_b);
	hw_buf_free(&bundle_c);
	mock_redis_stop(&srv);
}

int main(void) {
	RUN(test_resp_codec);
	RUN(test_url_parsing);
	RUN(test_redis_pipeline_and_locks);
	RUN(test_cert_cache_lru_ttl_pubsub_and_acme);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
