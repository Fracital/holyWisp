/*
 * tests/test_edge_dispatch.c - unit tests for unified HTTP/HTTPS edge request dispatcher:
 * :80 ACME HTTP-01 challenge lookup and forwarding table, :80 HTTP->HTTPS 301 redirects,
 * divide.eli.gift :8006 redirect, BYOD (linkroute:v1) resolution and fallback, route matching,
 * and hw_hdr_norm + hw_cdn_cache HIT/MISS roundtrip.
 */
#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/sys.h"

#include "server/edge_dispatch.h"
#include "test.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

// ---- Minimal in-process mock TCP Redis server (GET, SET, HMGET) ------------------------------

#define MOCK_KV_MAX 32

typedef struct mock_kv {
	char key[256];
	char val[512];
} mock_kv;

typedef struct mock_redis {
	int listen_fd;
	uint16_t port;
	pthread_t thr;
	_Atomic int stop;
	pthread_mutex_t mu;
	mock_kv kv[MOCK_KV_MAX];
	size_t kv_count;
	mock_kv hash[MOCK_KV_MAX];
	size_t hash_count;
} mock_redis;

static void mock_redis_set_hash(mock_redis *mr, const char *field, const char *val) {
	pthread_mutex_lock(&mr->mu);
	for (size_t i = 0; i < mr->hash_count; i++) {
		if (strcmp(mr->hash[i].key, field) == 0) {
			snprintf(mr->hash[i].val, sizeof(mr->hash[i].val), "%s", val);
			pthread_mutex_unlock(&mr->mu);
			return;
		}
	}
	if (mr->hash_count < MOCK_KV_MAX) {
		snprintf(mr->hash[mr->hash_count].key, sizeof(mr->hash[0].key), "%s", field);
		snprintf(mr->hash[mr->hash_count].val, sizeof(mr->hash[0].val), "%s", val);
		mr->hash_count++;
	}
	pthread_mutex_unlock(&mr->mu);
}

static void send_all(int fd, const void *buf, size_t len) {
	const uint8_t *p = (const uint8_t *)buf;
	size_t sent = 0;
	while (sent < len) {
		ssize_t n = send(fd, p + sent, len - sent, HW_MSG_NOSIGNAL);
		if (n <= 0) {
			if (n < 0 && errno == EINTR) continue;
			return;
		}
		sent += (size_t)n;
	}
}

