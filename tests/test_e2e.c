/*
 * End to end: a real server on an ephemeral port, real echo services, the real client library.
 */
#include "holywisp/client.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/net.h"
#include "holywisp/server.h"
#include "holywisp/sys.h"
#include "holywisp/wisp.h"
#include "holywisp/ws.h"

#include "credit_cases.h"
#include "ext_cases.h"
#include "server/internal.h"
#include "test.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

// ---------------------------------------------------------------------------------- echo services

static uint16_t g_tcp_echo_port;
static uint16_t g_udp_echo_port;

static void *tcp_echo_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	uint8_t buf[65536];
	for (;;) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n <= 0) break;
		size_t off = 0;
		while (off < (size_t)n) {
			ssize_t w = write(fd, buf + off, (size_t)n - off);
			if (w <= 0) goto out;
			off += (size_t)w;
		}
	}
out:
	close(fd);
	return NULL;
}

static void *tcp_echo_main(void *arg) {
	int lfd = (int)(intptr_t)arg;
	for (;;) {
		struct pollfd pfd = {.fd = lfd, .events = POLLIN};
		if (poll(&pfd, 1, -1) < 0) continue;
		struct sockaddr_storage ss;
		socklen_t sl = sizeof(ss);
		int fd = accept(lfd, (struct sockaddr *)&ss, &sl);
		if (fd < 0) continue;
		int fl = fcntl(fd, F_GETFL, 0);
		fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
		pthread_t th;
		pthread_attr_t attr;
		pthread_attr_init(&attr);
		pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
		pthread_create(&th, &attr, tcp_echo_conn, (void *)(intptr_t)fd);
		pthread_attr_destroy(&attr);
	}
	return NULL;
}

static void *udp_echo_main(void *arg) {
	int fd = (int)(intptr_t)arg;
	uint8_t buf[65536];
	for (;;) {
		struct sockaddr_storage ss;
		socklen_t sl = sizeof(ss);
		ssize_t n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&ss, &sl);
		if (n < 0) continue;
		sendto(fd, buf, (size_t)n, 0, (struct sockaddr *)&ss, sl);
	}
	return NULL;
}

static void start_echo_services(void) {
	int lfd = hw_listen_tcp("0.0.0.0", 0, 0, 128, &g_tcp_echo_port);
	CHECK(lfd >= 0, "tcp echo listen: %s", strerror(errno));
	pthread_t th;
	pthread_create(&th, NULL, tcp_echo_main, (void *)(intptr_t)lfd);
	pthread_detach(th);

	int ufd = socket(AF_INET, SOCK_DGRAM, 0);
	CHECK(ufd >= 0, "udp socket: %s", strerror(errno));
	struct sockaddr_in sin = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK), .sin_port = 0};
	CHECK_EQ(bind(ufd, (struct sockaddr *)&sin, sizeof(sin)), 0);
	socklen_t sl = sizeof(sin);
	getsockname(ufd, (struct sockaddr *)&sin, &sl);
	g_udp_echo_port = ntohs(sin.sin_port);
	pthread_create(&th, NULL, udp_echo_main, (void *)(intptr_t)ufd);
	pthread_detach(th);
}

// A port nothing listens on: bind, note the port, close.
static uint16_t closed_port(void) {
	uint16_t port = 0;
	int fd = hw_listen_tcp("127.0.0.1", 0, 0, 1, &port);
	CHECK(fd >= 0, "bind");
	close(fd);
	return port;
}

// ---------------------------------------------------------------------------------- helpers

static hw_server *g_server;

static hw_client *connect_to(hw_server *s, int v2, const char *user, const char *pass, int confirm) {
	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = hw_server_port(s);
	o.v2 = v2;
	o.user = user;
	o.pass = pass;
	o.stream_confirm = confirm;
	o.timeout_ms = 5000;
	char err[256];
	hw_client *c = hw_client_connect(&o, err, sizeof(err));
	CHECK(c != NULL, "connect: %s", err);
	return c;
}

// Wait for the next event on a given stream, queuing the rest.
static int wait_event(hw_client *c, uint32_t sid, int type, hw_client_event *out, int timeout_ms) {
	uint64_t deadline = hw_now_ms() + (uint64_t)timeout_ms;
	for (;;) {
		uint64_t now = hw_now_ms();
		if (now >= deadline) return 0;
		int r = hw_client_poll(c, (int)(deadline - now), out);
		if (r <= 0) return r;
		if (out->stream_id == sid && (type == 0 || out->type == type)) return 1;
	}
}

static void fill_pattern(uint8_t *buf, size_t n, uint32_t seed) {
	uint32_t x = seed * 2654435761u + 1;
	for (size_t i = 0; i < n; i++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		buf[i] = (uint8_t)x;
	}
}

static void wait_streams_idle(hw_server *s) {
	for (int i = 0; i < 200; i++) {
		hw_server_stats st;
		hw_server_stats_get(s, &st);
		if (st.streams_active == 0) return;
		usleep(10000);
	}
	hw_server_stats st;
	hw_server_stats_get(s, &st);
	CHECK(st.streams_active == 0, "streams still active: %llu", (unsigned long long)st.streams_active);
}

// ---------------------------------------------------------------------------------- cases

static void test_v1_tcp_echo_small(void) {
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	CHECK(!hw_client_is_v2(c), "v1");
	CHECK_EQ(hw_client_buffer_size(c), 16);
	CHECK(hw_client_wait_ms(c) == -1 && hw_client_wait_us(c) == -1, "a WebSocket has no timers");
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	CHECK_EQ(hw_client_send(c, sid, "hello wisp", 10), 0);
	uint8_t buf[10];
	CHECK_EQ(hw_client_read_exact(c, sid, buf, 10, 5000), 10);
	CHECK(memcmp(buf, "hello wisp", 10) == 0, "echo");
	CHECK_EQ(hw_client_close_stream(c, sid, HW_CLOSE_VOLUNTARY), 0);
	hw_client_free(c);
	wait_streams_idle(g_server);
}

static void test_v1_tcp_echo_large(void) {
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	const size_t total = 6 * 1024 * 1024;
	const size_t chunk = 16 * 1024;
	uint8_t *data = malloc(total);
	uint8_t *back = malloc(total);
	fill_pattern(data, total, 42);
	size_t sent = 0, got = 0;
	int continues = 0;
	while (got < total) {
		if (sent < total) {
			size_t n = HW_MIN(chunk, total - sent);
			CHECK_EQ(hw_client_send(c, sid, data + sent, n), 0);
			sent += n;
		}
		hw_client_event ev;
		int r;
		while ((r = hw_client_poll(c, sent < total ? 0 : 5000, &ev)) > 0) {
			if (ev.type == HW_CEV_DATA && ev.stream_id == sid) {
				CHECK(got + ev.len <= total, "overflow");
				memcpy(back + got, ev.data, ev.len);
				got += ev.len;
			} else if (ev.type == HW_CEV_CONTINUE) {
				continues++;
			} else {
				CHECK(0, "unexpected event %d on stream %u (reason %u)", ev.type, ev.stream_id, ev.reason);
			}
			if (sent < total || got >= total) break;
		}
		CHECK(r >= 0, "poll: %d", r);
		if (r == 0 && sent >= total) CHECK(0, "timed out with %zu/%zu bytes", got, total);
	}
	CHECK(memcmp(data, back, total) == 0, "6 MiB round trip intact");
	// 384 packets of 16 KiB through a 16-packet window: at least 20 CONTINUEs.
	CHECK(continues >= 20, "flow control exercised: %d CONTINUEs", continues);
	free(data);
	free(back);
	hw_client_free(c);
	wait_streams_idle(g_server);
}

// Three streams push a window's worth of large packets each while the client reads nothing, so
// the server's socket toward the client fills and spliced payloads have to wait in the worker's
// pipe behind their headers. Every byte must still come back on the right stream, in order.
static void test_slow_reader_keeps_order(void) {
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	enum {
		SLOW_STREAMS = 3,
		SLOW_CHUNK = 512 * 1024,
		SLOW_CHUNKS = 16
	};
	const size_t per_stream = (size_t)SLOW_CHUNK * SLOW_CHUNKS;
	uint32_t sid[SLOW_STREAMS];
	uint8_t *data[SLOW_STREAMS];
	for (int i = 0; i < SLOW_STREAMS; i++) {
		CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid[i]), 0);
		data[i] = malloc(per_stream);
		fill_pattern(data[i], per_stream, 100 + i);
	}
	for (int k = 0; k < SLOW_CHUNKS; k++) {
		for (int i = 0; i < SLOW_STREAMS; i++) {
			CHECK_EQ(hw_client_send(c, sid[i], data[i] + (size_t)k * SLOW_CHUNK, SLOW_CHUNK), 0);
		}
	}
	usleep(300 * 1000); // let the server fill its send buffer toward us
	uint8_t *back = malloc(per_stream);
	for (int i = 0; i < SLOW_STREAMS; i++) {
		CHECK_EQ(hw_client_read_exact(c, sid[i], back, per_stream, 10000), (long)per_stream);
		CHECK(memcmp(data[i], back, per_stream) == 0, "stream %d intact", i);
		free(data[i]);
	}
	free(back);
	hw_client_free(c);
	wait_streams_idle(g_server);
}

// DATA frames far larger than one read are forwarded while they arrive. Every byte must come back
// in order, and each frame must count as exactly one packet against the window: 40 packets through
// the 16-packet window is two CONTINUEs, not one per piece.
static void test_large_frames_streamed(void) {
	enum {
		BIG_CHUNK = 300 * 1024 + 7,
		BIG_CHUNKS = 40
	};
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	const size_t total = (size_t)BIG_CHUNK * BIG_CHUNKS;
	uint8_t *data = malloc(total);
	uint8_t *back = malloc(total);
	fill_pattern(data, total, 77);
	size_t sent = 0, got = 0;
	int continues = 0;
	while (got < total) {
		if (sent < total) {
			CHECK_EQ(hw_client_send(c, sid, data + sent, BIG_CHUNK), 0);
			sent += BIG_CHUNK;
		}
		hw_client_event ev;
		int r;
		while ((r = hw_client_poll(c, sent < total ? 0 : 5000, &ev)) > 0) {
			if (ev.type == HW_CEV_DATA && ev.stream_id == sid) {
				CHECK(got + ev.len <= total, "overflow");
				memcpy(back + got, ev.data, ev.len);
				got += ev.len;
			} else if (ev.type == HW_CEV_CONTINUE) {
				continues++;
			} else {
				CHECK(0, "unexpected event %d (reason %u)", ev.type, ev.reason);
			}
			if (sent < total || got >= total) break;
		}
		CHECK(r >= 0, "poll: %d", r);
		if (r == 0 && sent >= total) {
			CHECK(0, "timed out with %zu/%zu bytes", got, total);
			break;
		}
	}
	CHECK(memcmp(data, back, total) == 0, "large frames intact");
	CHECK_EQ(continues, BIG_CHUNKS / 16);
	free(data);
	free(back);
	hw_client_free(c);
	wait_streams_idle(g_server);
}

static void test_udp_echo(void) {
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	uint8_t dgram[1200];
	fill_pattern(dgram, sizeof(dgram), 7);
	for (int i = 0; i < 3; i++) CHECK_EQ(hw_client_send(c, sid, dgram, sizeof(dgram)), 0);
	for (int i = 0; i < 3; i++) {
		hw_client_event ev;
		CHECK_EQ(wait_event(c, sid, HW_CEV_DATA, &ev, 5000), 1);
		CHECK_EQ(ev.len, sizeof(dgram));
		CHECK(memcmp(ev.data, dgram, sizeof(dgram)) == 0, "datagram %d intact", i);
	}
	hw_client_free(c);
	wait_streams_idle(g_server);
}

// A burst of datagrams leaves in batches (sendmmsg, runs of one length as one write) and comes
// back in batches (recvmmsg): every one arrives whole, once, in order, its own length, whatever
// the lengths around it. More than a batch of each, so that one call is never the whole burst.
static void test_udp_burst(void) {
	enum {
		N = 48,
	};
	static const size_t sizes[] = {1200, 1200, 1200, 600, 1200, 1, 1200, 1300, 1300, 70};
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	uint8_t dgram[N][1300];
	size_t len[N];
	for (int i = 0; i < N; i++) {
		len[i] = sizes[i % (sizeof(sizes) / sizeof(sizes[0]))];
		fill_pattern(dgram[i], sizeof(dgram[i]), 100 + (uint32_t)i);
		CHECK_EQ(hw_client_send(c, sid, dgram[i], len[i]), 0);
	}
	for (int i = 0; i < N; i++) {
		hw_client_event ev;
		CHECK_EQ(wait_event(c, sid, HW_CEV_DATA, &ev, 5000), 1);
		CHECK(ev.len == len[i] && memcmp(ev.data, dgram[i], len[i]) == 0, "datagram %d: %zu bytes, wanted %zu", i,
		      ev.len, len[i]);
	}
	hw_client_free(c);
	wait_streams_idle(g_server);
}

// A UDP DATA too large for one datagram is dropped alone (EMSGSIZE), its queue accounting with it:
// the small datagrams on either side of it in the same batch are relayed and the stream stays open.
static void test_udp_oversized_dropped_alone(void) {
	enum {
		BIG = 70000,
	};
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	uint8_t *big = malloc(BIG);
	fill_pattern(big, BIG, 7);
	CHECK_EQ(hw_client_send(c, sid, "a", 1), 0);
	CHECK_EQ(hw_client_send(c, sid, big, BIG), 0);
	CHECK_EQ(hw_client_send(c, sid, "b", 1), 0);
	const char want[] = {'a', 'b'};
	for (int i = 0; i < 2; i++) {
		hw_client_event ev;
		CHECK_EQ(wait_event(c, sid, HW_CEV_DATA, &ev, 5000), 1);
		CHECK(ev.len == 1 && ev.data[0] == (uint8_t)want[i], "datagram %d: %zu bytes", i, ev.len);
	}
	CHECK_EQ(hw_client_send(c, sid, "c", 1), 0);
	hw_client_event ev;
	CHECK_EQ(wait_event(c, sid, HW_CEV_DATA, &ev, 5000), 1);
	CHECK(ev.len == 1 && ev.data[0] == 'c', "stream still open after the oversized datagram");
	free(big);
	hw_client_free(c);
	wait_streams_idle(g_server);
}

static void test_many_streams_interleaved(void) {
	enum {
		N = 32,
		PER = 64 * 1024,
		CHUNK = 4096
	};
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint32_t sids[N];
	uint8_t *data[N];
	size_t got[N] = {0};
	uint8_t *back = malloc((size_t)N * PER);
	for (int i = 0; i < N; i++) {
		CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sids[i]), 0);
		data[i] = malloc(PER);
		fill_pattern(data[i], PER, (uint32_t)i + 100);
	}
	size_t sent = 0;
	size_t total_got = 0;
	while (total_got < (size_t)N * PER) {
		if (sent < PER) {
			for (int i = 0; i < N; i++) CHECK_EQ(hw_client_send(c, sids[i], data[i] + sent, CHUNK), 0);
			sent += CHUNK;
		}
		hw_client_event ev;
		int r;
		while ((r = hw_client_poll(c, sent < PER ? 0 : 5000, &ev)) > 0) {
			if (ev.type != HW_CEV_DATA) continue;
			int idx = -1;
			for (int i = 0; i < N; i++) {
				if (sids[i] == ev.stream_id) idx = i;
			}
			CHECK(idx >= 0, "unknown stream %u", ev.stream_id);
			CHECK(got[idx] + ev.len <= PER, "stream %d overflow", idx);
			memcpy(back + (size_t)idx * PER + got[idx], ev.data, ev.len);
			got[idx] += ev.len;
			total_got += ev.len;
			if (sent < PER || total_got >= (size_t)N * PER) break;
		}
		CHECK(r >= 0, "poll");
		if (r == 0 && sent >= PER) CHECK(0, "timeout: %zu of %zu", total_got, (size_t)N * PER);
	}
	for (int i = 0; i < N; i++) {
		CHECK(memcmp(data[i], back + (size_t)i * PER, PER) == 0, "stream %d intact", i);
		free(data[i]);
	}
	free(back);
	hw_server_stats st;
	hw_server_stats_get(g_server, &st);
	CHECK(st.streams_active >= N, "streams open: %llu", (unsigned long long)st.streams_active);
	hw_client_free(c);
	wait_streams_idle(g_server);
}

static void test_remote_eof_closes_stream(void) {
	// A stream to the TCP echo server: when we half-close nothing happens (echo waits), so use
	// a listener that accepts and closes immediately.
	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", port, &sid), 0);
	struct pollfd pfd = {.fd = lfd, .events = POLLIN};
	CHECK_EQ(poll(&pfd, 1, 5000), 1);
	int afd = accept(lfd, NULL, NULL);
	CHECK(afd >= 0, "accept");
	CHECK_EQ(write(afd, "bye", 3), 3);
	close(afd);
	uint8_t buf[3];
	CHECK_EQ(hw_client_read_exact(c, sid, buf, 3, 5000), 3);
	hw_client_event ev;
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_VOLUNTARY);
	close(lfd);
	hw_client_free(c);
}

// One read from a destination the test holds the other end of, waiting up to five seconds: the
// count, 0 at the end of the stream, -1 with errno.
static ssize_t witness_read(int fd, void *buf, size_t cap) {
	struct pollfd pfd = {.fd = fd, .events = POLLIN};
	if (poll(&pfd, 1, 5000) <= 0) {
		errno = ETIMEDOUT;
		return -1;
	}
	return read(fd, buf, cap);
}

// A stream to the listener, taken through one exchange in which the destination speaks last.
static int witness_stream(hw_client *c, int lfd, uint16_t port, uint32_t *sid) {
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", port, sid), 0);
	struct pollfd pfd = {.fd = lfd, .events = POLLIN};
	CHECK_EQ(poll(&pfd, 1, 5000), 1);
	int fd = accept(lfd, NULL, NULL);
	CHECK(fd >= 0, "accept");
	uint8_t buf[8];
	CHECK_EQ(hw_client_send(c, *sid, "ping", 4), 0);
	CHECK_EQ(witness_read(fd, buf, sizeof(buf)), 4);
	CHECK_EQ(write(fd, "pong", 4), 4);
	CHECK_EQ(hw_client_read_exact(c, *sid, buf, 4, 5000), 4);
	return fd;
}

static void witness_ends(int fd, int reset, const char *what) {
	uint8_t buf[8];
	ssize_t n = witness_read(fd, buf, sizeof(buf));
	if (reset) {
		CHECK(n < 0 && errno == ECONNRESET, "%s: a reset, got %zd errno %d", what, n, errno);
	} else {
		CHECK(n == 0, "%s: the end of the stream, got %zd errno %d", what, n, errno);
	}
	close(fd);
}

static void test_close_toward_remote(void) {
	// A stream the client ends is reset toward its destination (where the platform can, see
	// hw_sys_close_reset) only when that cannot cost the destination anything: it spoke last.
	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0, "listen");
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	int reset = hw_sys_has_close_reset();
	uint32_t sid;
	uint8_t buf[8];

	int fd = witness_stream(c, lfd, port, &sid);
	CHECK_EQ(hw_client_close_stream(c, sid, HW_CLOSE_VOLUNTARY), 0);
	witness_ends(fd, reset, "destination spoke last");

	// The client spoke last: its bytes arrive, then the stream ends in the ordinary way.
	fd = witness_stream(c, lfd, port, &sid);
	CHECK_EQ(hw_client_send(c, sid, "last", 4), 0);
	CHECK_EQ(hw_client_close_stream(c, sid, HW_CLOSE_VOLUNTARY), 0);
	CHECK_EQ(witness_read(fd, buf, sizeof(buf)), 4);
	CHECK(memcmp(buf, "last", 4) == 0, "the client's last bytes");
	witness_ends(fd, 0, "client spoke last");

	// The client's connection going away ends its streams by the same rule.
	fd = witness_stream(c, lfd, port, &sid);
	hw_client_free(c);
	witness_ends(fd, reset, "connection closed");

	close(lfd);
	wait_streams_idle(g_server);
}

static void test_connection_refused(void) {
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", closed_port(), &sid), 0);
	hw_client_event ev;
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_REFUSED);
	hw_client_free(c);
}

// A server of one worker for a case that needs its own, with client-write-timeout-s as given.
static hw_server *pipe_server(int write_timeout_s) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	strcpy(cfg.host, "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.allow_direct_ip = 1;
	cfg.allow_loopback = 1;
	cfg.client_write_timeout_s = write_timeout_s;
	cfg.log_level = HW_LOG_WARN;
	hw_server *s = hw_server_new(&cfg);
	CHECK(s != NULL && hw_server_start(s) == 0, "server: %s", strerror(errno));
	return s;
}

#if defined(TCP_USER_TIMEOUT) && defined(TCP_KEEPIDLE)
// The server's own end of the TCP connection that `remote` accepted: the in-process socket whose
// local port is the accepted socket's peer port and whose peer is remote's port. -1 when none.
static int server_side_of(int remote) {
	struct sockaddr_in mine = {0}, theirs = {0};
	socklen_t sl = sizeof(mine);
	if (getsockname(remote, (struct sockaddr *)&mine, &sl) != 0) return -1;
	sl = sizeof(theirs);
	if (getpeername(remote, (struct sockaddr *)&theirs, &sl) != 0) return -1;
	for (int fd = 3; fd < 4096; fd++) {
		if (fd == remote) continue;
		struct sockaddr_in a = {0}, b = {0};
		socklen_t al = sizeof(a), bl = sizeof(b);
		if (getsockname(fd, (struct sockaddr *)&a, &al) != 0 || a.sin_family != AF_INET) continue;
		if (getpeername(fd, (struct sockaddr *)&b, &bl) != 0 || b.sin_family != AF_INET) continue;
		if (a.sin_port == theirs.sin_port && b.sin_port == mine.sin_port) return fd;
	}
	return -1;
}
#endif

// A remote that stops answering after its stream opened closes the stream 0x47 (the spec's "TCP
// data transfer timed out"), not 0x43, which says the dial got no answer. The remote here takes
// nothing (a zero window), and the server's socket is given a TCP_USER_TIMEOUT from this side, so
// the kernel gives up on it in half a second with ETIMEDOUT, as it does after unanswered
// retransmissions or keepalive probes. The same socket shows the keepalive the server set, so that
// a remote that vanished without a word frees its stream in minutes, not the kernel's two hours.
// The worker's sweep sets it one to two sweeps after the stream opened: every 500 ms here, with a
// client write timeout of 1 s (nothing is queued toward the client, so that never closes it).
#if defined(TCP_USER_TIMEOUT) && defined(TCP_KEEPIDLE)
static void test_remote_timeout_after_open(void) {
	hw_server *s = pipe_server(1);
	uint16_t port;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0, "listen");
	int small = 4096;
	setsockopt(lfd, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small)); // inherited by what it accepts
	hw_client *c = connect_to(s, 1, NULL, NULL, 1);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", port, &sid), 0);
	hw_client_event ev;
	CHECK_EQ(wait_event(c, sid, 0, &ev, 5000), 1);
	CHECK_EQ(ev.type, HW_CEV_CONTINUE); // connected
	struct pollfd pfd = {.fd = lfd, .events = POLLIN};
	CHECK_EQ(poll(&pfd, 1, 5000), 1);
	int remote = accept(lfd, NULL, NULL);
	CHECK(remote >= 0, "accept");
	int fd = server_side_of(remote);
	CHECK(fd >= 0, "the server's socket for the stream");
	// The sweep turns keepalive on before it sets the timers, so once the idle is set it is on.
	int on = 0, idle = 0;
	for (uint64_t start = hw_now_ms();; usleep(10000)) {
		socklen_t ol = sizeof(idle);
		CHECK_EQ(getsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, &ol), 0);
		if (idle == 60 || hw_now_ms() - start > 5000) break;
	}
	CHECK_EQ(idle, 60);
	socklen_t ol = sizeof(on);
	CHECK_EQ(getsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, &ol), 0);
	CHECK(on, "keepalive on the remote socket");
	unsigned timeout_ms = 300;
	CHECK_EQ(setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &timeout_ms, sizeof(timeout_ms)), 0);
	uint8_t chunk[16384];
	fill_pattern(chunk, sizeof(chunk), 5);
	// Well inside the window (16 packets here), and more than the remote's receive buffer and the
	// server's send buffer can hold together at the start, so some of it waits on a zero window.
	for (int i = 0; i < 12; i++) CHECK_EQ(hw_client_send(c, sid, chunk, sizeof(chunk)), 0);
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 10000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_TRANSFER_TIMEOUT);
	close(remote);
	close(lfd);
	hw_client_free(c);
	hw_server_free(s);
}
#endif

// A UDP port nothing listens on: bind, note the port, close.
static uint16_t closed_udp_port(void) {
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	CHECK(fd >= 0, "udp socket: %s", strerror(errno));
	struct sockaddr_in sin = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	CHECK_EQ(bind(fd, (struct sockaddr *)&sin, sizeof(sin)), 0);
	socklen_t sl = sizeof(sin);
	CHECK_EQ(getsockname(fd, (struct sockaddr *)&sin, &sl), 0);
	close(fd);
	return ntohs(sin.sin_port);
}

// A UDP stream to a closed port closes as unreachable at once, however its datagrams arrive. The
// port unreachable for one datagram is a pending error that the next send can collect before the
// read side sees it, so a client that sends two at a time (a QUIC Initial flight) is the case.
// Where the platform never reports a closed port (hw_sys_has_udp_unreachable: Windows) such a
// datagram is just lost and the stream stays open, and main skips this case.
static void test_udp_port_unreachable(void) {
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint8_t dgram[1200];
	fill_pattern(dgram, sizeof(dgram), 3);
	for (int round = 0; round < 8; round++) {
		uint32_t sid;
		CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", closed_udp_port(), &sid), 0);
		uint64_t start = hw_now_ms();
		for (int i = 0; i < 2; i++) CHECK_EQ(hw_client_send(c, sid, dgram, sizeof(dgram)), 0);
		hw_client_event ev;
		CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 1000), 1);
		CHECK_EQ(ev.reason, HW_CLOSE_UNREACHABLE);
		CHECK(hw_now_ms() - start < 500, "round %d closed after %llu ms", round,
		      (unsigned long long)(hw_now_ms() - start));
	}
	hw_client_free(c);
	wait_streams_idle(g_server);
}