static void mock_redis_handle_cmd(mock_redis *mr, int fd, const hw_resp_value *cmd) {
	if (cmd->type != HW_RESP_ARRAY || cmd->count == 0 || cmd->elems[0].type != HW_RESP_BULK_STRING) {
		const char *err = "-ERR bad command\r\n";
		send_all(fd, err, strlen(err));
		return;
	}
	const char *op = cmd->elems[0].str;

	if (strcasecmp(op, "SET") == 0 && cmd->count >= 3) {
		const char *k = cmd->elems[1].str;
		const char *v = cmd->elems[2].str;
		pthread_mutex_lock(&mr->mu);
		int updated = 0;
		for (size_t i = 0; i < mr->kv_count; i++) {
			if (strcmp(mr->kv[i].key, k) == 0) {
				snprintf(mr->kv[i].val, sizeof(mr->kv[i].val), "%s", v);
				updated = 1;
				break;
			}
		}
		if (!updated && mr->kv_count < MOCK_KV_MAX) {
			snprintf(mr->kv[mr->kv_count].key, sizeof(mr->kv[0].key), "%s", k);
			snprintf(mr->kv[mr->kv_count].val, sizeof(mr->kv[0].val), "%s", v);
			mr->kv_count++;
		}
		pthread_mutex_unlock(&mr->mu);
		const char *ok = "+OK\r\n";
		send_all(fd, ok, strlen(ok));
		return;
	}

	if (strcasecmp(op, "GET") == 0 && cmd->count >= 2) {
		const char *k = cmd->elems[1].str;
		char found[512];
		int has = 0;
		pthread_mutex_lock(&mr->mu);
		for (size_t i = 0; i < mr->kv_count; i++) {
			if (strcmp(mr->kv[i].key, k) == 0) {
				snprintf(found, sizeof(found), "%s", mr->kv[i].val);
				has = 1;
				break;
			}
		}
		pthread_mutex_unlock(&mr->mu);
		if (!has) {
			const char *nil = "$-1\r\n";
			send_all(fd, nil, strlen(nil));
		} else {
			char resp[600];
			int n = snprintf(resp, sizeof(resp), "$%zu\r\n%s\r\n", strlen(found), found);
			if (n > 0) send_all(fd, resp, (size_t)n);
		}
		return;
	}

	if (strcasecmp(op, "HMGET") == 0 && cmd->count >= 3) {
		hw_buf out;
		hw_buf_init(&out);
		size_t nfields = cmd->count - 2;
		char hdr[32];
		int hn = snprintf(hdr, sizeof(hdr), "*%zu\r\n", nfields);
		if (hn > 0) (void)hw_buf_append(&out, hdr, (size_t)hn);

		pthread_mutex_lock(&mr->mu);
		for (size_t f = 2; f < cmd->count; f++) {
			const char *field = cmd->elems[f].str;
			const char *val = NULL;
			for (size_t i = 0; i < mr->hash_count; i++) {
				if (strcmp(mr->hash[i].key, field) == 0) {
					val = mr->hash[i].val;
					break;
				}
			}
			if (!val) {
				(void)hw_buf_append(&out, "$-1\r\n", 5);
			} else {
				char elem[600];
				int en = snprintf(elem, sizeof(elem), "$%zu\r\n%s\r\n", strlen(val), val);
				if (en > 0) (void)hw_buf_append(&out, elem, (size_t)en);
			}
		}
		pthread_mutex_unlock(&mr->mu);

		send_all(fd, out.data, out.len);
		hw_buf_free(&out);
		return;
	}

	const char *ok = "+OK\r\n";
	send_all(fd, ok, strlen(ok));
}

static void *mock_redis_thread(void *arg) {
	mock_redis *mr = (mock_redis *)arg;
	int clients[8];
	hw_buf bufs[8];
	size_t nclients = 0;

	while (!atomic_load(&mr->stop)) {
		struct pollfd pfds[9];
		pfds[0].fd = mr->listen_fd;
		pfds[0].events = POLLIN;
		pfds[0].revents = 0;
		for (size_t i = 0; i < nclients; i++) {
			pfds[1 + i].fd = clients[i];
			pfds[1 + i].events = POLLIN;
			pfds[1 + i].revents = 0;
		}

		int pr = poll(pfds, (nfds_t)(1 + nclients), 25);
		if (pr <= 0) continue;

		if ((pfds[0].revents & POLLIN) && nclients < 8) {
			int cfd = accept(mr->listen_fd, NULL, NULL);
			if (cfd >= 0) {
				clients[nclients] = cfd;
				hw_buf_init(&bufs[nclients]);
				nclients++;
			}
		}

		for (size_t i = 0; i < nclients;) {
			if (pfds[1 + i].revents & (POLLIN | POLLHUP | POLLERR)) {
				uint8_t tmp[4096];
				ssize_t n = recv(clients[i], tmp, sizeof(tmp), 0);
				if (n <= 0) {
					close(clients[i]);
					hw_buf_free(&bufs[i]);
					clients[i] = clients[nclients - 1];
					bufs[i] = bufs[nclients - 1];
					pfds[1 + i] = pfds[nclients];
					nclients--;
					continue;
				}
				(void)hw_buf_append(&bufs[i], tmp, (size_t)n);
				for (;;) {
					hw_resp_value cmd;
					memset(&cmd, 0, sizeof(cmd));
					size_t consumed = 0;
					int rc = hw_resp_parse(bufs[i].data, bufs[i].len, &cmd, &consumed);
					if (rc == 1) {
						mock_redis_handle_cmd(mr, clients[i], &cmd);
						hw_resp_value_free(&cmd);
						hw_buf_consume(&bufs[i], consumed);
					} else {
						break;
					}
				}
			}
			i++;
		}
	}

	for (size_t i = 0; i < nclients; i++) {
		close(clients[i]);
		hw_buf_free(&bufs[i]);
	}
	return NULL;
}