static void test_hostname_resolution(void) {
	// "localhost" goes through the resolver thread pool; the echo server listens on 0.0.0.0,
	// so a ::1 attempt fails and the server must fall back to 127.0.0.1.
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "localhost", g_tcp_echo_port, &sid), 0);
	CHECK_EQ(hw_client_send(c, sid, "named", 5), 0);
	uint8_t buf[5];
	CHECK_EQ(hw_client_read_exact(c, sid, buf, 5, 5000), 5);
	CHECK(memcmp(buf, "named", 5) == 0, "echo via hostname");
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "does-not-exist.invalid", 80, &sid), 0);
	hw_client_event ev;
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 10000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_UNREACHABLE);
	hw_client_free(c);
	wait_streams_idle(g_server);
}

static void test_invalid_connect(void) {
	hw_client *c = connect_to(g_server, 0, NULL, NULL, 0);
	uint32_t sid;
	// Port 0 is invalid.
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", 0, &sid), 0);
	hw_client_event ev;
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_INVALID_INFO);
	// Unknown stream type.
	CHECK_EQ(hw_client_open(c, 0x7f, "127.0.0.1", 80, &sid), 0);
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_INVALID_INFO);
	// Malformed literal.
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "300.1.1.1", 80, &sid), 0);
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_INVALID_INFO);
	hw_client_free(c);
}

static void test_egress_blocked(void) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	strcpy(cfg.host, "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.allow_direct_ip = 1;
	cfg.allow_loopback = 0;
	cfg.log_level = HW_LOG_NONE;
	hw_server *s = hw_server_new(&cfg);
	CHECK(s != NULL, "server");
	CHECK_EQ(hw_server_start(s), 0);
	hw_client *c = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid;
	hw_client_event ev;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_BLOCKED);
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "10.1.2.3", 80, &sid), 0);
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_BLOCKED);
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "localhost", g_tcp_echo_port, &sid), 0);
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_BLOCKED);
	hw_client_free(c);

	// Direct IPs off entirely.
	hw_server_free(s);
	cfg.allow_direct_ip = 0;
	cfg.allow_loopback = 1;
	s = hw_server_new(&cfg);
	CHECK_EQ(hw_server_start(s), 0);
	c = connect_to(s, 0, NULL, NULL, 0);
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_BLOCKED);
	CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	CHECK_EQ(wait_event(c, sid, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_BLOCKED);
	hw_client_free(c);
	hw_server_free(s);
}

static void test_v2_handshake_and_confirm(void) {
	hw_client *c = connect_to(g_server, 1, NULL, NULL, 1);
	CHECK(hw_client_is_v2(c), "v2 negotiated");
	CHECK_STR(hw_client_motd(c), "welcome to the test server");
	CHECK(hw_client_server_has_udp(c), "udp advertised");
	CHECK_EQ(hw_client_buffer_size(c), 16);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	hw_client_event ev;
	CHECK_EQ(wait_event(c, sid, 0, &ev, 5000), 1);
	CHECK_EQ(ev.type, HW_CEV_CONTINUE); // stream confirm: the first thing we hear is CONTINUE
	CHECK_EQ(ev.buffer_remaining, 16);
	CHECK_EQ(hw_client_send(c, sid, "v2", 2), 0);
	uint8_t buf[2];
	CHECK_EQ(hw_client_read_exact(c, sid, buf, 2, 5000), 2);
	CHECK(memcmp(buf, "v2", 2) == 0, "echo over v2");
	hw_client_free(c);
	wait_streams_idle(g_server);
}

// Stream-open confirmation is offered in the server's INFO, since it is honoured: a client that
// turns it on only on the server's word (moonbeam) would otherwise never ask. It confirms a
// connected TCP socket, as the spec and wispurr have it; a UDP stream's first event is its data.
static void test_stream_confirm_offered(void) {
	hw_client *c = connect_to(g_server, 1, NULL, NULL, 1);
	CHECK(hw_client_server_has_stream_confirm(c), "0x05 in the server's INFO");
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	CHECK_EQ(hw_client_send(c, sid, "u", 1), 0);
	hw_client_event ev;
	int got = 0;
	// A datagram may be lost on its way to the echo even on loopback: send again until one is back.
	for (int i = 0; i < 20 && !got; i++) {
		int r = wait_event(c, sid, 0, &ev, 250);
		if (r == 1) {
			CHECK_EQ(ev.type, HW_CEV_DATA); // no CONTINUE for a UDP stream, before or after
			got = 1;
		} else {
			CHECK_EQ(hw_client_send(c, sid, "u", 1), 0);
		}
	}
	CHECK(got, "the UDP echo came back");
	hw_client_free(c);
	wait_streams_idle(g_server);

	c = connect_to(g_server, 0, NULL, NULL, 0);
	CHECK(!hw_client_server_has_stream_confirm(c), "v1 has no INFO");
	hw_client_free(c);
}

// A raw v2 upgrade to port with uuid as the subprotocol (which must come back verbatim), then the
// Wisp packets the server sends of its own accord within wait_ms, before the client says anything:
// their types into types (at most max). Returns how many there were.
static int v2_first_packets(uint16_t port, const char *uuid, uint8_t *types, int max, int wait_ms) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(fd >= 0, "socket");
	struct sockaddr_in sin = {
	    .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK), .sin_port = htons(port)};
	CHECK_EQ(connect(fd, (struct sockaddr *)&sin, sizeof(sin)), 0);
	char req[1024];
	size_t n = hw_http_write_upgrade(req, sizeof(req), "127.0.0.1", port, "/", "dGhlIHNhbXBsZSBub25jZQ==", uuid, NULL);
	CHECK(n > 0 && write(fd, req, n) == (ssize_t)n, "send upgrade");
	char accept[HW_WS_ACCEPT_LEN + 1];
	hw_ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept);
	uint8_t buf[4096];
	size_t have = 0;
	char proto[64] = "";
	int head = HW_ERR_AGAIN;
	int got = 0;
	uint64_t deadline = hw_now_ms() + 5000;
	uint64_t quiet_until = 0;
	size_t off = 0;
	for (;;) {
		uint64_t now = hw_now_ms();
		if (now >= deadline || (quiet_until && now >= quiet_until) || got >= max) break;
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		if (poll(&pfd, 1, 20) <= 0) continue;
		ssize_t r = read(fd, buf + have, sizeof(buf) - have);
		if (r <= 0) break;
		have += (size_t)r;
		if (head == HW_ERR_AGAIN) {
			head = hw_http_parse_upgrade_response(buf, have, accept, proto, sizeof(proto));
			if (head == HW_ERR_AGAIN) continue;
			CHECK(head > 0, "101 with a valid accept key (%d)", head);
			off = (size_t)head;
			quiet_until = hw_now_ms() + (uint64_t)wait_ms;
		}
		for (;;) {
			hw_ws_frame f;
			int hl = hw_ws_parse_header(buf + off, have - off, &f);
			if (hl <= 0 || have - off < (size_t)hl + f.payload_len) break;
			CHECK_EQ(f.opcode, HW_WS_BINARY);
			CHECK(!f.masked, "server frames are never masked");
			if (got < max) types[got] = buf[off + (size_t)hl];
			got++;
			off += (size_t)hl + f.payload_len;
		}
	}
	CHECK_STR(proto, uuid);
	close(fd);
	return got;
}

// epoxy (the client behind scramjet and STomp) offers a random UUID as the subprotocol, not
// "wisp-v2". Any offered token must negotiate v2 and come back verbatim: a browser fails the
// WebSocket when the token it asked for is not echoed, which is how the whole relay went dark.
// v2 was negotiated, so the first packet after the 101 is INFO, not the v1 CONTINUE; with no
// password users the stream-0 CONTINUE follows it at once, before the client's INFO, so that v2
// costs no round trip over v1 (what is sent before the INFO is handled is held, not acted on).
static void test_v2_any_subprotocol(void) {
	uint8_t types[4];
	int n = v2_first_packets(hw_server_port(g_server), "4f73350d-99e4-43d6-8986-5e8be4687c24", types, 4, 300);
	CHECK(n >= 1 && types[0] == HW_WISP_INFO, "INFO first (%d packets)", n);
	CHECK(n == 2 && types[1] == HW_WISP_CONTINUE, "the early CONTINUE (%d packets)", n);
}

// With a password user, the INFO's password may take an auth thread a while, and what the client
// sends meanwhile is not held: the CONTINUE waits for the client's INFO, as it always did.
static void test_v2_continue_waits_for_password(void) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	strcpy(cfg.host, "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.log_level = HW_LOG_NONE;
	CHECK_EQ(hw_server_config_add_user(&cfg, "alice", "s3cret"), 0);
	hw_server *s = hw_server_new(&cfg);
	CHECK(s != NULL, "server");
	CHECK_EQ(hw_server_start(s), 0);
	uint8_t types[4];
	int n = v2_first_packets(hw_server_port(s), "wisp-v2", types, 4, 300);
	CHECK(n == 1 && types[0] == HW_WISP_INFO, "INFO alone (%d packets)", n);
	hw_server_free(s);
}

static void test_v2_password_auth(void) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	strcpy(cfg.host, "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.allow_direct_ip = 1;
	cfg.allow_loopback = 1;
	cfg.password_required = 1;
	cfg.log_level = HW_LOG_NONE;
	CHECK_EQ(hw_server_config_add_user(&cfg, "alice", "s3cret"), 0);
	hw_server *s = hw_server_new(&cfg);
	CHECK(s != NULL, "server");
	CHECK_EQ(hw_server_start(s), 0);

	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = hw_server_port(s);
	o.timeout_ms = 5000;
	char err[256];
	// v1 is refused outright when auth is required.
	CHECK(hw_client_connect(&o, err, sizeof(err)) == NULL, "v1 rejected");
	// v2 without credentials.
	o.v2 = 1;
	CHECK(hw_client_connect(&o, err, sizeof(err)) == NULL, "no creds rejected");
	CHECK(strstr(err, "authentication required") != NULL, "reason: %s", err);
	// Wrong password.
	o.user = "alice";
	o.pass = "wrong";
	CHECK(hw_client_connect(&o, err, sizeof(err)) == NULL, "bad password rejected");
	CHECK(strstr(err, "bad password") != NULL, "reason: %s", err);
	// Unknown user.
	o.user = "bob";
	o.pass = "s3cret";
	CHECK(hw_client_connect(&o, err, sizeof(err)) == NULL, "unknown user rejected");
	// Right credentials.
	o.user = "alice";
	o.pass = "s3cret";
	hw_client *c = hw_client_connect(&o, err, sizeof(err));
	CHECK(c != NULL, "auth ok: %s", err);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	CHECK_EQ(hw_client_send(c, sid, "auth", 4), 0);
	uint8_t buf[4];
	CHECK_EQ(hw_client_read_exact(c, sid, buf, 4, 5000), 4);
	hw_client_free(c);
	hw_server_free(s);
}

static void test_plain_http(void) {
	int fd = hw_connect_tcp("127.0.0.1", hw_server_port(g_server), 2000);
	CHECK(fd >= 0, "connect");
	const char *req = "GET /health HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
	CHECK_EQ(write(fd, req, strlen(req)), (ssize_t)strlen(req));
	char buf[1024];
	size_t n = 0;
	for (;;) {
		ssize_t r = read(fd, buf + n, sizeof(buf) - 1 - n);
		if (r <= 0) break;
		n += (size_t)r;
	}
	buf[n] = '\0';
	CHECK(strncmp(buf, "HTTP/1.1 200 OK", 15) == 0, "status: %.20s", buf);
	CHECK(strstr(buf, "{\"status\":\"ok\"}") != NULL, "body: %s", buf);
	close(fd);

	fd = hw_connect_tcp("127.0.0.1", hw_server_port(g_server), 2000);
	const char *bad = "garbage\r\n\r\n";
	CHECK_EQ(write(fd, bad, strlen(bad)), (ssize_t)strlen(bad));
	n = 0;
	for (;;) {
		ssize_t r = read(fd, buf + n, sizeof(buf) - 1 - n);
		if (r <= 0) break;
		n += (size_t)r;
	}
	buf[n] = '\0';
	CHECK(strncmp(buf, "HTTP/1.1 400", 12) == 0, "status: %.20s", buf);
	close(fd);
}

// GET path on s: the whole response, and its body (after the head) in *body.
static size_t http_get_path(hw_server *s, const char *path, char *buf, size_t cap, const char **body) {
	int fd = hw_connect_tcp("127.0.0.1", hw_server_port(s), 2000);
	CHECK(fd >= 0, "connect");
	char req[256];
	int len = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n", path);
	CHECK_EQ(write(fd, req, (size_t)len), len);
	size_t n = 0;
	for (;;) {
		ssize_t r = read(fd, buf + n, cap - 1 - n);
		if (r <= 0) break;
		n += (size_t)r;
	}
	buf[n] = '\0';
	close(fd);
	const char *end = strstr(buf, "\r\n\r\n");
	CHECK(end != NULL, "no head: %s", buf);
	*body = end + 4;
	return n;
}

// A remote that speaks first and then hangs up: accepts one connection on its own thread, writes
// "bye" and closes.
static void *bye_main(void *arg) {
	int lfd = (int)(intptr_t)arg;
	int fd = accept(lfd, NULL, NULL);
	if (fd >= 0) {
		ssize_t w = write(fd, "bye", 3);
		(void)w;
		close(fd);
	}
	close(lfd);
	return NULL;
}