static void mock_redis_start(mock_redis *mr) {
	memset(mr, 0, sizeof(*mr));
	pthread_mutex_init(&mr->mu, NULL);
	atomic_init(&mr->stop, 0);

	mr->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(mr->listen_fd >= 0, "socket");
	int one = 1;
	setsockopt(mr->listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	CHECK_EQ(bind(mr->listen_fd, (struct sockaddr *)&addr, sizeof(addr)), 0);
	CHECK_EQ(listen(mr->listen_fd, 8), 0);

	socklen_t alen = sizeof(addr);
	CHECK_EQ(getsockname(mr->listen_fd, (struct sockaddr *)&addr, &alen), 0);
	mr->port = ntohs(addr.sin_port);

	CHECK_EQ(pthread_create(&mr->thr, NULL, mock_redis_thread, mr), 0);
}

static void mock_redis_stop(mock_redis *mr) {
	atomic_store(&mr->stop, 1);
	pthread_join(mr->thr, NULL);
	close(mr->listen_fd);
	pthread_mutex_destroy(&mr->mu);
}

// ---- Fake clock for deterministic CDN TTL tests ----------------------------------------------

typedef struct fake_clock {
	uint64_t now_ms;
} fake_clock;

static uint64_t fake_clock_now(void *ctx) {
	return ((fake_clock *)ctx)->now_ms;
}

// ---- Tests -----------------------------------------------------------------------------------

static void test_http80_redirects_and_acme_forwards(void) {
	hw_edge_dispatcher disp;
	hw_edge_dispatcher_init(&disp);

	// Default ACME-forward table entries.
	const hw_edge_acme_forward *f1 = hw_edge_lookup_acme_forward(&disp, "divide.eli.gift");
	CHECK(f1 != NULL, "divide.eli.gift forward present");
	CHECK_STR(f1->upstream_host, "172.16.5.1");
	CHECK_EQ(f1->upstream_port, 80);

	const hw_edge_acme_forward *f2 = hw_edge_lookup_acme_forward(&disp, "91.199.82.174:80");
	CHECK(f2 != NULL, "91.199.82.174 forward present");
	CHECK_STR(f2->upstream_host, "172.16.5.48");
	CHECK_EQ(f2->upstream_port, 80);

	CHECK(hw_edge_lookup_acme_forward(&disp, "wisp.baby") == NULL, "unrelated host not in forward table");

	char out[1024];
	size_t out_len = 0;

	// Standard HTTP -> HTTPS 301 redirect (with uppercase host and :80 port).
	CHECK_EQ(hw_edge_handle_http80(&disp, "Wisp.Baby:80", "/speed", "/speed?q=1", out, sizeof(out), &out_len), 1);
	CHECK_EQ(out_len, strlen(out));
	CHECK_STR(out, "HTTP/1.1 301 Moved Permanently\r\n"
	               "Location: https://wisp.baby/speed?q=1\r\n"
	               "X-Content-Type-Options: nosniff\r\n"
	               "Content-Length: 0\r\n"
	               "Connection: close\r\n"
	               "\r\n");

	// divide.eli.gift redirects to :8006.
	CHECK_EQ(hw_edge_handle_http80(&disp, "DIVIDE.ELI.GIFT", "/", "/#v1:0:18", out, sizeof(out), &out_len), 1);
	CHECK_STR(out, "HTTP/1.1 301 Moved Permanently\r\n"
	               "Location: https://divide.eli.gift:8006/#v1:0:18\r\n"
	               "X-Content-Type-Options: nosniff\r\n"
	               "Content-Length: 0\r\n"
	               "Connection: close\r\n"
	               "\r\n");

	// ACME challenge for a forwarded host without local cert_cache returns 0 (forward upstream).
	CHECK_EQ(hw_edge_handle_http80(&disp, "divide.eli.gift", "/.well-known/acme-challenge/tok123",
	                               "/.well-known/acme-challenge/tok123", out, sizeof(out), &out_len),
	         0);
	CHECK_EQ(hw_edge_handle_http80(&disp, "91.199.82.174", "/.well-known/acme-challenge/tok456",
	                               "/.well-known/acme-challenge/tok456", out, sizeof(out), &out_len),
	         0);

	// ACME challenge for a non-forwarded host with missing token returns 404 (handled = 1).
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby", "/.well-known/acme-challenge/missing",
	                               "/.well-known/acme-challenge/missing", out, sizeof(out), &out_len),
	         1);
	CHECK(strstr(out, "HTTP/1.1 404 Not Found\r\n") == out, "missing acme token 404");

	// CR/LF header injection, open redirects, control chars, and invalid Host chars must be rejected.
	CHECK_EQ(hw_edge_handle_http80(&disp, "evil.com\r\nX-Inject: 1", "/", "/", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby", "/", "/\r\nSet-Cookie: pwn=1", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby", "//evil.com", "//evil.com", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby", "/\\evil.com", "/\\evil.com", out, sizeof(out), &out_len), -1);
	CHECK_EQ(
	    hw_edge_handle_http80(&disp, "wisp.baby", "http://evil.com", "http://evil.com", out, sizeof(out), &out_len),
	    -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby", "/", "/bad\x7furi", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "evil.com@wisp.baby", "/", "/", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby/evil", "/", "/", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby?q=1", "/", "/", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby#frag", "/", "/", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby:99999", "/", "/", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby:0", "/", "/", out, sizeof(out), &out_len), -1);
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby:abc", "/", "/", out, sizeof(out), &out_len), -1);
	// Bracketed IPv6 host with valid port is accepted.
	CHECK_EQ(hw_edge_handle_http80(&disp, "[::1]:80", "/", "/", out, sizeof(out), &out_len), 1);
	CHECK(strstr(out, "Location: https://[::1]/\r\n") != NULL, "ipv6 redirect");
	// ACME traversal token returns 404 with nosniff.
	CHECK_EQ(hw_edge_handle_http80(&disp, "wisp.baby", "/.well-known/acme-challenge/..%2fetc",
	                               "/.well-known/acme-challenge/..%2fetc", out, sizeof(out), &out_len),
	         1);
	CHECK(strstr(out, "HTTP/1.1 404 Not Found\r\n") == out, "bad acme token 404");
	CHECK(strstr(out, "X-Content-Type-Options: nosniff\r\n") != NULL, "404 nosniff");
}