static uint16_t start_bye(void) {
	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0, "listen");
	int fl = fcntl(lfd, F_GETFL, 0);
	fcntl(lfd, F_SETFL, fl & ~O_NONBLOCK);
	pthread_t th;
	pthread_create(&th, NULL, bye_main, (void *)(intptr_t)lfd);
	pthread_detach(th);
	return port;
}

// /stats says why each stream ended, on which side and whether it had opened, and how long its
// steps took. One stream of each kind on a server of its own, so every count is exact.
static void test_stream_end_stats(void) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	strcpy(cfg.host, "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.log_level = HW_LOG_NONE;
	cfg.allow_loopback = 1;
	cfg.allow_direct_ip = 1;
	cfg.reputation_enabled = 0;
	hw_server *s = hw_server_new(&cfg);
	CHECK(s != NULL, "server");
	CHECK_EQ(hw_server_start(s), 0);
	hw_client *c = connect_to(s, 1, NULL, NULL, 0);
	hw_client_event ev;
	uint8_t buf[8];

	// By name, to the echo: resolved, connected, answered; then the client closes it.
	uint32_t echo;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "localhost", g_tcp_echo_port, &echo), 0);
	CHECK_EQ(hw_client_send(c, echo, "ping", 4), 0);
	CHECK_EQ(hw_client_read_exact(c, echo, buf, 4, 5000), 4);
	CHECK_EQ(hw_client_close_stream(c, echo, HW_CLOSE_VOLUNTARY), 0);
	// A remote that is not there: the server ends it before it opened.
	uint32_t gone;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", closed_port(), &gone), 0);
	CHECK_EQ(wait_event(c, gone, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_REFUSED);
	// Port 0 is refused before it is a stream at all.
	uint32_t bad;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", 0, &bad), 0);
	CHECK_EQ(wait_event(c, bad, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_INVALID_INFO);
	// The remote speaks first and hangs up: open, a first byte, the remote's end.
	uint32_t bye;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", start_bye(), &bye), 0);
	CHECK_EQ(hw_client_read_exact(c, bye, buf, 3, 5000), 3);
	CHECK_EQ(wait_event(c, bye, HW_CEV_CLOSE, &ev, 5000), 1);
	CHECK_EQ(ev.reason, HW_CLOSE_VOLUNTARY);
	// UDP, answered, and still open when the connection ends.
	uint32_t udp;
	CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &udp), 0);
	CHECK_EQ(hw_client_send(c, udp, "dgram", 5), 0);
	CHECK_EQ(wait_event(c, udp, HW_CEV_DATA, &ev, 5000), 1);
	hw_client_free(c);
	wait_streams_idle(s);

	hw_server_stats st;
	hw_server_stats_get(s, &st);
	CHECK_EQ(st.streams_total, 4);
	CHECK_EQ(st.streams_client_closed[1], 1);
	CHECK_EQ(st.streams_client_closed[0], 0);
	CHECK_EQ(st.streams_failed[HW_STATS_REASON_REFUSED], 1);
	CHECK_EQ(st.streams_refused[HW_STATS_REASON_INVALID], 1);
	CHECK_EQ(st.streams_ended[HW_STATS_REASON_VOLUNTARY], 1);
	CHECK_EQ(st.streams_conn_closed[1], 1);
	uint64_t ended = 0, failed = 0, refused = 0;
	for (int i = 0; i < HW_STATS_REASONS; i++) {
		ended += st.streams_ended[i];
		failed += st.streams_failed[i];
		refused += st.streams_refused[i];
	}
	CHECK_EQ(ended, 1);
	CHECK_EQ(failed, 1);
	CHECK_EQ(refused, 1);
	// Every stream that was one ended exactly once.
	CHECK_EQ(ended + failed + st.streams_client_closed[0] + st.streams_client_closed[1] + st.streams_conn_closed[0] +
	             st.streams_conn_closed[1],
	         st.streams_total);
	// One name resolved; two TCP streams connected and heard from (the refused one is neither);
	// one UDP answer; nothing through a proxy.
	CHECK_EQ(st.resolve.count, 1);
	CHECK_EQ(st.tcp_connect.count, 2);
	CHECK_EQ(st.tcp_first_byte.count, 2);
	CHECK_EQ(st.udp_first_byte.count, 1);
	CHECK_EQ(st.proxied_connect.count + st.proxied_first_byte.count, 0);
	CHECK_EQ(st.warp_tunnel_count, 0);
	const hw_stats_hist *hists[] = {&st.resolve, &st.tcp_connect, &st.tcp_first_byte, &st.udp_first_byte};
	for (size_t h = 0; h < sizeof(hists) / sizeof(hists[0]); h++) {
		uint64_t n = 0;
		for (int i = 0; i < HW_STATS_HIST_BUCKETS; i++) n += hists[h]->buckets[i];
		CHECK_EQ(n, hists[h]->count);
		// On loopback, well under the last bucket's 10 s, and no more than that per stream.
		CHECK_EQ(hists[h]->buckets[HW_STATS_HIST_BUCKETS - 1], 0);
		CHECK(hists[h]->sum_us <= hists[h]->count * 10000000u, "sum %llu", (unsigned long long)hists[h]->sum_us);
	}
	hw_server_free(s);
}

// GET /stats is JSON however much it says, and its length is what it says it is. The fields that
// were there before stay where they were.
static void test_stats_json(void) {
	static char buf[65536];
	const char *body;
	http_get_path(g_server, "/stats", buf, sizeof(buf), &body);
	CHECK(strncmp(buf, "HTTP/1.1 200 OK", 15) == 0, "status: %.20s", buf);
	const char *cl = strstr(buf, "Content-Length: ");
	CHECK(cl != NULL && cl < body, "no Content-Length");
	CHECK_EQ(strtoul(cl + 16, NULL, 10), strlen(body));
	CHECK(hw_test_json_valid(body), "not JSON: %s", body);
	CHECK(strstr(body, "{\"uptimeSeconds\":") == body, "first field: %.40s", body);
	CHECK(strstr(body, "\"connections\":{\"total\":") != NULL, "connections: %s", body);
	CHECK(strstr(body, "\"webTransport\":{\"sessions\":{\"total\":") != NULL, "webTransport: %s", body);
	// The running build, and WARP: off here, so nothing to report but that.
	CHECK(strstr(body, "\"version\":\"" HW_VERSION HW_VERSION_SUFFIX "\"") != NULL, "version: %s", body);
	CHECK(strstr(body, "\"warpState\":{\"configured\":false,\"canMark\":false,\"usable\":false,\"state\":\"off\","
	                   "\"ageSeconds\":null,\"tunnels\":{\"v4\":0,\"v6\":0}}") != NULL,
	      "warpState: %s", body);
	CHECK(strstr(body, "\"streamEnds\":{\"ended\":{\"voluntary\":") != NULL, "streamEnds: %s", body);
	CHECK(strstr(body, "\"timing\":{\"boundsMs\":[1,2,5,10,20,50,100,200,500,1000,2000,5000,10000],") != NULL,
	      "timing: %s", body);
	CHECK(strstr(body, "\"warpTunnels\":[]") != NULL, "warpTunnels: %s", body);
	// Every worker, and whether the process is well.
	CHECK(strstr(body, "\"workers\":[{\"index\":0,\"state\":\"running\",\"connections\":") != NULL, "workers: %s",
	      body);
	CHECK(strstr(body, "{\"index\":1,\"state\":\"running\",") != NULL, "second worker: %s", body);
	CHECK(strstr(body, "\"loopAgeMs\":") != NULL && strstr(body, "\"queuedBytes\":") != NULL, "fields: %s", body);
	CHECK(strstr(body, "\"loopLag\":{\"count\":") != NULL, "loopLag: %s", body);
	CHECK(strstr(body, "\"liveness\":{\"workerLoopAgeMaxMs\":") != NULL, "liveness: %s", body);
	CHECK(strstr(body, "\"watchdogSeconds\":15},\"drain\":{\"draining\":false,\"leftMs\":null,\"timeoutSeconds\":0}") !=
	          NULL,
	      "drain (default watchdog 15): %s", body);
	CHECK(strstr(body, "\"memory\":{\"cgroupBytes\":") != NULL, "memory: %s", body);

	// Explicit worker-watchdog-s = 0 disables the watchdog and reports watchdogSeconds: 0.
	hw_server_config off_cfg;
	hw_server_config_defaults(&off_cfg);
	off_cfg.port = 0;
	off_cfg.workers = 1;
	off_cfg.worker_watchdog_s = 0;
	hw_server *off_s = hw_server_new(&off_cfg);
	CHECK(off_s != NULL && hw_server_start(off_s) == 0, "watchdog-off server");
	http_get_path(off_s, "/stats", buf, sizeof(buf), &body);
	CHECK(strstr(body, "\"watchdogSeconds\":0},\"drain\":{\"draining\":false,\"leftMs\":null,\"timeoutSeconds\":0}") !=
	          NULL,
	      "drain (watchdog off): %s", body);
	hw_server_free(off_s);
}

// ---------------------------------------------------------------------------------- liveness and drain

static void ext_config(hw_server_config *cfg);
static hw_server *ext_start(const hw_server_config *cfg);
static void echo_round(hw_client *c, uint32_t sid, size_t total, size_t chunk, uint32_t seed);

static hw_server *small_server(int workers) {
	hw_server_config cfg;
	ext_config(&cfg);
	cfg.workers = workers;
	return ext_start(&cfg);
}

static void block_task(hw_loop *loop, void *ud) {
	(void)loop;
	usleep((useconds_t)(uintptr_t)ud * 1000);
}

static int64_t worker_age(hw_server *s, int i) {
	hw_stats_worker ws[4];
	CHECK(hw_server_stats_workers(s, ws, 4) > i, "worker %d", i);
	return ws[i].loop_age_ms;
}

// Every worker can be read from any thread, one by one: what it holds, and how long ago its loop
// last came round. A worker stuck in a callback shows it (its age grows, its neighbour's does not),
// the watchdog's test finds it and nothing else, and once it is free again its heartbeat says how
// late it ran.
static void test_worker_liveness(void) {
	hw_server *s = small_server(2);
	for (int i = 0; i < 300 && (worker_age(s, 0) < 0 || worker_age(s, 1) < 0); i++) usleep(10000);
	hw_stats_worker ws[4];
	CHECK_EQ(hw_server_stats_workers(s, ws, 4), 2);
	CHECK_EQ(hw_server_stats_workers(s, ws, 1), 2); // fewer asked for than there are
	for (int i = 0; i < 2; i++) {
		CHECK_EQ(ws[i].index, i);
		CHECK_EQ(ws[i].state, HW_WORKER_RUNNING);
		CHECK(ws[i].loop_age_ms >= 0 && ws[i].loop_age_ms < 2000, "worker %d age %lld", i,
		      (long long)ws[i].loop_age_ms);
	}
	// What the workers hold adds up to what the server holds, as of their next heartbeat.
	hw_client *c = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	echo_round(c, sid, 64 * 1024, 4096, 7);
	uint64_t streams = 0, conns = 0, in = 0;
	for (int t = 0; t < 300; t++) {
		usleep(10000);
		CHECK_EQ(hw_server_stats_workers(s, ws, 4), 2);
		streams = ws[0].streams + ws[1].streams;
		conns = ws[0].connections + ws[1].connections;
		in = ws[0].bytes_in + ws[1].bytes_in;
		if (streams == 1) break;
	}
	CHECK_EQ(streams, 1);
	CHECK_EQ(conns, 1);
	CHECK(in >= 64 * 1024, "bytes in %llu", (unsigned long long)in);
	hw_client_free(c);

	// Worker 0 is stuck for 3 s.
	CHECK_EQ(hw_loop_post(s->workers[0].loop, block_task, (void *)(uintptr_t)3000), 0);
	usleep(2600000);
	uint64_t now = hw_now_ms();
	int64_t stuck = worker_age(s, 0), well = worker_age(s, 1);
	CHECK(stuck >= 2000, "the stuck worker's age %lld", (long long)stuck);
	CHECK(well >= 0 && well < 1500, "the other's age %lld", (long long)well);
	CHECK_EQ(server_watchdog_stale(s, now, 2000), 0);
	CHECK_EQ(server_watchdog_stale(s, now, 60000), -1);
	hw_server_stats st;
	hw_server_stats_get(s, &st);
	CHECK_EQ(st.worker_count, 2);
	CHECK(st.worker_loop_age_max_ms >= 2000, "max age %lld", (long long)st.worker_loop_age_max_ms);
	CHECK(st.maintenance_age_ms >= 0 && st.maintenance_age_ms < 2500, "maintenance age %lld",
	      (long long)st.maintenance_age_ms);
	// Free again: its next heartbeat is on time, and it says how late the one before was.
	for (int t = 0; t < 300 && worker_age(s, 0) >= 1000; t++) usleep(10000);
	CHECK(worker_age(s, 0) < 1000, "age %lld after the block", (long long)worker_age(s, 0));
	CHECK_EQ(hw_server_stats_workers(s, ws, 4), 2);
	CHECK(ws[0].loop_lag.sum_us >= 2000000, "lag %llu us", (unsigned long long)ws[0].loop_lag.sum_us);
	CHECK(ws[0].loop_lag.buckets[11] >= 1, "a lag of up to 5 s"); // bounds 2000 < x <= 5000 ms
	CHECK(server_watchdog_stale(s, hw_now_ms(), 2000) < 0, "nothing stuck now");
	hw_server_free(s);
}