static void test_http80_acme_redis_lookup(void) {
	mock_redis mr;
	mock_redis_start(&mr);

	hw_cert_cache_config ccfg;
	hw_cert_cache_config_defaults(&ccfg);
	snprintf(ccfg.redis.host, sizeof(ccfg.redis.host), "%s", "127.0.0.1");
	ccfg.redis.port = mr.port;
	hw_cert_cache *cc = hw_cert_cache_new(&ccfg);
	CHECK(cc != NULL, "hw_cert_cache_new");

	CHECK_EQ(hw_cert_cache_acme_set(cc, "abc123_XYZ-token", "abc123_XYZ-token.thumbprint999", 60000), 0);

	hw_edge_dispatcher disp;
	hw_edge_dispatcher_init(&disp);
	disp.cert_cache = cc;

	char out[1024];
	size_t out_len = 0;
	CHECK_EQ(hw_edge_handle_http80(&disp, "byod.fracit.al", "/.well-known/acme-challenge/abc123_XYZ-token",
	                               "/.well-known/acme-challenge/abc123_XYZ-token", out, sizeof(out), &out_len),
	         1);
	CHECK_EQ(out_len, strlen(out));
	CHECK_STR(out, "HTTP/1.1 200 OK\r\n"
	               "Content-Type: text/plain\r\n"
	               "X-Content-Type-Options: nosniff\r\n"
	               "Content-Length: 30\r\n"
	               "Connection: close\r\n"
	               "\r\n"
	               "abc123_XYZ-token.thumbprint999");

	// Unknown token still yields 404 for normal host.
	CHECK_EQ(hw_edge_handle_http80(&disp, "byod.fracit.al", "/.well-known/acme-challenge/no-such-token",
	                               "/.well-known/acme-challenge/no-such-token", out, sizeof(out), &out_len),
	         1);
	CHECK(strstr(out, "HTTP/1.1 404 Not Found\r\n") == out, "unknown token 404");

	hw_cert_cache_free(cc);
	mock_redis_stop(&mr);
}