static int conn_closed_within(hw_client *c, int ms) {
	uint64_t end = hw_now_ms() + (uint64_t)ms;
	while (hw_now_ms() < end) {
		hw_client_event ev;
		int r = hw_client_poll(c, 50, &ev);
		if (r < 0) return 1;
	}
	return 0;
}

static int all_stopped(hw_server *s, int ms) {
	for (int t = 0; t * 10 < ms; t++) {
		hw_stats_worker ws[4];
		int n = hw_server_stats_workers(s, ws, 4), stopped = 0;
		for (int i = 0; i < n; i++) stopped += ws[i].state == HW_WORKER_STOPPED;
		if (stopped == n) return 1;
		usleep(10000);
	}
	return 0;
}

// A drain takes no new client and drops none that has a stream open: those go on, and may open
// more, until they end. A client with no stream is closed once it has been quiet for a second.
// When the last connection has gone, the server stops by itself.
static void test_drain(void) {
	hw_server *s = small_server(2);
	uint16_t port = hw_server_port(s);
	hw_client *busy = connect_to(s, 1, NULL, NULL, 0);
	hw_client *idle = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(busy, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	echo_round(busy, sid, 4096, 1024, 1);
	uint64_t t0 = hw_now_ms();
	hw_server_drain(s, 20000);
	hw_server_drain(s, 1); // a second call changes nothing
	hw_server_stats st;
	hw_server_stats_get(s, &st);
	CHECK_EQ(st.draining, 1);
	CHECK(st.drain_left_ms > 15000 && st.drain_left_ms <= 20000, "left %lld", (long long)st.drain_left_ms);
	// The listeners close at once.
	int refused = 0;
	for (int t = 0; t < 100 && !refused; t++) {
		int fd = hw_connect_tcp("127.0.0.1", port, 1000);
		refused = fd < 0;
		if (fd >= 0) close(fd);
		if (!refused) usleep(10000);
	}
	CHECK(refused, "a new connection was accepted while draining");
	// The client with nothing open goes, within its second of quiet and a tick.
	CHECK(conn_closed_within(idle, 3000), "the idle client was not closed");
	// The busy one goes on, over the stream it had and over one it opens now.
	echo_round(busy, sid, 256 * 1024, 16384, 2);
	uint32_t sid2;
	CHECK_EQ(hw_client_open(busy, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid2), 0);
	echo_round(busy, sid2, 4096, 1024, 3);
	CHECK(!all_stopped(s, 1500), "stopped with a stream open");
	CHECK_EQ(hw_client_close_stream(busy, sid, HW_CLOSE_VOLUNTARY), 0);
	CHECK_EQ(hw_client_close_stream(busy, sid2, HW_CLOSE_VOLUNTARY), 0);
	CHECK_EQ(hw_client_flush(busy), 0);
	CHECK(conn_closed_within(busy, 4000), "the client was not closed once its streams were");
	CHECK(all_stopped(s, 3000), "the server did not stop once drained");
	CHECK(hw_now_ms() - t0 < 15000, "the drain waited for its deadline");
	hw_client_free(busy);
	hw_client_free(idle);
	hw_server_free(s);
}

// What is still open at the drain's deadline is closed then, and the server stops; a drain of no
// time at all is a stop.
static void test_drain_deadline(void) {
	hw_server *s = small_server(2);
	hw_client *c = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	echo_round(c, sid, 4096, 1024, 4);
	uint64_t t0 = hw_now_ms();
	hw_server_drain(s, 1500);
	usleep(500000);
	echo_round(c, sid, 4096, 1024, 5); // still open
	CHECK(conn_closed_within(c, 4000), "not closed at the deadline");
	uint64_t took = hw_now_ms() - t0;
	CHECK(took >= 1400, "closed after %llu ms, before the deadline", (unsigned long long)took);
	CHECK(all_stopped(s, 3000), "the server did not stop at the deadline");
	hw_client_free(c);
	hw_server_free(s);

	s = small_server(1);
	hw_server_drain(s, 0);
	CHECK(all_stopped(s, 2000), "a drain of 0 is a stop");
	hw_server_free(s);
}

static size_t http_get_root(hw_server *s, char *buf, size_t cap) {
	int fd = hw_connect_tcp("127.0.0.1", hw_server_port(s), 2000);
	CHECK(fd >= 0, "connect");
	const char *req = "GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
	CHECK_EQ(write(fd, req, strlen(req)), (ssize_t)strlen(req));
	size_t n = 0;
	for (;;) {
		ssize_t r = read(fd, buf + n, cap - 1 - n);
		if (r <= 0) break;
		n += (size_t)r;
	}
	buf[n] = '\0';
	close(fd);
	return n;
}

// webclient-wisp-url is spliced into the served page before </head>; without it the page is as built.
static void test_webclient_wisp_url(void) {
	static char buf[65536];
	http_get_root(g_server, buf, sizeof(buf));
	CHECK(strncmp(buf, "HTTP/1.1 200 OK", 15) == 0, "status: %.20s", buf);
	CHECK(strstr(buf, "window.HOLYWISP_CONFIG = {") == NULL, "nothing injected by default");

	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	strcpy(cfg.host, "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.log_level = HW_LOG_NONE;
	strcpy(cfg.webclient_wisp_url, "wss://relay.example/pipe/k/");
	hw_server *s = hw_server_new(&cfg);
	CHECK(s != NULL, "server");
	CHECK_EQ(hw_server_start(s), 0);
	http_get_root(s, buf, sizeof(buf));
	CHECK(strncmp(buf, "HTTP/1.1 200 OK", 15) == 0, "status: %.20s", buf);
	const char *inj = strstr(buf, "window.HOLYWISP_CONFIG = { wisp: \"wss://relay.example/pipe/k/\" };");
	const char *head_end = strstr(buf, "</head>");
	CHECK(inj != NULL, "config injected");
	CHECK(head_end != NULL && inj < head_end, "injected before </head>");
	hw_server_free(s);
}

// The plain-HTTP paths are matched without their query string: a cache buster on /health or a
// page's ?q on / is the same resource, not the banner. A path that only starts like one is not it.
static void test_plain_http_query(void) {
	static char buf[65536];
	const char *body;
	http_get_path(g_server, "/health?x=1", buf, sizeof(buf), &body);
	CHECK(strncmp(buf, "HTTP/1.1 200 OK", 15) == 0, "status: %.20s", buf);
	CHECK_STR(body, "{\"status\":\"ok\"}\n");
	http_get_path(g_server, "/health?", buf, sizeof(buf), &body);
	CHECK_STR(body, "{\"status\":\"ok\"}\n");
	http_get_path(g_server, "/stats?pretty", buf, sizeof(buf), &body);
	CHECK(strncmp(buf, "HTTP/1.1 200 OK", 15) == 0, "status: %.20s", buf);
	CHECK(body[0] == '{' && strstr(body, "\"connections\":{\"total\":") != NULL, "stats: %.80s", body);
	http_get_path(g_server, "/?q=1", buf, sizeof(buf), &body);
	CHECK(strncmp(buf, "HTTP/1.1 200 OK", 15) == 0, "status: %.20s", buf);
	CHECK(strstr(buf, "text/html") != NULL && strncmp(body, "<!doctype html>", 15) == 0, "page: %.80s", body);
	const char *not_them[] = {"/healthz", "/health/x", "/statsx", "/x?/health", "/#"};
	for (size_t i = 0; i < sizeof(not_them) / sizeof(not_them[0]); i++) {
		http_get_path(g_server, not_them[i], buf, sizeof(buf), &body);
		CHECK(strstr(body, "holyWisp: a Wisp server") == body, "%s: %.80s", not_them[i], body);
	}
}

static void test_connection_counts(void) {
	hw_server_stats before, after;
	// Prior subtests close their connections asynchronously (deferred free on the worker loop), so
	// settle to a quiet baseline before measuring; otherwise the active delta races a late close.
	hw_server_stats_get(g_server, &before);
	for (int i = 0; i < 300; i++) {
		usleep(10000);
		hw_server_stats_get(g_server, &after);
		if (after.connections_active == before.connections_active) break;
		before = after;
	}
	hw_server_stats_get(g_server, &before);
	hw_client *a = connect_to(g_server, 0, NULL, NULL, 0);
	hw_client *b = connect_to(g_server, 1, NULL, NULL, 0);
	hw_server_stats_get(g_server, &after);
	// total only ever increments (at accept), so its delta is race-free.
	CHECK_EQ(after.connections_total, before.connections_total + 2);
	// Both are WebSockets; a poll of /health on the same port is a connection, but not one of those.
	CHECK_EQ(after.ws_connections_total, before.ws_connections_total + 2);
	CHECK(after.ws_connections_active >= before.ws_connections_active + 2, "websockets active %llu -> %llu",
	      (unsigned long long)before.ws_connections_active, (unsigned long long)after.ws_connections_active);
	char page[1024];
	const char *body;
	http_get_path(g_server, "/health", page, sizeof(page), &body);
	hw_server_stats polled;
	hw_server_stats_get(g_server, &polled);
	CHECK_EQ(polled.connections_total, after.connections_total + 1);
	CHECK_EQ(polled.ws_connections_total, after.ws_connections_total);
	CHECK_EQ(polled.http_replies, after.http_replies + 1);
	CHECK(after.connections_active >= before.connections_active + 2, "active grew by at least 2 (%llu -> %llu)",
	      (unsigned long long)before.connections_active, (unsigned long long)after.connections_active);
	hw_client_free(a);
	hw_client_free(b);
	for (int i = 0; i < 300; i++) {
		hw_server_stats_get(g_server, &after);
		if (after.connections_active <= before.connections_active) break;
		usleep(10000);
	}
	CHECK(after.connections_active <= before.connections_active, "active settled back");
	CHECK(after.ws_connections_active <= before.ws_connections_active, "websockets settled back");
	CHECK(after.bytes_in > 0 && after.bytes_out > 0, "byte counters moved");
}

// A new connection goes to the worker with the fewest, whichever worker's listener the kernel
// chose for it: eight connections on four workers are two each, not what a hash happens to make
// of eight source ports, and connections that arrive after some have left fill the gaps.
static void test_connections_spread(void) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	strcpy(cfg.host, "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 4;
	cfg.log_level = HW_LOG_WARN;
	hw_server *s = hw_server_new(&cfg);
	CHECK(s != NULL, "server: %s", strerror(errno));
	CHECK_EQ(hw_server_start(s), 0);
	hw_server_stats st;
	hw_client *c[8];
	for (int round = 0; round < 3; round++) {
		// Every connection is usable, the ones that were handed to another worker included.
		for (int i = 0; i < 8; i++) {
			if (round > 0 && i % 2) continue; // those stayed
			c[i] = connect_to(s, i % 2, NULL, NULL, 0);
			CHECK(c[i] != NULL, "connection %d of round %d", i, round);
		}
		hw_server_stats_get(s, &st);
		CHECK_EQ(st.connections_active, 8);
		CHECK(st.worker_connections_min == 2 && st.worker_connections_max == 2, "round %d: %llu to %llu per worker",
		      round, (unsigned long long)st.worker_connections_min, (unsigned long long)st.worker_connections_max);
		// Half of them leave, from whichever workers they were on.
		for (int i = 0; i < 8; i += 2) hw_client_free(c[i]);
		for (int i = 0; i < 500; i++) {
			hw_server_stats_get(s, &st);
			if (st.connections_active == 4) break;
			usleep(10000);
		}
		CHECK_EQ(st.connections_active, 4);
		usleep(50000); // the count a worker is chosen by goes down one loop turn after `active`
	}
	for (int i = 1; i < 8; i += 2) hw_client_free(c[i]);
	hw_server_free(s);
}

// ---------------------------------------------------------------------------------- UDP re-homing

// A worker's connection fields are its loop's alone, including in a test. A posted task takes the
// snapshot; the release/acquire done flag publishes it to the controlling thread.
typedef struct {
	_Atomic int done;
	uint64_t placement;
	int conns;
	int placed;
	int read_bytes;
} worker_view;

typedef struct {
	hw_worker *worker;
	worker_view *view;
} worker_view_req;

static void worker_view_cb(hw_loop *loop, void *ud) {
	(void)loop;
	worker_view_req *req = ud;
	worker_view *v = req->view;
	v->placement = worker_placement(req->worker);
	for (hw_conn *c = req->worker->conns; c; c = c->lnext) {
		v->conns++;
		v->placed += c->placed;
		v->read_bytes += (int)hw_buf_avail(&c->rbuf);
	}
	atomic_store_explicit(&v->done, 1, memory_order_release);
}

static void worker_view_get(hw_server *s, int index, worker_view *v) {
	memset(v, 0, sizeof(*v));
	worker_view_req req = {.worker = &s->workers[index], .view = v};
	CHECK_EQ(hw_loop_post(req.worker->loop, worker_view_cb, &req), 0);
	for (int i = 0; i < 500 && !atomic_load_explicit(&v->done, memory_order_acquire); i++) usleep(10000);
	CHECK(atomic_load_explicit(&v->done, memory_order_acquire), "worker %d snapshot timed out", index);
}

// Two UDP connections that arrived on different workers are packed onto one once the second has
// arrived. Optionally return the final views.
static int udp_pair_packed(hw_server *s, worker_view out[2]) {
	worker_view v[2];
	for (int t = 0; t < 500; t++) {
		worker_view_get(s, 0, &v[0]);
		worker_view_get(s, 1, &v[1]);
		uint64_t udp0 = worker_udp_count(v[0].placement), udp1 = worker_udp_count(v[1].placement);
		if (v[0].conns + v[1].conns == 2 && udp0 + udp1 == 2 &&
		    ((v[0].conns == 2 && v[1].conns == 0) || (v[0].conns == 0 && v[1].conns == 2))) {
			if (out) memcpy(out, v, sizeof(v));
			return 1;
		}
		usleep(10000);
	}
	return 0;
}

// Wait until one worker counts a UDP connection. Two first UDP CONNECTs handled at the same moment
// on two workers each find the other with none yet and stay where they are (server_udp_home), so a
// case that wants the pair opens the second only once the first is counted.
static int udp_one_placed(hw_server *s) {
	for (int t = 0; t < 500; t++) {
		worker_view v[2];
		worker_view_get(s, 0, &v[0]);
		worker_view_get(s, 1, &v[1]);
		if (worker_udp_count(v[0].placement) + worker_udp_count(v[1].placement) == 1) return 1;
		usleep(10000);
	}
	return 0;
}

static int placement_all_zero(hw_server *s) {
	for (int t = 0; t < 500; t++) {
		worker_view v[2];
		worker_view_get(s, 0, &v[0]);
		worker_view_get(s, 1, &v[1]);
		if (!v[0].placement && !v[1].placement && !v[0].conns && !v[1].conns) return 1;
		usleep(10000);
	}
	return 0;
}

static void socket_write_full(int fd, const uint8_t *buf, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, buf + off, len - off);
		CHECK(n > 0, "write: %s", strerror(errno));
		off += (size_t)n;
	}
}