static void test_byod_resolution_and_fallback(void) {
	// 1. NULL byod router falls back to "fracital".
	hw_edge_dispatcher disp_null;
	hw_edge_dispatcher_init(&disp_null);
	char site[HW_BYOD_SITE_MAX];
	CHECK_EQ(hw_edge_resolve_byod(&disp_null, "unregistered.example.com", site, sizeof(site)), 0);
	CHECK_STR(site, "fracital");

	// 2. Live mock Redis linkroute:v1 lookup.
	mock_redis mr;
	mock_redis_start(&mr);
	mock_redis_set_hash(&mr, "__ready", "1");
	mock_redis_set_hash(&mr, "abstract.edu", "abstract");
	mock_redis_set_hash(&mr, "holy.example", "holyunblocker");

	hw_redis_config rcfg;
	hw_redis_config_defaults(&rcfg);
	snprintf(rcfg.host, sizeof(rcfg.host), "%s", "127.0.0.1");
	rcfg.port = mr.port;
	hw_redis *redis = hw_redis_new(&rcfg);
	CHECK(redis != NULL, "hw_redis_new");

	hw_byod_config bcfg;
	hw_byod_config_defaults(&bcfg);
	hw_byod_router *byod = hw_byod_router_new(redis, &bcfg);
	CHECK(byod != NULL, "hw_byod_router_new");

	hw_edge_dispatcher disp;
	hw_edge_dispatcher_init(&disp);
	disp.byod = byod;

	// Registered suffix match.
	CHECK_EQ(hw_edge_resolve_byod(&disp, "www.math.abstract.edu:443", site, sizeof(site)), 0);
	CHECK_STR(site, "abstract");

	CHECK_EQ(hw_edge_resolve_byod(&disp, "holy.example", site, sizeof(site)), 0);
	CHECK_STR(site, "holyunblocker");

	// Unregistered domain falls back to "fracital".
	CHECK_EQ(hw_edge_resolve_byod(&disp, "totally-new-domain.org", site, sizeof(site)), 0);
	CHECK_STR(site, "fracital");

	// Invalid :port suffixes are rejected and fall back to default site instead of matching abstract.edu.
	CHECK_EQ(hw_edge_resolve_byod(&disp, "abstract.edu:0", site, sizeof(site)), 0);
	CHECK_STR(site, "fracital");
	CHECK_EQ(hw_edge_resolve_byod(&disp, "abstract.edu:65536", site, sizeof(site)), 0);
	CHECK_STR(site, "fracital");
	CHECK_EQ(hw_edge_resolve_byod(&disp, "abstract.edu:abc", site, sizeof(site)), 0);
	CHECK_STR(site, "fracital");
	CHECK_EQ(hw_edge_resolve_byod(&disp, "abstract.edu:", site, sizeof(site)), 0);
	CHECK_STR(site, "fracital");

	hw_byod_router_free(byod);
	hw_redis_free(redis);
	mock_redis_stop(&mr);
}

static void test_hdr_norm_and_cdn_cache_roundtrip(void) {
	hw_cdn_cache *cdn = hw_cdn_cache_new(1024 * 1024, 128);
	CHECK(cdn != NULL, "hw_cdn_cache_new");

	fake_clock clk = {.now_ms = 1000};
	hw_cdn_cache_set_clock(cdn, fake_clock_now, &clk);

	hw_edge_dispatcher disp;
	hw_edge_dispatcher_init(&disp);
	disp.cdn = cdn;

	hw_cdn_key key = {"wisp.baby", "/app.js", "identity", NULL};
	uint8_t out[4096];
	size_t out_len = 0;

	// Initial lookup must MISS.
	CHECK_EQ(hw_edge_lookup_cache(&disp, &key, out, sizeof(out), &out_len), 0);
	CHECK_EQ(out_len, 0);

	// Prepare response with dirty/duplicate upstream headers.
	const char raw_hdrs[] = "server: openresty/1.25\r\n"
	                        "X-Powered-By: Express\r\n"
	                        "content-type: text/plain\r\n"
	                        "Content-Type: application/javascript; charset=utf-8\r\n"
	                        "vary: Accept-Encoding\r\n"
	                        "Vary: Origin\r\n"
	                        "Cache-Control: public, max-age=30\r\n"
	                        "ETag: \"v1-abc\"\r\n";
	const char body[] = "console.log('ok');";

	CHECK_EQ(hw_edge_prepare_response(&disp, &key, 200, raw_hdrs, (const uint8_t *)body, sizeof(body) - 1, out,
	                                  sizeof(out), &out_len),
	         0);
	CHECK(out_len < sizeof(out), "out_len fits");
	out[out_len] = '\0';

	// Verify software-disclosure stripped, headers normalized/deduplicated, X-Cache: MISS set.
	CHECK(strstr((const char *)out, "HTTP/1.1 200 OK\r\n") == (const char *)out, "status line");
	CHECK(strstr((const char *)out, "openresty") == NULL, "Server stripped");
	CHECK(strstr((const char *)out, "Express") == NULL, "X-Powered-By stripped");
	CHECK(strstr((const char *)out, "text/plain") == NULL, "stale Content-Type deduped");
	CHECK(strstr((const char *)out, "Content-Type: application/javascript; charset=utf-8\r\n") != NULL,
	      "final Content-Type kept");
	CHECK(strstr((const char *)out, "Vary: Accept-Encoding, Origin\r\n") != NULL, "Vary merged");
	CHECK(strstr((const char *)out, "X-Cache: MISS\r\n") != NULL, "X-Cache MISS on store");
	CHECK(strstr((const char *)out, "\r\n\r\nconsole.log('ok');") != NULL, "body present");

	// Second lookup must HIT with X-Cache: HIT and exact body.
	memset(out, 0, sizeof(out));
	out_len = 0;
	CHECK_EQ(hw_edge_lookup_cache(&disp, &key, out, sizeof(out), &out_len), 1);
	CHECK(out_len < sizeof(out), "hit out_len fits");
	out[out_len] = '\0';
	CHECK(strstr((const char *)out, "HTTP/1.1 200 OK\r\n") == (const char *)out, "hit status line");
	CHECK(strstr((const char *)out, "X-Cache: HIT\r\n") != NULL, "X-Cache HIT");
	CHECK(strstr((const char *)out, "Content-Type: application/javascript; charset=utf-8\r\n") != NULL,
	      "hit Content-Type");
	CHECK(strstr((const char *)out, "ETag: \"v1-abc\"\r\n") != NULL, "hit ETag");
	CHECK(strstr((const char *)out, "Content-Length: 18\r\n") != NULL, "hit Content-Length");
	CHECK(strstr((const char *)out, "\r\n\r\nconsole.log('ok');") != NULL, "hit body");

	// Advance clock past max-age=30s -> must MISS.
	clk.now_ms += 31000;
	CHECK_EQ(hw_edge_lookup_cache(&disp, &key, out, sizeof(out), &out_len), 0);

	// Non-cacheable responses (no-store, Set-Cookie, non-200) must not be cached.
	hw_cdn_key k_nostore = {"wisp.baby", "/secret", "identity", NULL};
	CHECK_EQ(hw_edge_prepare_response(&disp, &k_nostore, 200, "Cache-Control: no-store\r\nContent-Type: text/plain\r\n",
	                                  (const uint8_t *)"priv", 4, out, sizeof(out), &out_len),
	         0);
	CHECK_EQ(hw_edge_lookup_cache(&disp, &k_nostore, out, sizeof(out), &out_len), 0);

	hw_cdn_key k_cookie = {"wisp.baby", "/login", "identity", NULL};
	CHECK_EQ(hw_edge_prepare_response(&disp, &k_cookie, 200,
	                                  "Set-Cookie: sid=123\r\nCache-Control: public, max-age=60\r\n",
	                                  (const uint8_t *)"ok", 2, out, sizeof(out), &out_len),
	         0);
	CHECK_EQ(hw_edge_lookup_cache(&disp, &k_cookie, out, sizeof(out), &out_len), 0);

	hw_cdn_key k_404 = {"wisp.baby", "/nope", "identity", NULL};
	CHECK_EQ(hw_edge_prepare_response(&disp, &k_404, 404, "Content-Type: text/plain\r\n", (const uint8_t *)"nope", 4,
	                                  out, sizeof(out), &out_len),
	         0);
	CHECK_EQ(hw_edge_lookup_cache(&disp, &k_404, out, sizeof(out), &out_len), 0);

	// Vary: * and Vary on unsupported headers (e.g. Cookie, User-Agent) must not be cached.
	hw_cdn_key k_vstar = {"wisp.baby", "/vary-star", "identity", NULL};
	CHECK_EQ(hw_edge_prepare_response(&disp, &k_vstar, 200, "Vary: *\r\nCache-Control: public, max-age=60\r\n",
	                                  (const uint8_t *)"v", 1, out, sizeof(out), &out_len),
	         0);
	CHECK_EQ(hw_edge_lookup_cache(&disp, &k_vstar, out, sizeof(out), &out_len), 0);

	hw_cdn_key k_vcookie = {"wisp.baby", "/vary-cookie", "identity", NULL};
	CHECK_EQ(hw_edge_prepare_response(&disp, &k_vcookie, 200,
	                                  "Vary: Accept-Encoding, Cookie\r\nCache-Control: public, max-age=60\r\n",
	                                  (const uint8_t *)"v", 1, out, sizeof(out), &out_len),
	         0);
	CHECK_EQ(hw_edge_lookup_cache(&disp, &k_vcookie, out, sizeof(out), &out_len), 0);

	// Surrogate-Key, Cache-Tag, and X-Tags are stripped from client responses but still indexed for purge.
	hw_cdn_key k_tags = {"wisp.baby", "/tagged", "identity", NULL};
	CHECK_EQ(hw_edge_prepare_response(&disp, &k_tags, 200,
	                                  "Content-Type: text/plain\r\n"
	                                  "Cache-Control: public, max-age=60\r\n"
	                                  "Surrogate-Key: secret-tag\r\n"
	                                  "Cache-Tag: internal-ct\r\n"
	                                  "X-Tags: internal-xt\r\n",
	                                  (const uint8_t *)"tagged", 6, out, sizeof(out), &out_len),
	         0);
	out[out_len] = '\0';
	CHECK(strstr((const char *)out, "Surrogate-Key") == NULL, "Surrogate-Key stripped");
	CHECK(strstr((const char *)out, "Cache-Tag") == NULL, "Cache-Tag stripped");
	CHECK(strstr((const char *)out, "X-Tags") == NULL, "X-Tags stripped");
	CHECK_EQ(hw_edge_lookup_cache(&disp, &k_tags, out, sizeof(out), &out_len), 1);
	CHECK_EQ(hw_cdn_cache_purge_tag(cdn, "secret-tag"), 1);
	CHECK_EQ(hw_edge_lookup_cache(&disp, &k_tags, out, sizeof(out), &out_len), 0);

	hw_cdn_cache_free(cdn);
}