typedef struct {
	int fd;
	uint8_t buf[16384];
	size_t off, have;
} raw_ws;

// What is left of the buffer, written so that the compiler sees it is never more than the buffer:
// GCC 15's fortified read() refused `sizeof(r->buf) - r->have` as possibly 16388 bytes or more.
static size_t raw_ws_room(const raw_ws *r) {
	return r->have < sizeof(r->buf) ? sizeof(r->buf) - r->have : 0;
}

static void raw_ws_open(raw_ws *r, hw_server *s) {
	memset(r, 0, sizeof(*r));
	r->fd = socket(AF_INET, SOCK_STREAM, 0);
	CHECK(r->fd >= 0, "socket");
	struct sockaddr_in sin = {
	    .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK), .sin_port = htons(hw_server_port(s))};
	CHECK_EQ(connect(r->fd, (struct sockaddr *)&sin, sizeof(sin)), 0);
	char req[1024];
	size_t n = hw_http_write_upgrade(req, sizeof(req), "127.0.0.1", hw_server_port(s), "/",
	                                 "dGhlIHNhbXBsZSBub25jZQ==", NULL, NULL);
	CHECK(n > 0, "upgrade request");
	socket_write_full(r->fd, (const uint8_t *)req, n);
	char accept[HW_WS_ACCEPT_LEN + 1];
	hw_ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==", accept);
	uint64_t deadline = hw_now_ms() + 5000;
	for (;;) {
		int head = hw_http_parse_upgrade_response(r->buf, r->have, accept, NULL, 0);
		if (head > 0) {
			r->off = (size_t)head;
			return;
		}
		CHECK_EQ(head, HW_ERR_AGAIN);
		CHECK(hw_now_ms() < deadline && r->have < sizeof(r->buf), "upgrade response");
		struct pollfd pfd = {.fd = r->fd, .events = POLLIN};
		CHECK(poll(&pfd, 1, 100) >= 0, "poll: %s", strerror(errno));
		if (pfd.revents) {
			ssize_t got = read(r->fd, r->buf + r->have, raw_ws_room(r));
			CHECK(got > 0, "read upgrade: %s", strerror(errno));
			r->have += (size_t)got;
		}
	}
}

// One whole server Wisp packet. Its payload stays valid until the next call.
static void raw_ws_next(raw_ws *r, hw_wisp_packet *out) {
	uint64_t deadline = hw_now_ms() + 5000;
	for (;;) {
		if (r->have > r->off) {
			hw_ws_frame f;
			int hl = hw_ws_parse_header(r->buf + r->off, r->have - r->off, &f);
			CHECK(hl > 0 || hl == HW_ERR_AGAIN, "server frame header");
			if (hl > 0 && r->have - r->off >= (size_t)hl + f.payload_len) {
				CHECK_EQ(f.opcode, HW_WS_BINARY);
				CHECK(!f.masked, "server frames are unmasked");
				CHECK_EQ(hw_wisp_parse(r->buf + r->off + (size_t)hl, (size_t)f.payload_len, out), 0);
				r->off += (size_t)hl + (size_t)f.payload_len;
				return;
			}
		}
		CHECK(hw_now_ms() < deadline, "server packet timed out");
		if (r->off) {
			memmove(r->buf, r->buf + r->off, r->have - r->off);
			r->have -= r->off;
			r->off = 0;
		}
		CHECK(r->have < sizeof(r->buf), "server packet buffer full");
		struct pollfd pfd = {.fd = r->fd, .events = POLLIN};
		int pr = poll(&pfd, 1, 100);
		CHECK(pr >= 0, "poll: %s", strerror(errno));
		if (pr > 0) {
			ssize_t n = read(r->fd, r->buf + r->have, raw_ws_room(r));
			CHECK(n > 0, "read packet: %s", strerror(errno));
			r->have += (size_t)n;
		}
	}
}

static size_t raw_ws_frame(uint8_t *out, size_t cap, const uint8_t *payload, size_t len) {
	static const uint8_t mask[4] = {0x12, 0x34, 0x56, 0x78};
	size_t hl = hw_ws_write_header(out, 1, HW_WS_BINARY, len, mask);
	CHECK(hl + len <= cap, "frame buffer");
	hw_ws_mask_copy(out + hl, payload, len, mask, 0);
	return hl + len;
}

// The second connection's CONNECT, one DATA and three bytes of the next frame arrive together.
// The moved connection must handle the CONNECT and DATA on its new worker, carry those three
// bytes in its own rbuf, and finish the frame there without losing or reordering either datagram.
static void test_udp_rehome_coalesced(void) {
	hw_server *s = small_server(2);
	hw_client *first = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(first, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	CHECK_EQ(hw_client_send(first, sid, "seed", 4), 0);
	uint8_t seed[4];
	CHECK_EQ(hw_client_read_exact(first, sid, seed, sizeof(seed), 5000), 4);

	raw_ws raw;
	raw_ws_open(&raw, s);
	hw_wisp_packet packet;
	raw_ws_next(&raw, &packet);
	CHECK_EQ(packet.type, HW_WISP_CONTINUE);
	CHECK_EQ(packet.stream_id, 0);

	uint8_t connect_pkt[64], data1[HW_WISP_HEADER_LEN + 5], data2[HW_WISP_HEADER_LEN + 6];
	static const uint8_t first_bytes[5] = {'f', 'i', 'r', 's', 't'};
	static const uint8_t second_bytes[6] = {'s', 'e', 'c', 'o', 'n', 'd'};
	size_t cn = hw_wisp_build_connect(connect_pkt, sizeof(connect_pkt), 41, HW_STREAM_UDP, g_udp_echo_port, "127.0.0.1",
	                                  9);
	CHECK(cn > 0, "CONNECT");
	hw_wisp_write_header(data1, HW_WISP_DATA, 41);
	memcpy(data1 + HW_WISP_HEADER_LEN, first_bytes, sizeof(first_bytes));
	hw_wisp_write_header(data2, HW_WISP_DATA, 41);
	memcpy(data2 + HW_WISP_HEADER_LEN, second_bytes, sizeof(second_bytes));
	uint8_t wire[256];
	size_t len = raw_ws_frame(wire, sizeof(wire), connect_pkt, cn);
	len += raw_ws_frame(wire + len, sizeof(wire) - len, data1, sizeof(data1));
	size_t following = len;
	len += raw_ws_frame(wire + len, sizeof(wire) - len, data2, sizeof(data2));
	size_t split = following + 3;
	socket_write_full(raw.fd, wire, split);
	raw_ws_next(&raw, &packet);
	CHECK_EQ(packet.type, HW_WISP_DATA);
	CHECK_EQ(packet.stream_id, 41);
	CHECK_EQ(packet.payload_len, 5);
	CHECK(memcmp(packet.payload, "first", 5) == 0, "coalesced DATA");

	worker_view v[2];
	CHECK(udp_pair_packed(s, v), "the second UDP connection did not migrate and arrive");
	int home = v[0].conns == 2 ? 0 : 1;
	CHECK_EQ(v[home].placement, worker_place_word(2, 2));
	CHECK_EQ(v[home].placed, 2);
	CHECK_EQ(v[home].read_bytes, 3); // the partial following frame crossed with the connection
	CHECK_EQ(v[!home].placement, 0);
	socket_write_full(raw.fd, wire + split, len - split);
	raw_ws_next(&raw, &packet);
	CHECK_EQ(packet.type, HW_WISP_DATA);
	CHECK_EQ(packet.stream_id, 41);
	CHECK_EQ(packet.payload_len, 6);
	CHECK(memcmp(packet.payload, "second", 6) == 0, "partial following DATA");

	close(raw.fd);
	hw_client_free(first);
	CHECK(placement_all_zero(s), "placement counts did not return to zero after both closes");
	hw_server_free(s);
}

// A TCP CONNECT fixes the connection's home before a later UDP one, so the UDP stream neither
// moves it nor counts it as UDP for packing.
static void test_udp_no_rehome_after_tcp(void) {
	hw_server *s = small_server(2);
	hw_client *c = connect_to(s, 0, NULL, NULL, 0);
	uint32_t tcp;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &tcp), 0);
	CHECK_EQ(hw_client_send(c, tcp, "tcp", 3), 0);
	uint8_t buf[3];
	CHECK_EQ(hw_client_read_exact(c, tcp, buf, sizeof(buf), 5000), 3);
	worker_view before[2];
	worker_view_get(s, 0, &before[0]);
	worker_view_get(s, 1, &before[1]);
	CHECK_EQ(before[0].conns + before[1].conns, 1);
	int home = before[0].conns == 1 ? 0 : 1;
	CHECK_EQ(before[home].placed, 1);
	uint32_t udp;
	CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &udp), 0);
	CHECK_EQ(hw_client_send(c, udp, "udp", 3), 0);
	CHECK_EQ(hw_client_read_exact(c, udp, buf, sizeof(buf), 5000), 3);
	worker_view after[2];
	worker_view_get(s, 0, &after[0]);
	worker_view_get(s, 1, &after[1]);
	CHECK_EQ(after[home].conns, 1);
	CHECK_EQ(after[home].placement, worker_place_word(1, 0));
	CHECK_EQ(after[!home].conns, 0);
	hw_client_free(c);
	CHECK(placement_all_zero(s), "TCP connection count did not settle");
	hw_server_free(s);
}

// With nowhere to move, the first UDP stream follows the ordinary path and reserves no UDP count.
static void test_udp_no_rehome_one_worker(void) {
	hw_server *s = small_server(1);
	hw_client *c = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	CHECK_EQ(hw_client_send(c, sid, "one", 3), 0);
	uint8_t buf[3];
	CHECK_EQ(hw_client_read_exact(c, sid, buf, sizeof(buf), 5000), 3);
	worker_view v;
	worker_view_get(s, 0, &v);
	CHECK_EQ(v.conns, 1);
	CHECK_EQ(v.placed, 0);
	CHECK_EQ(v.placement, worker_place_word(1, 0));
	hw_client_free(c);
	hw_server_free(s);
}

// The two former races, in the exact states in which they happened: a stale (load=1, UDP=1)
// observation must not reserve after the UDP close and TCP arrival, and a successful reservation
// with no conns or inbox entry yet must still keep the worker out of DRAINED. The rollback returns
// both halves of the word, and simulated closes leave no count behind.
static void test_udp_rehome_reservation_races(void) {
	hw_server_config cfg;
	ext_config(&cfg);
	cfg.workers = 2;
	hw_server *s = hw_server_new(&cfg); // not started: the worker fields are the controlling thread's
	CHECK(s != NULL, "server: %s", strerror(errno));
	hw_worker *self = &s->workers[0], *target = &s->workers[1];
	atomic_store(&self->placement, worker_place_word(1, 0));
	atomic_store(&target->placement, worker_place_word(1, 1));
	uint64_t observed = worker_placement(target);
	atomic_store(&target->placement, worker_place_word(1, 0)); // UDP close, then TCP arrival
	CHECK(!worker_udp_reserve(target, observed), "a stale UDP/load observation reserved the worker");
	CHECK_EQ(worker_placement(target), worker_place_word(1, 0));

	atomic_store(&target->placement, worker_place_word(1, 1));
	CHECK(server_udp_home(self) == target, "eligible UDP worker not selected");
	CHECK_EQ(worker_placement(target), worker_place_word(2, 2));
	CHECK(!worker_drain_mark(target, 0), "reserved but not arrived looked drained");
	server_udp_home_undo(self, target); // handoff fallback
	CHECK_EQ(worker_placement(target), worker_place_word(1, 1));
	CHECK_EQ(worker_placement(self), worker_place_word(1, 1));

	atomic_store(&self->placement, worker_place_word(1, 0));
	atomic_store(&target->placement, worker_place_word(1, 0));
	CHECK(server_udp_home(self) == NULL, "a TCP-only worker was selected");
	CHECK_EQ(worker_placement(target), worker_place_word(1, 0));
	CHECK_EQ(worker_placement(self), worker_place_word(1, 1));

	atomic_store(&self->placement, worker_place_word(1, 1));
	atomic_store(&target->placement, worker_place_word(1, 1));
	atomic_fetch_sub(&self->placement, HW_WORKER_UDP_PAIR);
	atomic_fetch_sub(&target->placement, HW_WORKER_UDP_PAIR);
	CHECK_EQ(worker_placement(self), 0);
	CHECK_EQ(worker_placement(target), 0);
	hw_server_free(s);
}