static void test_route_resolution_with_nginx_conf(void) {
	const char conf[] = "server {\n"
	                    "    listen 443 ssl;\n"
	                    "    server_name wisp.baby;\n"
	                    "    location /api/ {\n"
	                    "        proxy_pass http://127.0.0.1:9080;\n"
	                    "    }\n"
	                    "}\n";
	char err[256];
	hw_nginx_config *ncfg = hw_nginx_config_parse_str(conf, "edge.conf", NULL, err, sizeof(err));
	CHECK(ncfg != NULL, "nginx parse: %s", err);

	hw_edge_dispatcher disp;
	hw_edge_dispatcher_init(&disp);
	disp.nginx_cfg = ncfg;

	hw_edge_route_result res;
	CHECK_EQ(hw_edge_resolve_route(&disp, "wisp.baby", 443, "/api/health", &res), 0);
	CHECK(res.nginx_server != NULL, "matched nginx server");
	CHECK(res.nginx_location != NULL, "matched nginx location");
	CHECK_STR(res.nginx_location->pattern, "/api/");
	CHECK_EQ(res.is_byod, 0);

	// Unmatched host falls back to BYOD ("fracital").
	CHECK_EQ(hw_edge_resolve_route(&disp, "custom-byod.example", 443, "/", &res), 0);
	CHECK_EQ(res.is_byod, 1);
	CHECK_STR(res.byod_site, "fracital");

	hw_nginx_config_free(ncfg);
}