// Drain's empty observation and its state change are one atomic decision too. In the first order
// the target becomes eligible and reserves after the empty observation, so drain's 0->BIT CAS must
// fail. In the second drain sets BIT while a reserver holds a stale (1,1), so that reservation must
// fail. Neither order can produce DRAINED with a live reserved handoff.
static void test_udp_rehome_drain_ordering(void) {
	hw_server_config cfg;
	ext_config(&cfg);
	cfg.workers = 2;
	hw_server *s = hw_server_new(&cfg); // not started: no loop owns these fields yet
	CHECK(s != NULL, "server: %s", strerror(errno));
	hw_worker *self = &s->workers[0], *target = &s->workers[1];

	atomic_store(&target->placement, 0);                       // drain observes empty conns, inbox and placement here
	atomic_store(&target->placement, worker_place_word(1, 1)); // a UDP connection then becomes eligible
	CHECK(worker_udp_reserve(target, worker_place_word(1, 1)), "eligible reservation did not win");
	CHECK(!worker_drain_mark(target, 0), "drain marked over a winning reservation");
	CHECK_EQ(worker_placement(target), worker_place_word(2, 2));

	atomic_store(&target->placement, worker_place_word(1, 1));
	uint64_t observed = worker_placement(target);
	atomic_store(&target->placement, 0); // the old connection leaves before drain's CAS
	CHECK(worker_drain_mark(target, 0), "an actually empty worker did not drain");
	CHECK_EQ(worker_placement(target), HW_WORKER_DRAIN_BIT);
	CHECK(!worker_udp_reserve(target, observed), "a stale reservation crossed DRAINED");
	CHECK_EQ(worker_placement(target), HW_WORKER_DRAIN_BIT);
	CHECK_EQ(worker_load(target), 0);
	CHECK_EQ(worker_udp_count(worker_placement(target)), 0); // DRAIN_BIT is not a UDP count
	atomic_store(&self->placement, worker_place_word(1, 0));
	CHECK(server_udp_home(self) == NULL, "server_udp_home selected a DRAINED worker");
	CHECK_EQ(worker_placement(target), HW_WORKER_DRAIN_BIT);
	hw_server_free(s);
}

// A real drain must not finish in the gap between a destination reservation and its inbox arrival.
// Reserve explicitly, let the destination's only existing connection close, then drain. The target
// has neither conns nor an inbox entry, only the reserved load; releasing that count lets it finish.
static void test_udp_rehome_drain_reservation(void) {
	hw_server *s = small_server(2);
	hw_client *a = connect_to(s, 0, NULL, NULL, 0);
	hw_client *b = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(a, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	worker_view v[2];
	for (int t = 0; t < 500; t++) {
		worker_view_get(s, 0, &v[0]);
		worker_view_get(s, 1, &v[1]);
		if (v[0].placed + v[1].placed == 1) break;
		usleep(10000);
	}
	CHECK_EQ(v[0].conns + v[1].conns, 2);
	CHECK_EQ(v[0].placed + v[1].placed, 1);
	int target = v[0].placed == 1 ? 0 : 1;
	int source = !target;
	CHECK(server_udp_home(&s->workers[source]) == &s->workers[target], "destination not reserved");
	hw_client_free(a);
	for (int t = 0; t < 500; t++) {
		worker_view_get(s, target, &v[target]);
		if (v[target].conns == 0) break;
		usleep(10000);
	}
	CHECK_EQ(v[target].conns, 0);
	CHECK_EQ(v[target].placement, worker_place_word(1, 1)); // the reservation alone remains

	hw_server_drain(s, 5000);
	usleep(1400000); // the other, streamless connection has had its one quiet second
	hw_stats_worker ws[2];
	CHECK_EQ(hw_server_stats_workers(s, ws, 2), 2);
	CHECK_EQ(ws[target].state, HW_WORKER_DRAINING);
	CHECK(!all_stopped(s, 50), "drain finished with a reserved arrival unaccounted for");
	CHECK_EQ(worker_placement(&s->workers[target]), worker_place_word(1, 1));
	atomic_fetch_sub(&s->workers[target].placement, HW_WORKER_UDP_PAIR);
	CHECK(all_stopped(s, 3000), "releasing the reservation did not let the drain finish");
	hw_client_free(b);
	hw_server_free(s);
}

// Shutdown with the handoff complete but both clients still open reclaims the connection on its
// new worker; ASan/LSan checks the deferred frees and the saved packet's lifetime.
static void test_udp_rehome_shutdown(void) {
	hw_server *s = small_server(2);
	hw_client *a = connect_to(s, 0, NULL, NULL, 0);
	hw_client *b = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(a, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	CHECK(udp_one_placed(s), "the first UDP connection was not counted");
	CHECK_EQ(hw_client_open(b, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	CHECK(udp_pair_packed(s, NULL), "UDP pair did not arrive before shutdown");
	hw_server_free(s);
	hw_client_free(a);
	hw_client_free(b);
}

// A stopped destination cannot run its inbox task. Its reserved connection remains in that inbox
// until hw_server_free reclaims it, rather than being lost between two workers' conns lists.
static void test_udp_rehome_shutdown_in_flight(void) {
	hw_server *s = small_server(2);
	hw_client *a = connect_to(s, 0, NULL, NULL, 0);
	hw_client *b = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(a, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	worker_view v[2];
	for (int t = 0; t < 500; t++) {
		worker_view_get(s, 0, &v[0]);
		worker_view_get(s, 1, &v[1]);
		if (v[0].placed + v[1].placed == 1) break;
		usleep(10000);
	}
	CHECK_EQ(v[0].placed + v[1].placed, 1);
	int target = v[0].placed ? 0 : 1;
	int source = !target;
	hw_loop_stop(s->workers[target].loop);
	int stopped = 0;
	for (int t = 0; t < 500; t++) {
		hw_stats_worker ws[2];
		CHECK_EQ(hw_server_stats_workers(s, ws, 2), 2);
		if (ws[target].state == HW_WORKER_STOPPED) {
			stopped = 1;
			break;
		}
		usleep(10000);
	}
	CHECK(stopped, "destination worker did not stop");

	CHECK_EQ(hw_client_open(b, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, &sid), 0);
	for (int t = 0; t < 500; t++) {
		if (worker_placement(&s->workers[target]) == worker_place_word(2, 2) &&
		    worker_placement(&s->workers[source]) == 0) {
			break;
		}
		usleep(10000);
	}
	CHECK_EQ(worker_placement(&s->workers[target]), worker_place_word(2, 2));
	CHECK_EQ(worker_placement(&s->workers[source]), 0);
	hw_server_free(s); // the destination's inbox still holds b
	hw_client_free(a);
	hw_client_free(b);
}

// The workers' listeners are an SO_REUSEPORT group, which a socket of the same user could join: a
// second server on a port the first holds must fail to start, not take a share of its accepts.
static void test_port_not_shared(void) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	strcpy(cfg.host, "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 2;
	cfg.log_level = HW_LOG_ERROR;
	hw_server *first = hw_server_new(&cfg);
	CHECK(first != NULL, "first server: %s", strerror(errno));
	CHECK_EQ(hw_server_start(first), 0);
	cfg.port = hw_server_port(first);
	for (int workers = 1; workers <= 2; workers++) {
		cfg.workers = workers;
		errno = 0;
		hw_server *second = hw_server_new(&cfg);
		CHECK(second == NULL, "a second server with %d worker(s) started on port %u", workers, cfg.port);
		CHECK_EQ(errno, EADDRINUSE);
		if (second) hw_server_free(second);
	}
	// Every connection still reaches the first.
	for (int i = 0; i < 8; i++) {
		hw_client *c = connect_to(first, 0, NULL, NULL, 0);
		CHECK(c != NULL, "connection %d", i);
		if (c) hw_client_free(c);
	}
	hw_server_free(first);
	// And the port is free for the next server once the first is gone.
	hw_server *next = hw_server_new(&cfg);
	CHECK(next != NULL, "a server after the first: %s", strerror(errno));
	if (next) hw_server_free(next);
}

// Echo `total` bytes in packets of `chunk` through stream sid and check that they come back whole.
static void echo_round(hw_client *c, uint32_t sid, size_t total, size_t chunk, uint32_t seed) {
	uint8_t *data = malloc(total);
	uint8_t *back = malloc(total);
	fill_pattern(data, total, seed);
	size_t sent = 0, got = 0;
	while (got < total) {
		if (sent < total) {
			size_t n = HW_MIN(chunk, total - sent);
			CHECK_EQ(hw_client_send(c, sid, data + sent, n), 0);
			sent += n;
		}
		hw_client_event ev;
		int r;
		while ((r = hw_client_poll(c, sent < total ? 0 : 5000, &ev)) > 0) {
			if (ev.type == HW_CEV_DATA && ev.stream_id == sid) {
				CHECK(got + ev.len <= total, "overflow");
				memcpy(back + got, ev.data, ev.len);
				got += ev.len;
			} else if (ev.type != HW_CEV_CONTINUE) {
				CHECK(0, "unexpected event %d on stream %u (reason %u)", ev.type, ev.stream_id, ev.reason);
			}
			if (sent < total || got >= total) break;
		}
		CHECK(r >= 0, "poll: %d", r);
		if (r == 0 && sent >= total) CHECK(0, "timed out with %zu/%zu bytes", got, total);
	}
	CHECK(memcmp(data, back, total) == 0, "%zu bytes in %zu-byte packets intact", total, chunk);
	free(data);
	free(back);
}

// The server's open relay pipes, once they are `want` or wait_ms has passed.
static uint64_t relay_pipes(hw_server *s, uint64_t want, int wait_ms) {
	hw_server_stats st;
	for (int i = 0;; i++) {
		hw_server_stats_get(s, &st);
		if (st.relay_pipes == want || i * 10 >= wait_ms) return st.relay_pipes;
		usleep(10000);
	}
}

// A relay pipe is two descriptors and 1 MiB of the kernel's per-user pipe budget, so a stream
// holds one only while it is bulk and busy: it gives it back when its reads turn small, and when it
// has not filled it for a sweep. A stream that has given its pipe back still relays every byte,
// and takes a pipe again when it goes bulk again.
static void test_relay_pipes_given_back(void) {
	// Leaving bulk mode. No sweep comes within the case: with no timeouts it runs every 5 s, and
	// it only takes a pipe that went unfilled for a whole interval.
	hw_server *s = pipe_server(0);
	hw_client *c = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	echo_round(c, sid, 8u * 1024 * 1024, 512 * 1024, 300);
	if (relay_pipes(s, 1, 0) == 0) {
		// No pipe to be had (not Linux, or this user's pipe budget is spent by other processes).
		printf("skip test_relay_pipes_given_back: the bulk stream got no relay pipe\n");
		hw_client_free(c);
		hw_server_free(s);
		return;
	}
	for (int i = 0; i < 24; i++) echo_round(c, sid, 1024, 1024, 400 + (uint32_t)i); // one small read each
	CHECK_EQ(relay_pipes(s, 0, 1000), 0);
	echo_round(c, sid, 8u * 1024 * 1024, 512 * 1024, 301);
	hw_client_free(c);
	hw_server_free(s);

	// Idle. A write timeout of 1 s sweeps every 500 ms.
	s = pipe_server(1);
	c = connect_to(s, 0, NULL, NULL, 0);
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_tcp_echo_port, &sid), 0);
	echo_round(c, sid, 8u * 1024 * 1024, 512 * 1024, 302);
	uint64_t held = relay_pipes(s, 1, 0);
	CHECK_EQ(relay_pipes(s, 0, 3000), 0);
	hw_server_stats st;
	hw_server_stats_get(s, &st);
	CHECK_EQ(st.streams_active, 1); // the stream is still open, only its pipe is gone
	echo_round(c, sid, 8u * 1024 * 1024, 512 * 1024, 303);
	printf("  pipes: %llu held while busy, 0 after idling\n", (unsigned long long)held);
	hw_client_free(c);
	hw_server_free(s);
}

// The server's end of the connection whose client end is `client`: the server runs in this
// process, so it is among this process's descriptors (from 3 on POSIX, from 8192 in the Windows
// layer's table). -1 when none is.
static int server_end_of(int client) {
	struct sockaddr_storage me, peer;
	memset(&me, 0, sizeof(me));
	socklen_t ml = sizeof(me);
	CHECK_EQ(getsockname(client, (struct sockaddr *)&me, &ml), 0);
	for (int fd = 3; fd < 32768; fd++) {
		memset(&peer, 0, sizeof(peer));
		socklen_t pl = sizeof(peer);
		if (fd == client || getpeername(fd, (struct sockaddr *)&peer, &pl) != 0) continue;
		if (pl == ml && memcmp(&peer, &me, ml) == 0) return fd;
	}
	return -1;
}

// client-recv-buffer is applied to an accepted client socket whenever the kernel grants it 4 MiB
// or more, asked of the kernel itself: the server used to read net.core.rmem_max from /proc/sys,
// which the unit's ProcSubset=pid hides, and then applied nothing and said nothing.
static void test_client_recv_buffer(void) {
	int want = 8 * 1024 * 1024;
	int probe = hw_sys_socket(AF_INET, SOCK_STREAM, 0, 0);
	CHECK(probe >= 0, "socket");
	int granted = 0;
	socklen_t gl = sizeof(granted);
	CHECK_EQ(setsockopt(probe, SOL_SOCKET, SO_RCVBUF, &want, sizeof(want)), 0);
	CHECK_EQ(getsockopt(probe, SOL_SOCKET, SO_RCVBUF, &granted, &gl), 0);
	close(probe);
	if (granted < 4 * 1024 * 1024) {
		printf("skip test_client_recv_buffer: the kernel grants %d bytes for 8 MiB, under the floor\n", granted);
		return;
	}
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	strcpy(cfg.host, "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 1;
	cfg.client_recv_buffer = (size_t)want;
	cfg.log_level = HW_LOG_WARN;
	hw_server *s = hw_server_new(&cfg);
	CHECK(s != NULL && hw_server_start(s) == 0, "server: %s", strerror(errno));
	hw_client *c = connect_to(s, 0, NULL, NULL, 0);
	int fd = server_end_of(hw_client_fd(c));
	CHECK(fd >= 0, "the server's end of the connection");
	int got = 0;
	gl = sizeof(got);
	CHECK_EQ(getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &got, &gl), 0);
	CHECK(got == granted, "the accepted socket's receive buffer is %d, the kernel grants %d", got, granted);
	hw_client_free(c);
	hw_server_free(s);
}

// credit_cases.h's way to connect over a WebSocket.
static hw_client *credit_connect(hw_server *s, int v2, uint32_t window, int manual, size_t max_queue) {
	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = hw_server_port(s);
	o.v2 = v2;
	o.credit_window = window;
	o.credit_manual = manual;
	if (max_queue) o.max_queue_bytes = max_queue;
	o.timeout_ms = 5000;
	char err[256];
	hw_client *c = hw_client_connect(&o, err, sizeof(err));
	CHECK(c != NULL, "connect: %s", err);
	return c;
}

// ext_cases.h's server and client over a WebSocket.
static void ext_config(hw_server_config *cfg) {
	hw_server_config_defaults(cfg);
	strcpy(cfg->host, "127.0.0.1");
	cfg->port = 0;
	cfg->workers = 2;
	cfg->allow_direct_ip = 1;
	cfg->allow_loopback = 1;
	cfg->buffer_remaining = 16;
	cfg->stream_queue_max = 32u * 1024 * 1024; // 16 max-size packets fit, so the window stays 16
	cfg->log_level = HW_LOG_WARN;
}

static hw_server *ext_start(const hw_server_config *cfg) {
	hw_server *s = hw_server_new(cfg);
	CHECK(s != NULL, "server: %s", strerror(errno));
	CHECK_EQ(hw_server_start(s), 0);
	return s;
}

static void ext_client_opts(hw_server *s, hw_client_opts *o) {
	hw_client_opts_defaults(o);
	o->host = "127.0.0.1";
	o->port = hw_server_port(s);
	o->v2 = 1;
	o->timeout_ms = 5000;
}

// The receive buffers of this process's UDP sockets connected to the UDP echo: the server's
// streams to it, since the server runs in this process. Returns how many there are.
static int udp_echo_buffers(int out[], int max) {
	int n = 0;
	for (int fd = 3; fd < 32768 && n < max; fd++) {
		struct sockaddr_in peer;
		memset(&peer, 0, sizeof(peer));
		socklen_t pl = sizeof(peer);
		int type = 0;
		socklen_t tl = sizeof(type);
		if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &tl) != 0 || type != SOCK_DGRAM) continue;
		if (getpeername(fd, (struct sockaddr *)&peer, &pl) != 0 || peer.sin_family != AF_INET) continue;
		if (ntohs(peer.sin_port) != g_udp_echo_port) continue;
		int rb = 0;
		socklen_t rl = sizeof(rb);
		// The server's thread may close it meanwhile (a stream of an earlier case going away).
		if (getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rb, &rl) != 0) continue;
		out[n++] = rb;
	}
	return n;
}

static void udp_open_echoed(hw_client *c, uint32_t *sid) {
	CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", g_udp_echo_port, sid), 0);
	CHECK_EQ(hw_client_send(c, *sid, "ping", 4), 0);
	hw_client_event ev;
	CHECK_EQ(wait_event(c, *sid, HW_CEV_DATA, &ev, 5000), 1);
}

// How many of the server's UDP sockets to the echo have the big buffer, and how many the default.
static void udp_buffers_are(int big, int dflt, int granted, int kernel) {
	int rb[16];
	int n = udp_echo_buffers(rb, 16), b = 0, d = 0;
	for (int i = 0; i < n; i++) {
		if (rb[i] == granted) b++;
		if (rb[i] == kernel) d++;
	}
	CHECK(n == big + dflt && b == big && d == dflt, "%d sockets, %d with %d bytes, %d with %d; wanted %d and %d", n, b,
	      granted, d, kernel, big, dflt);
}

// udp-recv-buffer: a UDP stream's socket asks for it, until the connection's UDP streams together
// have asked for udp-recv-buffer-per-conn; the next keeps the kernel's default, and a stream that
// closes gives its share back. The kernel's 208 KiB lost half of a window of 256 datagrams.
static void test_udp_recv_buffer(void) {
	int probe = socket(AF_INET, SOCK_DGRAM, 0);
	CHECK(probe >= 0, "socket");
	int kernel = 0;
	socklen_t kl = sizeof(kernel);
	CHECK_EQ(getsockopt(probe, SOL_SOCKET, SO_RCVBUF, &kernel, &kl), 0);
	int ask = 4 * kernel;
	int granted = (int)hw_sys_recv_buffer(probe, ask);
	close(probe);
	if (granted < ask) {
		printf("skip test_udp_recv_buffer: the kernel grants %d bytes for %d\n", granted, ask);
		return;
	}
	int rb[16];
	for (int i = 0; i < 200 && udp_echo_buffers(rb, 16) != 0; i++) usleep(10000); // earlier cases' streams
	hw_server_config cfg;
	ext_config(&cfg);
	cfg.workers = 1;
	cfg.udp_recv_buffer = (size_t)ask;
	cfg.udp_recv_buffer_per_conn = 2 * (size_t)ask;
	hw_server *s = ext_start(&cfg);
	hw_client *c = connect_to(s, 0, NULL, NULL, 0);
	uint32_t sid[4];
	for (int i = 0; i < 3; i++) udp_open_echoed(c, &sid[i]);
	udp_buffers_are(2, 1, granted, kernel);
	CHECK_EQ(hw_client_close_stream(c, sid[0], HW_CLOSE_VOLUNTARY), 0);
	for (int i = 0; i < 200 && udp_echo_buffers(rb, 16) != 2; i++) usleep(10000);
	udp_open_echoed(c, &sid[3]);
	udp_buffers_are(2, 1, granted, kernel);
	hw_client_free(c);
	hw_server_free(s);
	// The total cap includes every connection, and closing a stream gives its reservation back
	// so another connection can use it. Leave the per-IP budget larger for this case.
	cfg.udp_recv_buffer_per_conn = 4 * (size_t)ask;
	cfg.udp_recv_buffer_total = 2 * (size_t)ask;
	cfg.udp_recv_buffer_per_ip = 4 * (size_t)ask;
	s = ext_start(&cfg);
	c = connect_to(s, 0, NULL, NULL, 0);
	hw_client *other = connect_to(s, 0, NULL, NULL, 0);
	udp_open_echoed(c, &sid[0]);
	udp_open_echoed(c, &sid[1]);
	udp_open_echoed(other, &sid[2]);
	udp_buffers_are(2, 1, granted, kernel);
	CHECK_EQ(hw_client_close_stream(c, sid[0], HW_CLOSE_VOLUNTARY), 0);
	for (int i = 0; i < 200 && udp_echo_buffers(rb, 16) != 2; i++) usleep(10000);
	udp_open_echoed(other, &sid[3]);
	udp_buffers_are(2, 1, granted, kernel);
	hw_client_free(other);
	hw_client_free(c);
	hw_server_free(s);
	// With a larger global budget, one client IP's streams still share their own budget.
	cfg.udp_recv_buffer_total = 4 * (size_t)ask;
	cfg.udp_recv_buffer_per_ip = (size_t)ask;
	s = ext_start(&cfg);
	c = connect_to(s, 0, NULL, NULL, 0);
	other = connect_to(s, 0, NULL, NULL, 0);
	udp_open_echoed(c, &sid[0]);
	udp_open_echoed(other, &sid[1]);
	udp_buffers_are(1, 1, granted, kernel);
	CHECK_EQ(hw_client_close_stream(c, sid[0], HW_CLOSE_VOLUNTARY), 0);
	for (int i = 0; i < 200 && udp_echo_buffers(rb, 16) != 1; i++) usleep(10000);
	udp_open_echoed(other, &sid[2]);
	udp_buffers_are(1, 1, granted, kernel);
	hw_client_free(other);
	hw_client_free(c);
	hw_server_free(s);
	// Off, every stream keeps the kernel's.
	cfg.udp_recv_buffer = 0;
	s = ext_start(&cfg);
	c = connect_to(s, 0, NULL, NULL, 0);
	for (int i = 0; i < 2; i++) udp_open_echoed(c, &sid[i]);
	udp_buffers_are(0, 2, granted, kernel);
	hw_client_free(c);
	hw_server_free(s);
}

int main(void) {
	start_echo_services();
	hw_server_config cfg;
	ext_config(&cfg);
	strcpy(cfg.motd, "welcome to the test server");
	g_server = hw_server_new(&cfg);
	CHECK(g_server != NULL, "server: %s", strerror(errno));
	CHECK_EQ(hw_server_start(g_server), 0);
	CHECK(hw_server_port(g_server) != 0, "ephemeral port");

	RUN(test_v1_tcp_echo_small);
	RUN(test_v1_tcp_echo_large);
	RUN(test_slow_reader_keeps_order);
	RUN(test_large_frames_streamed);
	RUN(test_udp_echo);
	RUN(test_udp_burst);
	RUN(test_udp_oversized_dropped_alone);
	RUN(test_many_streams_interleaved);
	RUN(test_remote_eof_closes_stream);
	RUN(test_close_toward_remote);
	RUN(test_connection_refused);
#if defined(TCP_USER_TIMEOUT) && defined(TCP_KEEPIDLE)
	RUN(test_remote_timeout_after_open);
#else
	printf("skip test_remote_timeout_after_open: no TCP_USER_TIMEOUT here\n");
#endif
	if (hw_sys_has_udp_unreachable()) {
		RUN(test_udp_port_unreachable);
	} else {
		printf("skip test_udp_port_unreachable: this platform does not report a closed UDP port\n");
	}
	RUN(test_hostname_resolution);
	RUN(test_invalid_connect);
	RUN(test_egress_blocked);
	RUN(test_v2_handshake_and_confirm);
	RUN(test_stream_confirm_offered);
	RUN(test_v2_any_subprotocol);
	RUN(test_v2_continue_waits_for_password);
	RUN(test_v2_password_auth);
	RUN(test_plain_http);
	RUN(test_stats_json);
	RUN(test_plain_http_query);
	RUN(test_stream_end_stats);
	RUN(test_webclient_wisp_url);
	RUN(test_connection_counts);
	RUN(test_connections_spread);
	RUN(test_udp_rehome_coalesced);
	RUN(test_udp_no_rehome_after_tcp);
	RUN(test_udp_no_rehome_one_worker);
	RUN(test_udp_rehome_reservation_races);
	RUN(test_udp_rehome_drain_ordering);
	RUN(test_udp_rehome_drain_reservation);
	RUN(test_udp_rehome_shutdown);
	RUN(test_udp_rehome_shutdown_in_flight);
	RUN(test_worker_liveness);
	RUN(test_drain);
	RUN(test_drain_deadline);
	RUN(test_port_not_shared);
	RUN(test_relay_pipes_given_back);
	RUN(test_client_recv_buffer);
	RUN(test_udp_recv_buffer);

	cfg.stream_credit = 0;
	hw_server *off = hw_server_new(&cfg);
	CHECK(off != NULL && hw_server_start(off) == 0, "a server with stream-credit off");
	credit_env credit = {.server = g_server,
	                     .server_off = off,
	                     .echo_port = g_tcp_echo_port,
	                     .udp_echo_port = g_udp_echo_port,
	                     .open_client = credit_connect};
	credit_cases_run(&credit);
	hw_server_free(off);
	ext_env ext = {
	    .config = ext_config, .start = ext_start, .client_opts = ext_client_opts, .echo_port = g_tcp_echo_port};
	ext_cases_run(&ext);

	hw_server_stop(g_server);
	hw_server_free(g_server);
	printf("ok shutdown\n");
	return 0;
}