typedef struct route_race_ctx {
	hw_edge_dispatcher disp;
	_Atomic int stop;
	_Atomic int bad;
	_Atomic uint64_t lookups;
} route_race_ctx;

static void *route_race_reader(void *arg) {
	route_race_ctx *ctx = (route_race_ctx *)arg;
	uint64_t n = 0;
	while (!atomic_load_explicit(&ctx->stop, memory_order_relaxed)) {
		const char *host = (n & 1u) ? "a.example" : "b.example";
		hw_edge_route_result res;
		if (hw_edge_resolve_route(&ctx->disp, host, 443, "/api/health", &res) != 0) {
			atomic_store_explicit(&ctx->bad, 1, memory_order_relaxed);
			break;
		}
		if (res.is_byod && strcmp(res.byod_site, "fracital") != 0) {
			atomic_store_explicit(&ctx->bad, 1, memory_order_relaxed);
			break;
		}
		n++;
	}
	atomic_fetch_add_explicit(&ctx->lookups, n, memory_order_relaxed);
	return NULL;
}

static void test_resolve_route_concurrent_set_sites(void) {
	static const char *const confs[2] = {
	    "server {\n"
	    "    listen 443 ssl;\n"
	    "    server_name a.example;\n"
	    "    location /api/ { proxy_pass http://127.0.0.1:9080; }\n"
	    "}\n",
	    "server {\n"
	    "    listen 443 ssl;\n"
	    "    server_name b.example;\n"
	    "    location /api/ { proxy_pass http://127.0.0.1:9081; }\n"
	    "}\n",
	};

	route_race_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	hw_edge_dispatcher_init(&ctx.disp);
	atomic_init(&ctx.stop, 0);
	atomic_init(&ctx.bad, 0);
	atomic_init(&ctx.lookups, 0);

	pthread_t readers[4];
	for (int i = 0; i < 4; i++) {
		CHECK_EQ(pthread_create(&readers[i], NULL, route_race_reader, &ctx), 0);
	}

	for (int i = 0; i < 400; i++) {
		char err[256] = "";
		hw_nginx_config *nc = hw_nginx_config_parse_str(confs[i & 1], "race.conf", NULL, err, sizeof(err));
		CHECK(nc != NULL && nc->sites != NULL, "nginx parse race %d: %s", i, err);
		hw_edge_dispatcher_set_sites(&ctx.disp, nc->sites);
		// Drop nc's ref immediately so only disp (and any active resolver) keeps the old table alive.
		hw_nginx_config_free(nc);
	}

	atomic_store_explicit(&ctx.stop, 1, memory_order_relaxed);
	for (int i = 0; i < 4; i++) {
		CHECK_EQ(pthread_join(readers[i], NULL), 0);
	}
	CHECK_EQ(atomic_load(&ctx.bad), 0);
	CHECK(atomic_load(&ctx.lookups) > 0, "readers performed lookups");
	hw_edge_dispatcher_destroy(&ctx.disp);
}

int main(void) {
	RUN(test_http80_redirects_and_acme_forwards);
	RUN(test_http80_acme_redis_lookup);
	RUN(test_byod_resolution_and_fallback);
	RUN(test_hdr_norm_and_cdn_cache_roundtrip);
	RUN(test_route_resolution_with_nginx_conf);
	RUN(test_resolve_route_concurrent_set_sites);
	printf("all %d checks passed\n", g_checks);
	return 0;
}
