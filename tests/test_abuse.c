/*
 * End to end for what a hostile or broken client can do to the server and to its other clients:
 * a client that sends and never reads, a remote that goes away while its stream is paused or held
 * by its credit, one address taking every connection, every connect in progress or the resolver,
 * pages of other origins, bytes in a hostname that are not a hostname's, a download past the
 * bandwidth limit, a duplicate CONNECT, refusals as fast as a client can earn them.
 * A real server on loopback, driven by the client library and, where the library is too well
 * behaved, by a raw socket.
 */
#include "holywisp/client.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/loop.h"
#include "holywisp/net.h"
#include "holywisp/reputation.h"
#include "holywisp/server.h"
#include "holywisp/sys.h"
#include "holywisp/wisp.h"
#include "holywisp/ws.h"

#include "test.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

static uint16_t g_echo_port;
static uint16_t g_blast_port;
static uint16_t g_reset_port;
static uint16_t g_trickle_port;
static uint16_t g_fill_port;

// ---------------------------------------------------------------------------------- services

static void set_blocking(int fd) {
	int fl = fcntl(fd, F_GETFL, 0);
	fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
}

static void sleep_ms(int ms) {
	struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L};
	nanosleep(&ts, NULL);
}

static void *echo_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	uint8_t buf[16384];
	for (;;) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n <= 0) break;
		ssize_t off = 0;
		while (off < n) {
			ssize_t w = write(fd, buf + off, (size_t)(n - off));
			if (w <= 0) break;
			off += w;
		}
		if (off < n) break;
	}
	close(fd);
	return NULL;
}

// Sends for as long as anyone takes it.
static void *blast_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	static const uint8_t chunk[65536];
	for (;;) {
		if (send(fd, chunk, sizeof(chunk), HW_MSG_NOSIGNAL) <= 0) break;
	}
	close(fd);
	return NULL;
}

// Sends a little, and 300 ms in resets the connection: what a remote that crashed looks like. It
// sends what the connection takes in that time, up to RESET_BYTES, and resets on time whatever
// the peer has read. A send that waited for all of it never reset at all where the buffers
// between the two hold less than RESET_BYTES and the server reads no more (a stream held at its
// credit takes 16 KiB): on Windows, two runs in three, test_remote_resets_while_held waited for a
// reset that was never sent. Its own send buffer is small, and the held case's server buffers
// too, so that every kernel is in that position.
#define RESET_BYTES    (256 * 1024)
#define RESET_AFTER_MS 300
static void *reset_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	static const uint8_t chunk[RESET_BYTES];
	int small = 16384;
	setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &small, sizeof(small));
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
	uint64_t deadline = hw_now_ms() + RESET_AFTER_MS;
	size_t sent = 0;
	for (uint64_t now = hw_now_ms(); sent < sizeof(chunk) && now < deadline; now = hw_now_ms()) {
		struct pollfd pfd = {.fd = fd, .events = POLLOUT};
		if (poll(&pfd, 1, (int)(deadline - now)) <= 0) continue;
		ssize_t r = send(fd, chunk + sent, sizeof(chunk) - sent, HW_MSG_NOSIGNAL);
		if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) break;
		if (r > 0) sent += (size_t)r;
	}
	uint64_t now = hw_now_ms();
	if (now < deadline) sleep_ms((int)(deadline - now));
	struct linger lg = {.l_onoff = 1, .l_linger = 0};
	setsockopt(fd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
	close(fd);
	return NULL;
}

// A remote on a real network: a full read to make the stream bulk, then MTU-sized segments that
// a worker splices one at a time, each into a slot of its own, with a 16 KiB write after every
// TRICKLE_SMALL of them so that the stream stays bulk (STREAM_BULK_OFF, STREAM_BULK_MISSES). A
// relay pipe has 16 slots per 64 KiB of its size, so it is out of slots long before it is out of
// the bytes the stream counts. Its last rounds wait unread in the server's socket for
// TRICKLE_HOLD_MS before it closes.
#define TRICKLE_START   (256 * 1024)
#define TRICKLE_SEG     1448
#define TRICKLE_SMALL   12
#define TRICKLE_BIG     (16 * 1024)
#define TRICKLE_ROUNDS  30
#define TRICKLE_BYTES   (TRICKLE_START + TRICKLE_ROUNDS * (TRICKLE_SMALL * TRICKLE_SEG + TRICKLE_BIG))
#define TRICKLE_HOLD_MS 1500
static int send_all(int fd, const uint8_t *p, size_t n) {
	while (n > 0) {
		ssize_t r = send(fd, p, n, HW_MSG_NOSIGNAL);
		if (r <= 0) return -1;
		p += r;
		n -= (size_t)r;
	}
	return 0;
}

static void *trickle_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	static const uint8_t chunk[TRICKLE_START];
	int one = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const void *)&one, sizeof(one));
	if (send_all(fd, chunk, TRICKLE_START) != 0) goto out;
	sleep_ms(50);
	for (int r = 0; r < TRICKLE_ROUNDS; r++) {
		for (int i = 0; i < TRICKLE_SMALL; i++) {
			if (send_all(fd, chunk, TRICKLE_SEG) != 0) goto out;
			sleep_ms(1);
		}
		if (send_all(fd, chunk, TRICKLE_BIG) != 0) goto out;
		sleep_ms(1);
	}
	sleep_ms(TRICKLE_HOLD_MS);
out:
	close(fd);
	return NULL;
}

// Sends FILL_BYTES as fast as they are taken, then closes: what a large download that fills a
// client's socket looks like.
#define FILL_BYTES (8 * 1024 * 1024)
static void *fill_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	static const uint8_t chunk[65536];
	for (size_t sent = 0; sent < FILL_BYTES; sent += sizeof(chunk)) {
		if (send(fd, chunk, sizeof(chunk), HW_MSG_NOSIGNAL) != (ssize_t)sizeof(chunk)) break;
	}
	close(fd);
	return NULL;
}

typedef struct service {
	int lfd;
	void *(*conn)(void *);
} service;

static void *service_main(void *arg) {
	service *svc = arg;
	for (;;) {
		int fd = accept(svc->lfd, NULL, NULL);
		if (fd < 0) continue;
		set_blocking(fd);
		pthread_t th;
		pthread_attr_t attr;
		pthread_attr_init(&attr);
		pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
		pthread_create(&th, &attr, svc->conn, (void *)(intptr_t)fd);
		pthread_attr_destroy(&attr);
	}
	return NULL;
}

static uint16_t start_service(void *(*conn)(void *)) {
	static service services[8];
	static int n;
	uint16_t port = 0;
	service *svc = &services[n++];
	svc->lfd = hw_listen_tcp("127.0.0.1", 0, 0, 64, &port);
	CHECK(svc->lfd >= 0, "listen");
	set_blocking(svc->lfd); // the accept loop waits in accept(2), it does not poll
	svc->conn = conn;
	pthread_t th;
	pthread_create(&th, NULL, service_main, svc);
	pthread_detach(th);
	return port;
}

// ---------------------------------------------------------------------------------- helpers

static void base_config(hw_server_config *cfg) {
	hw_server_config_defaults(cfg);
	snprintf(cfg->host, sizeof(cfg->host), "127.0.0.1");
	cfg->port = 0;
	cfg->workers = 1;
	cfg->allow_direct_ip = 1;
	cfg->allow_loopback = 1;
	cfg->reputation_enabled = 0;
	cfg->flood.enabled = 0;
	cfg->log_level = HW_LOG_ERROR;
}

static hw_server *start(const hw_server_config *cfg) {
	hw_server *s = hw_server_new(cfg);
	CHECK(s != NULL, "server");
	CHECK_EQ(hw_server_start(s), 0);
	return s;
}

static hw_client *connect_plain(hw_server *s) {
	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = hw_server_port(s);
	o.timeout_ms = 5000;
	char err[256];
	hw_client *c = hw_client_connect(&o, err, sizeof(err));
	CHECK(c != NULL, "connect: %s", err);
	return c;
}

// The CLOSE for a stream, skipping what else arrives. 1 with the reason, 0 when none came.
static int wait_close(hw_client *c, uint32_t sid, uint8_t *reason, size_t *data_bytes) {
	hw_client_event ev;
	for (;;) {
		int r = hw_client_poll(c, 5000, &ev);
		if (r <= 0) return 0;
		if (ev.stream_id != sid) continue;
		if (ev.type == HW_CEV_DATA && data_bytes) *data_bytes += ev.len;
		if (ev.type == HW_CEV_CLOSE) {
			*reason = ev.reason;
			return 1;
		}
	}
}

// A WebSocket upgrade over a raw socket, with `extra` header lines (each ending in CRLF) added.
// The response head lands in `head`; the socket is returned whatever the status was.
static int raw_upgrade(hw_server *s, const char *extra, char *head, size_t cap) {
	int fd = hw_connect_tcp("127.0.0.1", hw_server_port(s), 2000);
	CHECK(fd >= 0, "connect");
	char req[6144];
	int n = snprintf(req, sizeof(req),
	                 "GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
	                 "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n%s\r\n",
	                 extra);
	CHECK_EQ(send(fd, req, (size_t)n, HW_MSG_NOSIGNAL), (ssize_t)n);
	size_t got = 0;
	while (got + 1 < cap) {
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		if (poll(&pfd, 1, 5000) <= 0) break;
		ssize_t r = recv(fd, head + got, 1, 0);
		if (r <= 0) break;
		got += (size_t)r;
		if (got >= 4 && memcmp(head + got - 4, "\r\n\r\n", 4) == 0) break;
	}
	head[got] = '\0';
	return fd;
}

// One masked frame from the client side.
static size_t client_frame(uint8_t *out, uint8_t opcode, const uint8_t *payload, size_t len) {
	static const uint8_t mask[4] = {0x11, 0x22, 0x33, 0x44};
	size_t h = hw_ws_write_header(out, 1, opcode, len, mask);
	memcpy(out + h, payload, len);
	hw_ws_mask(out + h, len, mask, 0);
	return h + len;
}

static void raw_send_packet(int fd, const uint8_t *packet, size_t len) {
	uint8_t frame[HW_WS_MAX_HEADER + 512];
	CHECK(len <= 512, "packet fits");
	size_t n = client_frame(frame, HW_WS_BINARY, packet, len);
	CHECK_EQ(send(fd, frame, n, HW_MSG_NOSIGNAL), (ssize_t)n);
}

static int read_all(int fd, uint8_t *buf, size_t n, int timeout_ms) {
	size_t got = 0;
	while (got < n) {
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		if (poll(&pfd, 1, timeout_ms) <= 0) return -1;
		ssize_t r = recv(fd, buf + got, n - got, 0);
		if (r <= 0) return -1;
		got += (size_t)r;
	}
	return 0;
}

// The next Wisp packet the server sends (binary frames under 64 KiB; anything else is skipped).
// The payload length, or -1 when the socket closed or nothing came.
static int raw_read_packet(int fd, uint8_t *out, size_t cap, int timeout_ms) {
	for (;;) {
		uint8_t h[2];
		if (read_all(fd, h, 2, timeout_ms) != 0) return -1;
		size_t len = h[1] & 0x7f;
		if (len == 126) {
			uint8_t ext[2];
			if (read_all(fd, ext, 2, timeout_ms) != 0) return -1;
			len = (size_t)ext[0] << 8 | ext[1];
		} else if (len == 127) {
			return -1;
		}
		if (len > cap) return -1;
		if (read_all(fd, out, len, timeout_ms) != 0) return -1;
		if ((h[0] & 0x0f) == HW_WS_BINARY) return (int)len;
	}
}

static uint64_t active_connections(hw_server *s) {
	hw_server_stats st;
	hw_server_stats_get(s, &st);
	return st.connections_active;
}

// ---------------------------------------------------------------------------------- cases

// A client that sends and never reads. Every ping is owed a pong, so before there was a ceiling
// the server kept a copy of everything such a client sent, for as long as it sent. Now it stops
// listening to the client once the queue for it is twice the high-water mark, and after
// client-write-timeout-s without the client taking a byte, closes it.
static void test_client_that_never_reads(void) {
	hw_server_config cfg;
	base_config(&cfg);
	cfg.ws_write_high_water = 64 * 1024;
	cfg.socket_buffer_size = 64 * 1024;
	cfg.client_write_timeout_s = 1;
	hw_server *s = start(&cfg);
	char head[512];
	int fd = raw_upgrade(s, "", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "status: %.20s", head);
	hw_set_nonblock(fd);

	static uint8_t pings[64 * 1024];
	size_t filled = 0;
	uint8_t payload[125];
	memset(payload, 'p', sizeof(payload));
	while (filled + HW_WS_MAX_HEADER + sizeof(payload) <= sizeof(pings)) {
		filled += client_frame(pings + filled, HW_WS_PING, payload, sizeof(payload));
	}
	const size_t limit = 64u * 1024 * 1024;
	size_t sent = 0, off = 0;
	uint64_t last_progress = hw_now_ms();
	while (sent < limit && hw_now_ms() - last_progress < 700) {
		ssize_t n = send(fd, pings + off, filled - off, HW_MSG_NOSIGNAL);
		if (n > 0) {
			sent += (size_t)n;
			off = (off + (size_t)n) % filled;
			last_progress = hw_now_ms();
			continue;
		}
		if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) break;
		sleep_ms(10);
	}
	CHECK(sent < limit, "the server took %zu bytes from a client that reads nothing", sent);
	CHECK_EQ(active_connections(s), 1);

	// Nothing is read here, so nothing leaves the server's queue: the sweep closes the client.
	uint64_t deadline = hw_now_ms() + 8000;
	while (active_connections(s) != 0 && hw_now_ms() < deadline) sleep_ms(50);
	CHECK_EQ(active_connections(s), 0);
	close(fd);

	// A client that does read is not touched by any of this.
	hw_client *c = connect_plain(s);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid), 0);
	CHECK_EQ(hw_client_send(c, sid, "hello", 5), 0);
	uint8_t buf[8];
	CHECK_EQ(hw_client_read_exact(c, sid, buf, 5, 5000), 5);
	sleep_ms(2500); // idle, but with an empty queue: longer than the timeout and still there
	CHECK_EQ(hw_client_send(c, sid, "again", 5), 0);
	CHECK_EQ(hw_client_read_exact(c, sid, buf, 5, 5000), 5);
	hw_client_free(c);
	hw_server_free(s);
}

// Process CPU time in milliseconds, or -1 where clock() does not measure that (it is wall time on
// Windows): a sleep that costs CPU time means the clock cannot be used for this.
static long cpu_ms(void) {
	return (long)(clock() * 1000 / CLOCKS_PER_SEC);
}

static int cpu_clock_works(void) {
	long before = cpu_ms();
	sleep_ms(120);
	return cpu_ms() - before < 60;
}

// The remote resets its connection while the stream may not read (the client is not taking what
// is queued). The event loop reports a dead socket for as long as it is watched, and nothing the
// paused stream did made it stop: a worker spun at full speed until the client came back, and one
// client could do that to every worker. The stream now leaves the loop until it may read again.
static void test_remote_resets_while_paused(void) {
	hw_server_config cfg;
	base_config(&cfg);
	cfg.ws_write_high_water = 4096;
	cfg.socket_buffer_size = 8192;
	hw_server *s = start(&cfg);
	hw_client *c = connect_plain(s);
	int small = 4096;
	setsockopt(hw_client_fd(c), SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_reset_port, &sid), 0);

	// Not reading: the server's queue for this client passes the mark, the stream pauses, and
	// 300 ms in the remote resets.
	int measure = cpu_clock_works();
	sleep_ms(500);
	long before = cpu_ms();
	sleep_ms(600);
	long spent = cpu_ms() - before;
	if (measure) CHECK(spent < 300, "the server used %ld ms of CPU in 600 ms of waiting", spent);

	// Reading again: the stream comes back, finds its remote gone, and says so.
	uint8_t reason = 0;
	size_t got = 0;
	CHECK(wait_close(c, sid, &reason, &got), "the stream was closed once the client read again");
	CHECK(got <= RESET_BYTES, "%zu bytes", got);
	// And the connection is as good as before.
	uint32_t sid2;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid2), 0);
	CHECK_EQ(hw_client_send(c, sid2, "hello", 5), 0);
	uint8_t buf[8];
	CHECK_EQ(hw_client_read_exact(c, sid2, buf, 5, 5000), 5);
	hw_client_free(c);
	hw_server_free(s);
}

// A bulk stream whose remote sends MTU-sized segments, to a client that has stopped reading. The
// stream refills its relay pipe while payloads are still owed from it (3e0c84a), and a pipe runs
// out of slots, one per fragment, long before it runs out of the bytes the stream counts: a
// 1 MiB pipe was full at about 460 KiB. The splice into it then failed with EAGAIN, the stream
// took that for an empty socket and stayed armed, and the socket, still readable, woke the worker
// for another futile splice at once. A production box made 14 million splice calls a second,
// 99.98% of them EAGAIN. The stream now parks on a full pipe as it does on a counted one.
static void test_relay_pipe_out_of_slots(void) {
	hw_server_config cfg;
	base_config(&cfg);
	cfg.ws_write_high_water = 64 * 1024 * 1024; // the stream is never paused: only the pipe stops it
	hw_server *s = start(&cfg);
	hw_client *c = connect_plain(s);
	int small = 16384;
	setsockopt(hw_client_fd(c), SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
	// A download fills the client's socket first, so the trickle's payloads stay owed in its pipe.
	uint32_t fill, sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_fill_port, &fill), 0);
	sleep_ms(300);
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_trickle_port, &sid), 0);

	// The rounds end about 400 ms in; the last ones wait in the server's socket from then on.
	int measure = cpu_clock_works();
	sleep_ms(700);
	long before = cpu_ms();
	sleep_ms(600);
	long spent = cpu_ms() - before;
	if (measure) CHECK(spent < 300, "the server used %ld ms of CPU in 600 ms of waiting", spent);

	// Reading again: every byte arrives, and the stream ends with its remote.
	uint8_t reason = 0;
	size_t got = 0;
	CHECK(wait_close(c, sid, &reason, &got), "the stream ended");
	CHECK_EQ(reason, HW_CLOSE_VOLUNTARY);
	CHECK(got == TRICKLE_BYTES, "%zu bytes of %d", got, TRICKLE_BYTES);
	hw_client_free(c);
	hw_server_free(s);
}

static void unwatched_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
	*(int *)ud = 1;
}

// Whether this platform's loop reports a reset to an fd that is watched for nothing. epoll does
// (loop_backend.h); select and kqueue tell only a reader, so there a stream that may not read
// finds its remote's reset when it next reads.
static int loop_reports_unwatched_reset(void) {
	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0, "listen");
	int peer = hw_connect_tcp("127.0.0.1", port, 2000);
	CHECK(peer >= 0, "connect");
	struct pollfd pfd = {.fd = lfd, .events = POLLIN};
	CHECK_EQ(poll(&pfd, 1, 2000), 1);
	int fd = accept(lfd, NULL, NULL);
	CHECK(fd >= 0, "accept");
	close(lfd);
	hw_loop *loop = hw_loop_new();
	int reported = 0;
	CHECK_EQ(hw_loop_add_fd(loop, fd, HW_EV_READ, unwatched_cb, &reported), 0);
	CHECK_EQ(hw_loop_mod_fd(loop, fd, 0), 0);
	CHECK_EQ(send(peer, "x", 1, HW_MSG_NOSIGNAL), 1);
	struct linger lg = {.l_onoff = 1, .l_linger = 0};
	setsockopt(peer, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
	close(peer);
	uint64_t deadline = hw_now_ms() + 300;
	while (!reported && hw_now_ms() < deadline) hw_loop_run_once(loop, 50);
	hw_loop_del_fd(loop, fd);
	close(fd);
	hw_loop_free(loop);
	return reported;
}

// The same remote, but the stream is held by its own credit: the client has not granted it more
// than its window and may never do so. Where the loop reports the reset to a socket nobody reads,
// it must not spin the worker, and since no grant may ever come to let the stream find it, the
// stream ends at once, 0x03, with what the kernel still held for it lost (as a reset socket's is
// natively). Where it does not, the stream finds the reset with the next grant, and says 0x03.
static void test_remote_resets_while_held(void) {
	hw_server_config cfg;
	base_config(&cfg);
	cfg.socket_buffer_size = 16384; // with reset_conn's own, far less than RESET_BYTES fits (Windows)
	hw_server *s = start(&cfg);
	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = hw_server_port(s);
	o.timeout_ms = 5000;
	o.v2 = 1;
	o.credit_window = HW_WISP_CREDIT_MIN;
	o.credit_manual = 1; // nothing is ever granted
	char err[256];
	hw_client *c = hw_client_connect(&o, err, sizeof(err));
	CHECK(c != NULL, "connect: %s", err);
	CHECK_EQ(hw_client_credit_window(c), HW_WISP_CREDIT_MIN);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_reset_port, &sid), 0);

	// The window arrives at once; 300 ms in the remote resets.
	int measure = cpu_clock_works();
	sleep_ms(500);
	long before = cpu_ms();
	sleep_ms(600);
	long spent = cpu_ms() - before;
	if (measure) CHECK(spent < 300, "the server used %ld ms of CPU in 600 ms of waiting", spent);

	uint8_t reason = 0;
	size_t got = 0;
	if (loop_reports_unwatched_reset()) {
		CHECK(wait_close(c, sid, &reason, &got), "the stream was closed without a grant");
		CHECK_EQ(got, HW_WISP_CREDIT_MIN);
	} else {
		hw_client_event ev;
		while (hw_client_poll(c, 300, &ev) == 1) {
			CHECK(ev.stream_id != sid || ev.type == HW_CEV_DATA, "a held stream's close with no reset reported");
			if (ev.stream_id == sid) got += ev.len;
		}
		CHECK_EQ(got, HW_WISP_CREDIT_MIN);
		CHECK_EQ(hw_client_credit(c, sid, HW_WISP_CREDIT_MIN + 1), 0);
		CHECK(wait_close(c, sid, &reason, &got), "the stream was closed once granted");
		CHECK(got <= HW_WISP_CREDIT_MIN + 1, "%zu bytes", got);
	}
	CHECK_EQ(reason, HW_CLOSE_NETWORK_ERROR);
	uint32_t sid2;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid2), 0);
	CHECK_EQ(hw_client_credit(c, sid2, 1u << 20), 0);
	CHECK_EQ(hw_client_send(c, sid2, "hello", 5), 0);
	uint8_t buf[8];
	CHECK_EQ(hw_client_read_exact(c, sid2, buf, 5, 5000), 5);
	hw_client_free(c);
	hw_server_free(s);
}

// allow-origin: a browser says which page opened the socket. Pages that are not listed are
// refused; a client that sends no Origin is not a browser and is let through.
static void test_origin_allowlist(void) {
	hw_server_config cfg;
	base_config(&cfg);
	snprintf(cfg.allow_origins[0], sizeof(cfg.allow_origins[0]), "https://app.example");
	snprintf(cfg.allow_origins[1], sizeof(cfg.allow_origins[1]), "http://localhost:8080");
	cfg.allow_origin_count = 2;
	hw_server *s = start(&cfg);
	char head[512];
	static const struct {
		const char *header;
		const char *status;
	} cases[] = {
	    {"", "HTTP/1.1 101"},
	    {"Origin: https://app.example\r\n", "HTTP/1.1 101"},
	    {"Origin: HTTPS://APP.EXAMPLE\r\n", "HTTP/1.1 101"},
	    {"Origin: http://localhost:8080\r\n", "HTTP/1.1 101"},
	    {"Origin: https://evil.example\r\n", "HTTP/1.1 403"},
	    {"Origin: https://app.example.evil.example\r\n", "HTTP/1.1 403"},
	    {"Origin: http://app.example\r\n", "HTTP/1.1 403"},
	    {"Origin: null\r\n", "HTTP/1.1 403"},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		int fd = raw_upgrade(s, cases[i].header, head, sizeof(head));
		CHECK(strncmp(head, cases[i].status, 12) == 0, "%s -> %.20s", cases[i].header, head);
		close(fd);
	}
	hw_server_free(s);

	// With no list, any page may connect.
	base_config(&cfg);
	s = start(&cfg);
	int fd = raw_upgrade(s, "Origin: https://evil.example\r\n", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "status: %.20s", head);
	close(fd);
	hw_server_free(s);
}

// Who the client is, when a proxy says so. The per-IP connection window (one per address here) is
// what shows which address the server settled on.
static void test_forwarded_address(void) {
	hw_server_config cfg;
	base_config(&cfg);
	cfg.parse_real_ip = 1;
	CHECK_EQ(hw_cidr_parse("127.0.0.1", &cfg.trusted_proxies[0]), 0);
	cfg.trusted_proxy_count = 1;
	cfg.connections_limit_per_ip = 1;
	cfg.connection_window_s = 60;
	hw_server *s = start(&cfg);
	char head[512];
	int a = raw_upgrade(s, "X-Forwarded-For: 203.0.113.1\r\n", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "first address: %.20s", head);
	int b = raw_upgrade(s, "X-Forwarded-For: 203.0.113.1\r\n", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 429", 12) == 0, "same address again: %.20s", head);
	int c = raw_upgrade(s, "X-Forwarded-For: 203.0.113.2\r\n", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "another address: %.20s", head);
	// The header on a line of its own counts like the same list: the right-most entry is the one
	// the proxy wrote, and a client that sends its own line first does not get to pick.
	int d = raw_upgrade(s, "X-Forwarded-For: 198.51.100.7\r\nX-Forwarded-For: 203.0.113.1\r\n", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 429", 12) == 0, "two lines: %.20s", head);

	// A list too long to keep whole has lost its end, which is the part the proxy wrote. Reading
	// what is left would take the client's word for its address: the request is refused.
	char extra[4400] = "X-Forwarded-For: ";
	size_t n = strlen(extra);
	size_t cut_target = sizeof(((hw_http_header *)0)->value) + 64;
	while (n < cut_target) n += (size_t)snprintf(extra + n, sizeof(extra) - n, "198.51.100.9, ");
	snprintf(extra + n, sizeof(extra) - n, "203.0.113.3\r\n");
	int e = raw_upgrade(s, extra, head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 400", 12) == 0, "cut list: %.20s", head);
	close(a);
	close(b);
	close(c);
	close(d);
	close(e);
	hw_server_free(s);

	// With a secret, the proxy's address is not enough: without it the headers say nothing and
	// the client is the peer.
	snprintf(cfg.trusted_proxy_secret, sizeof(cfg.trusted_proxy_secret), "s3cret-of-this-start");
	s = start(&cfg);
	a = raw_upgrade(s, "X-Forwarded-For: 203.0.113.1\r\n", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "no secret, the peer: %.20s", head);
	b = raw_upgrade(s, "X-Forwarded-For: 203.0.113.2\r\n", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 429", 12) == 0, "no secret, the peer again: %.20s", head);
	c = raw_upgrade(s, "X-Forwarded-For: 203.0.113.2\r\nX-HolyWisp-Proxy-Secret: wrong\r\n", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 429", 12) == 0, "wrong secret: %.20s", head);
	d = raw_upgrade(s, "X-Forwarded-For: 203.0.113.2\r\nX-HolyWisp-Proxy-Secret: s3cret-of-this-start\r\n", head,
	                sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "with the secret: %.20s", head);
	close(a);
	close(b);
	close(c);
	close(d);
	hw_server_free(s);
}

// One address may hold max-concurrent-connections-per-ip connections and no more, whatever is
// left of the server-wide cap; a slot comes back when a connection closes.
static void test_connections_per_ip(void) {
	hw_server_config cfg;
	base_config(&cfg);
	cfg.flood.enabled = 1;
	cfg.flood.max_concurrent_connections = 100;
	cfg.flood.max_concurrent_connections_per_ip = 2;
	hw_server *s = start(&cfg);
	hw_client *a = connect_plain(s);
	hw_client *b = connect_plain(s);
	char head[512];
	int fd = raw_upgrade(s, "", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 429", 12) == 0, "status: %.20s", head);
	CHECK(strstr(head, "\r\nRetry-After: ") != NULL, "head: %s", head);
	close(fd);
	hw_client_free(a);
	uint64_t deadline = hw_now_ms() + 5000;
	while (active_connections(s) > 1 && hw_now_ms() < deadline) sleep_ms(10);
	hw_client *c = connect_plain(s);
	hw_client_free(b);
	hw_client_free(c);
	hw_server_free(s);
}

// A TCP port whose connects never finish: a listener that never accepts, with its accept queue
// filled from here. Returns 0 where the kernel refuses instead of dropping, or never fills the
// queue (the case is skipped, and says so). The backlog is 1, a queue of two on Linux and macOS,
// and not 0: macOS takes 0 for its maximum (somaxconn, 128), which the 65 connections here never
// filled.
#define BLACKHOLE_FDS 66
static uint16_t start_blackhole(int fds[BLACKHOLE_FDS]) {
	for (int i = 0; i < BLACKHOLE_FDS; i++) fds[i] = -1;
	uint16_t port = 0;
	fds[0] = hw_listen_tcp("127.0.0.1", 0, 0, 1, &port);
	CHECK(fds[0] >= 0, "listen");
	struct sockaddr_in sin = {.sin_family = AF_INET, .sin_port = htons(port)};
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	for (int i = 1; i < BLACKHOLE_FDS; i++) {
		fds[i] = hw_socket_nb(AF_INET, SOCK_STREAM, 0);
		CHECK(fds[i] >= 0, "socket");
		if (connect(fds[i], (struct sockaddr *)&sin, sizeof(sin)) != 0 && errno != EINPROGRESS) return 0;
		struct pollfd pfd = {.fd = fds[i], .events = POLLOUT};
		int err = 0;
		socklen_t el = sizeof(err);
		if (poll(&pfd, 1, 300) <= 0) return port; // hangs: the queue is full
		if (getsockopt(fds[i], SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) return 0;
	}
	return 0;
}

// The connects in progress are a server-wide pool, and one client with slow destinations could
// hold all of it: nobody else could open a TCP stream, and each of them was counted a violation
// for trying. A client address now has a share of its own, and running into the server-wide cap
// is nobody's violation.
static void test_in_flight_syns_per_ip(void) {
	int hole[BLACKHOLE_FDS];
	uint16_t port = start_blackhole(hole);
	if (port != 0) {
		hw_server_config cfg;
		base_config(&cfg);
		cfg.connect_timeout_ms = 3000;
		cfg.flood.enabled = 1;
		cfg.flood.syn_signature_enabled = 0;
		cfg.flood.max_in_flight_syns_per_ip = 2;
		cfg.flood.ws_close_after_violations = 0;
		hw_server *s = start(&cfg);
		hw_client *c = connect_plain(s);
		uint32_t held[2], third;
		CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", port, &held[0]), 0);
		CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", port, &held[1]), 0);
		CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &third), 0);
		uint8_t reason = 0;
		CHECK(wait_close(c, third, &reason, NULL), "the third connect was answered");
		CHECK_EQ(reason, HW_CLOSE_THROTTLED);
		hw_server_stats st;
		hw_server_stats_get(s, &st);
		CHECK_EQ(st.throttled_syns, 1);
		// A connect that ends gives its slot back.
		CHECK_EQ(hw_client_close_stream(c, held[0], HW_CLOSE_VOLUNTARY), 0);
		uint32_t sid;
		uint8_t buf[8];
		uint64_t deadline = hw_now_ms() + 5000;
		int echoed = 0;
		while (!echoed && hw_now_ms() < deadline) {
			CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid), 0);
			CHECK_EQ(hw_client_send(c, sid, "hello", 5), 0);
			echoed = hw_client_read_exact(c, sid, buf, 5, 500) == 5;
		}
		CHECK(echoed, "a stream opens once a slot is free");
		hw_client_free(c);
		hw_server_free(s);
	} else {
		printf(
		    "skip test_in_flight_syns_per_ip: this kernel refuses, or never fills the queue, where a black hole is wanted\n");
	}
	for (int i = 0; i < BLACKHOLE_FDS; i++) {
		if (hole[i] >= 0) close(hole[i]);
	}
}

// A DNS server on loopback that answers every A question with 127.0.0.1 and every AAAA question
// with nothing, except that it never answers a name under .slow.test: what a resolver looks like
// to names whose authority does not answer, which anyone can make up by the thousand.
typedef struct slow_dns {
	int fd;
	uint16_t port;
	atomic_int stop;
	pthread_t thread;
} slow_dns;

static void *slow_dns_main(void *arg) {
	slow_dns *d = arg;
	while (!atomic_load(&d->stop)) {
		struct pollfd pfd = {.fd = d->fd, .events = POLLIN};
		if (poll(&pfd, 1, 20) <= 0) continue;
		uint8_t q[512];
		struct sockaddr_storage from;
		socklen_t fl = sizeof(from);
		ssize_t n = recvfrom(d->fd, q, sizeof(q), 0, (struct sockaddr *)&from, &fl);
		if (n < 17) continue;
		char name[256];
		size_t o = 12, k = 0;
		while (o < (size_t)n && q[o] != 0 && k + q[o] + 2 < sizeof(name)) {
			if (k) name[k++] = '.';
			memcpy(name + k, q + o + 1, q[o]);
			k += q[o];
			o += (size_t)q[o] + 1;
		}
		name[k] = '\0';
		size_t qend = o + 5;
		if (qend > (size_t)n) continue;
		static const char slow[] = ".slow.test";
		if (k >= sizeof(slow) - 1 && strcmp(name + k - (sizeof(slow) - 1), slow) == 0) continue;
		uint8_t resp[600];
		memcpy(resp, q, qend);
		resp[2] = 0x81;
		resp[3] = 0x80;
		memset(resp + 6, 0, 6);
		size_t rlen = qend;
		if (q[o + 2] == 1) {
			static const uint8_t a[16] = {0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 127, 0, 0, 1};
			resp[7] = 1;
			memcpy(resp + rlen, a, sizeof(a));
			rlen += sizeof(a);
		}
		sendto(d->fd, resp, rlen, 0, (struct sockaddr *)&from, fl);
	}
	return NULL;
}

static void slow_dns_start(slow_dns *d) {
	memset(d, 0, sizeof(*d));
	d->fd = hw_sys_socket(AF_INET, SOCK_DGRAM, 0, 0);
	CHECK(d->fd >= 0, "dns socket");
	struct sockaddr_in sin = {.sin_family = AF_INET};
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK_EQ(bind(d->fd, (struct sockaddr *)&sin, sizeof(sin)), 0);
	socklen_t sl = sizeof(sin);
	CHECK_EQ(getsockname(d->fd, (struct sockaddr *)&sin, &sl), 0);
	d->port = ntohs(sin.sin_port);
	CHECK_EQ(pthread_create(&d->thread, NULL, slow_dns_main, d), 0);
}

static void slow_dns_stop(slow_dns *d) {
	atomic_store(&d->stop, 1);
	pthread_join(d->thread, NULL);
	close(d->fd);
}

// The resolver's threads and its queue are everyone's. One client asking for thousands of names
// that never resolve used to fill the queue (every other client's lookup then failed at once,
// 0x42) or, below that, to stand in front of everyone else's lookups for a timeout each. A
// client address now has a share of the resolver of its own, past which its CONNECT is closed
// 0x49 and counted against it, and the threads go to the addresses in turn.
static void test_lookups_per_ip(void) {
	enum {
		FLOOD = HW_RESOLVER_QUEUE_MAX + 104
	};
	slow_dns dns;
	slow_dns_start(&dns);
	hw_server_config cfg;
	base_config(&cfg);
	snprintf(cfg.dns_servers[0], sizeof(cfg.dns_servers[0]), "127.0.0.1:%u", dns.port);
	cfg.dns_server_count = 1;
	cfg.resolver_threads = 2;
	cfg.dns_timeout_ms = 2000;
	cfg.connect_timeout_ms = 5000;
	cfg.max_pending_lookups_per_ip = 8;
	cfg.max_streams_per_conn = 0;
	cfg.flood.ws_close_after_violations = 0; // keep the flood coming
	cfg.reputation_enabled = 1;
	cfg.reputation.store_path[0] = '\0';
	CHECK_EQ(hw_cidr_parse("127.0.0.1", &cfg.trusted_proxies[0]), 0);
	cfg.trusted_proxy_count = 1;
	hw_server *s = start(&cfg);

	// The flood comes from 203.0.113.9 (through the trusted proxy), the victim from 127.0.0.1.
	char head[512];
	int fd = raw_upgrade(s, "X-Forwarded-For: 203.0.113.9\r\n", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "status: %.20s", head);
	for (uint32_t i = 1; i <= FLOOD; i++) {
		char name[48];
		int len = snprintf(name, sizeof(name), "s%u.slow.test", i);
		uint8_t out[80];
		size_t n = hw_wisp_build_connect(out, sizeof(out), i, HW_STREAM_TCP, 80, name, (size_t)len);
		raw_send_packet(fd, out, n);
	}
	// The flood has been read once a CONNECT sent after it is answered.
	hw_server_stats st;
	uint64_t deadline = hw_now_ms() + 5000;
	do {
		sleep_ms(10);
		hw_server_stats_get(s, &st);
	} while (st.streams_total < FLOOD && hw_now_ms() < deadline);
	CHECK_EQ(st.streams_total, FLOOD);

	hw_client *c = connect_plain(s);
	uint64_t t0 = hw_now_ms();
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "echo.test", g_echo_port, &sid), 0);
	CHECK_EQ(hw_client_send(c, sid, "hello", 5), 0);
	uint8_t buf[8];
	int got = hw_client_read_exact(c, sid, buf, 5, 4000);
	uint64_t took = hw_now_ms() - t0;
	uint8_t reason = 0;
	if (got != 5 && wait_close(c, sid, &reason, NULL)) {
		CHECK(0, "the other client's stream was closed 0x%02x after %llu ms", reason, (unsigned long long)took);
	}
	CHECK(got == 5, "the other client's stream did not echo");
	CHECK(took < 1000, "the other client waited %llu ms for its lookup", (unsigned long long)took);

	hw_server_stats_get(s, &st);
	CHECK(st.throttled_lookups >= FLOOD - 200, "only %llu lookups refused", (unsigned long long)st.throttled_lookups);
	CHECK(hw_reputation_source_score(hw_server_reputation(s), "203.0.113.9") > 0, "the flood is held against it");
	CHECK_EQ(hw_reputation_source_score(hw_server_reputation(s), "127.0.0.1"), 0);
	hw_client_free(c);
	close(fd);
	hw_server_free(s);
	slow_dns_stop(&dns);
}

// Opening more concurrent streams than the per-connection cap is a browser bursting its
// subresources (a Cloudflare challenge fans out dozens of XHRs at once), not an attack: each
// stream past the cap is refused with THROTTLED, but the connection stays up and the client keeps
// its standing. Counted as a violation, a page that burst past the cap used to lose the whole
// multiplexor (every in-flight stream) the moment the burst passed ws-close-after-violations, and
// then had its reconnect refused as its reputation went to STRICT.
static void test_stream_cap_is_not_a_violation(void) {
	int hole[BLACKHOLE_FDS];
	uint16_t port = start_blackhole(hole);
	if (port != 0) {
		hw_server_config cfg;
		base_config(&cfg);
		cfg.connect_timeout_ms = 10000; // the cap-filling connects outlast the test
		cfg.max_streams_per_conn = 4;
		// Low enough that one page's burst past the cap would trip it, if the cap counted.
		cfg.flood.ws_close_after_violations = 2;
		hw_server *s = start(&cfg);
		hw_client *c = connect_plain(s);
		// Fill the cap with connects that never finish, so every later one is over the cap.
		uint32_t held[4];
		for (int i = 0; i < 4; i++) {
			CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", port, &held[i]), 0);
		}
		// Several more than ws-close-after-violations: each is refused, none closes the connection.
		for (int i = 0; i < 6; i++) {
			uint32_t over;
			CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &over), 0);
			uint8_t reason = 0;
			CHECK(wait_close(c, over, &reason, NULL), "the over-cap stream was answered");
			CHECK_EQ(reason, HW_CLOSE_THROTTLED);
		}
		hw_server_stats st;
		hw_server_stats_get(s, &st);
		CHECK(st.throttled_source >= 6, "over-cap streams counted as throttled");
		CHECK_EQ(st.ws_closed_violations, 0);
		// The connection is still up: free a slot and a fresh stream serves.
		CHECK_EQ(hw_client_close_stream(c, held[0], HW_CLOSE_VOLUNTARY), 0);
		uint32_t sid;
		uint8_t buf[8];
		uint64_t deadline = hw_now_ms() + 5000;
		int echoed = 0;
		while (!echoed && hw_now_ms() < deadline) {
			CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid), 0);
			CHECK_EQ(hw_client_send(c, sid, "hello", 5), 0);
			echoed = hw_client_read_exact(c, sid, buf, 5, 500) == 5;
		}
		CHECK(echoed, "the connection survived the burst and still serves");
		hw_client_free(c);
		hw_server_free(s);
	} else {
		printf(
		    "skip test_stream_cap_is_not_a_violation: this kernel refuses, or never fills the queue, where a black hole is wanted\n");
	}
	for (int i = 0; i < BLACKHOLE_FDS; i++) {
		if (hole[i] >= 0) close(hole[i]);
	}
}

// bandwidth-limit-kbps counts both directions. A download used to be free: the pause stopped only
// the client's own reads, and bytes that arrived during it were not charged.
static void test_bandwidth_limits_downloads(void) {
	hw_server_config cfg;
	base_config(&cfg);
	cfg.bandwidth_limit_kbps = 800; // 100 kB/s, with one second of burst
	hw_server *s = start(&cfg);
	hw_client *c = connect_plain(s);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_blast_port, &sid), 0);
	size_t got = 0;
	uint64_t end = hw_now_ms() + 1500;
	while (hw_now_ms() < end) {
		hw_client_event ev;
		int r = hw_client_poll(c, 100, &ev);
		CHECK(r >= 0, "connection alive");
		if (r == 1 && ev.type == HW_CEV_DATA) got += ev.len;
		CHECK(r != 1 || ev.type != HW_CEV_CLOSE, "the stream was paused, not closed");
	}
	// The burst, 1.5 s at the rate, and what one pass over the remote can read before the charge
	// for it lands: a few megabytes at the very most. Unlimited, loopback moves hundreds.
	CHECK(got > 0, "something arrived");
	CHECK(got < 8u * 1024 * 1024, "%zu bytes in 1.5 s under a 100 kB/s limit", got);
	hw_client_free(c);
	hw_server_free(s);
}

// Frames that arrived in one recv with a pause that began among them (here the bandwidth limit)
// are still handled: resuming reads processes only after a recv, and a931df9's frame fast path
// stopped at the pause, so the rest waited for the client to send more. A client waiting for the
// echo and the pong those frames earn never would. 64 DATA packets and a ping, sent in one write.
static void test_pause_keeps_buffered_frames(void) {
	enum {
		PKTS = 64,
		PSZ = 8192
	};
	hw_server_config cfg;
	base_config(&cfg);
	cfg.bandwidth_limit_kbps = 2000; // 250 kB/s, one second of burst: the pause starts mid-batch
	hw_server *s = start(&cfg);
	char head[512];
	int fd = raw_upgrade(s, "", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "status: %.20s", head);
	static uint8_t in[512 * 1024], pkt[HW_WISP_HEADER_LEN + PSZ];
	uint8_t out[300];
	CHECK(raw_read_packet(fd, in, sizeof(in), 5000) > 0, "the opening CONTINUE");
	size_t n = hw_wisp_build_connect(out, sizeof(out), 1, HW_STREAM_TCP, g_echo_port, "127.0.0.1", 9);
	raw_send_packet(fd, out, n);
	size_t fsz = HW_WS_MAX_HEADER + sizeof(pkt);
	uint8_t *burst = malloc(PKTS * fsz + 64);
	CHECK(burst != NULL, "oom");
	size_t blen = 0;
	hw_wisp_write_header(pkt, HW_WISP_DATA, 1);
	memset(pkt + HW_WISP_HEADER_LEN, 'x', PSZ);
	for (int i = 0; i < PKTS; i++) blen += client_frame(burst + blen, HW_WS_BINARY, pkt, sizeof(pkt));
	blen += client_frame(burst + blen, HW_WS_PING, (const uint8_t *)"p", 1);
	set_blocking(fd);
	CHECK_EQ(send(fd, burst, blen, HW_MSG_NOSIGNAL), (ssize_t)blen);
	free(burst);
	size_t echoed = 0;
	int pong = 0;
	uint64_t deadline = hw_now_ms() + 15000;
	while ((echoed < (size_t)PKTS * PSZ || !pong) && hw_now_ms() < deadline) {
		uint8_t h[2];
		if (read_all(fd, h, 2, 3000) != 0) break;
		size_t len = h[1] & 0x7f;
		if (len == 126) {
			uint8_t ext[2];
			if (read_all(fd, ext, 2, 3000) != 0) break;
			len = (size_t)ext[0] << 8 | ext[1];
		} else if (len == 127) {
			uint8_t ext[8];
			if (read_all(fd, ext, 8, 3000) != 0) break;
			len = 0;
			for (int i = 0; i < 8; i++) len = len << 8 | ext[i];
		}
		if (len > sizeof(in) || read_all(fd, in, len, 3000) != 0) break;
		if ((h[0] & 0x0f) == HW_WS_PONG) pong = 1;
		if ((h[0] & 0x0f) == HW_WS_BINARY && len > HW_WISP_HEADER_LEN && in[0] == HW_WISP_DATA) {
			echoed += len - HW_WISP_HEADER_LEN;
		}
	}
	CHECK_EQ(echoed, (size_t)PKTS * PSZ);
	CHECK(pong, "no pong for the ping behind the paused frames");
	close(fd);
	hw_server_free(s);
}

// What the queue-budget case's uploaders and sink readers share.
#define BUDGET_CONNS  4
#define BUDGET_PKT    (64 * 1024)
#define BUDGET_PKTS   256 // 16 MiB per connection, 64 MiB in all
#define BUDGET_SHARE  (8u * 1024 * 1024)
#define BUDGET_LAYERS (BUDGET_CONNS * 1024u * 1024 + 4u * 1024 * 1024) // uncounted chunks, kernels
static struct {
	hw_client *c;
	uint32_t sid;
	int sink;
	_Atomic int sent; // packets hw_client_send took
	size_t drained;
} g_up[BUDGET_CONNS];

static void *budget_upload(void *arg) {
	int i = (int)(intptr_t)arg;
	static const uint8_t pkt[BUDGET_PKT];
	for (int k = 0; k < BUDGET_PKTS; k++) {
		if (hw_client_send(g_up[i].c, g_up[i].sid, pkt, sizeof(pkt)) != 0) return NULL;
		atomic_fetch_add(&g_up[i].sent, 1);
	}
	return NULL;
}

static void *budget_drain(void *arg) {
	int i = (int)(intptr_t)arg;
	static uint8_t buf[BUDGET_CONNS][65536];
	while (g_up[i].drained < (size_t)BUDGET_PKTS * BUDGET_PKT) {
		ssize_t n = recv(g_up[i].sink, buf[i], sizeof(buf[i]), 0);
		if (n <= 0) break;
		g_up[i].drained += (size_t)n;
	}
	return NULL;
}

// Queues were bounded per stream and per connection only, and one address may hold thousands of
// connections: each uploading inside its window into a remote that reads nothing, or downloading
// to a client that reads nothing, made the server hold that many times a connection's queue.
// server-queue-max-per-ip bounds what one address has queued across its connections, in both
// directions, by pausing them, never by closing anything; and a connection of the same address
// that queues little goes on meanwhile.
static void test_queue_budget_per_ip(void) {
	hw_server_config cfg;
	base_config(&cfg);
	cfg.server_queue_max = 0;
	cfg.server_queue_max_per_ip = BUDGET_SHARE;
	cfg.max_message_size = BUDGET_PKT + HW_WISP_HEADER_LEN;
	cfg.buffer_remaining = BUDGET_PKTS; // one window is the whole upload: nothing waits on a CONTINUE
	cfg.stream_queue_max = 64u * 1024 * 1024;
	cfg.conn_queue_max = 64u * 1024 * 1024;
	cfg.upload_window = 64u * 1024 * 1024;
	cfg.socket_buffer_size = 64 * 1024; // the kernels hold little, so what the server took it holds
	hw_server *s = start(&cfg);

	// Uploads into remotes that read nothing.
	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 16, &port);
	CHECK(lfd >= 0, "sink listen");
	int small = 64 * 1024;
	setsockopt(lfd, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
	pthread_t up[BUDGET_CONNS];
	for (int i = 0; i < BUDGET_CONNS; i++) {
		g_up[i].c = connect_plain(s);
		CHECK_EQ(hw_client_buffer_size(g_up[i].c), BUDGET_PKTS);
		setsockopt(hw_client_fd(g_up[i].c), SOL_SOCKET, SO_SNDBUF, &small, sizeof(small));
		CHECK_EQ(hw_client_open(g_up[i].c, HW_STREAM_TCP, "127.0.0.1", port, &g_up[i].sid), 0);
		struct pollfd pfd = {.fd = lfd, .events = POLLIN};
		CHECK_EQ(poll(&pfd, 1, 5000), 1);
		g_up[i].sink = accept(lfd, NULL, NULL);
		CHECK(g_up[i].sink >= 0, "accept");
		set_blocking(g_up[i].sink);
		atomic_store(&g_up[i].sent, 0);
		g_up[i].drained = 0;
		CHECK_EQ(pthread_create(&up[i], NULL, budget_upload, (void *)(intptr_t)i), 0);
	}
	// Wait for the uploads to stop moving.
	hw_server_stats st;
	uint64_t last = 0, still = hw_now_ms();
	while (hw_now_ms() - still < 700) {
		sleep_ms(50);
		hw_server_stats_get(s, &st);
		if (st.bytes_in != last) still = hw_now_ms();
		last = st.bytes_in;
	}
	CHECK(st.bytes_in < BUDGET_SHARE + BUDGET_LAYERS, "the server took %llu bytes of uploads nobody reads",
	      (unsigned long long)st.bytes_in);
	CHECK(st.queue_budget_pauses >= 1, "a connection paused for the budget");
	CHECK(st.queue_budget_held <= BUDGET_SHARE, "%llu bytes held", (unsigned long long)st.queue_budget_held);
	CHECK_EQ(active_connections(s), BUDGET_CONNS);

	// Another connection of the same address that queues little is not held up by it.
	hw_client *e = connect_plain(s);
	uint32_t esid;
	CHECK_EQ(hw_client_open(e, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &esid), 0);
	CHECK_EQ(hw_client_send(e, esid, "hello", 5), 0);
	uint8_t buf[8];
	CHECK_EQ(hw_client_read_exact(e, esid, buf, 5, 5000), 5);

	// The remotes read: every byte arrives, and nothing was closed.
	pthread_t dr[BUDGET_CONNS];
	for (int i = 0; i < BUDGET_CONNS; i++) {
		CHECK_EQ(pthread_create(&dr[i], NULL, budget_drain, (void *)(intptr_t)i), 0);
	}
	for (int i = 0; i < BUDGET_CONNS; i++) {
		pthread_join(dr[i], NULL);
		pthread_join(up[i], NULL);
		CHECK_EQ(atomic_load(&g_up[i].sent), BUDGET_PKTS);
		CHECK_EQ(g_up[i].drained, (size_t)BUDGET_PKTS * BUDGET_PKT);
	}
	CHECK_EQ(active_connections(s), BUDGET_CONNS + 1);
	uint64_t deadline = hw_now_ms() + 5000;
	do {
		hw_server_stats_get(s, &st);
	} while (st.queue_budget_held != 0 && hw_now_ms() < deadline && (sleep_ms(10), 1));
	CHECK_EQ(st.queue_budget_held, 0);

	// Downloads to clients that read nothing: each would queue up to twice ws-write-high-water.
	uint64_t out_before = st.bytes_out;
	hw_client *down[BUDGET_CONNS];
	for (int i = 0; i < BUDGET_CONNS; i++) {
		down[i] = connect_plain(s);
		setsockopt(hw_client_fd(down[i]), SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
		uint32_t sid;
		CHECK_EQ(hw_client_open(down[i], HW_STREAM_TCP, "127.0.0.1", g_blast_port, &sid), 0);
	}
	last = 0;
	still = hw_now_ms();
	while (hw_now_ms() - still < 700) {
		sleep_ms(50);
		hw_server_stats_get(s, &st);
		if (st.bytes_out != last) still = hw_now_ms();
		last = st.bytes_out;
	}
	CHECK(st.bytes_out - out_before < BUDGET_SHARE + BUDGET_LAYERS,
	      "the server queued %llu bytes for clients that read nothing",
	      (unsigned long long)(st.bytes_out - out_before));
	CHECK_EQ(hw_client_send(e, esid, "again", 5), 0);
	CHECK_EQ(hw_client_read_exact(e, esid, buf, 5, 5000), 5);
	CHECK_EQ(active_connections(s), 2 * BUDGET_CONNS + 1);

	for (int i = 0; i < BUDGET_CONNS; i++) {
		hw_client_free(down[i]);
		hw_client_free(g_up[i].c);
		close(g_up[i].sink);
	}
	hw_client_free(e);
	close(lfd);
	hw_server_free(s);
}

// What a connection that was sent `req` answers first, or "" when it says nothing for a second.
static void raw_request(int fd, const char *req, int bytewise, char *out, size_t cap) {
	size_t n = strlen(req);
	for (size_t off = 0; off < n;) {
		size_t chunk = bytewise ? 1 : n - off;
		ssize_t r = send(fd, req + off, chunk, HW_MSG_NOSIGNAL);
		if (r <= 0) break;
		off += (size_t)r;
		if (bytewise) sleep_ms(1);
	}
	size_t got = 0;
	while (got + 1 < cap) {
		struct pollfd pfd = {.fd = fd, .events = POLLIN};
		if (poll(&pfd, 1, 1000) <= 0) break;
		ssize_t r = recv(fd, out + got, cap - 1 - got, 0);
		if (r <= 0) break;
		got += (size_t)r;
		out[got] = '\0';
		if (strstr(out, "\r\n\r\n")) break;
	}
	out[got] = '\0';
}

static int open_idle(hw_server *s) {
	int fd = hw_connect_tcp("127.0.0.1", hw_server_port(s), 2000);
	CHECK(fd >= 0, "connect");
	set_blocking(fd);
	return fd;
}

// A connection that never finishes its HTTP head was counted by nothing: it held a descriptor and
// a 64 KiB read buffer until the handshake timeout, and one address could open them until accept
// ran out of descriptors for everyone. Now one address holds max-handshakes-per-ip of them at a
// time, counted from accept; the next is told 429 and closed, a slot comes back as soon as a head
// is in, and a trusted proxy, whose address every client behind it shares, is not counted.
static void test_handshakes_per_ip(void) {
	enum {
		CAP = 4
	};
	hw_server_config cfg;
	base_config(&cfg);
	cfg.flood.enabled = 1;
	cfg.flood.max_handshakes_per_ip = CAP;
	hw_server *s = start(&cfg);
	int idle[CAP];
	for (int i = 0; i < CAP; i++) idle[i] = open_idle(s);
	uint64_t deadline = hw_now_ms() + 5000;
	while (active_connections(s) < CAP && hw_now_ms() < deadline) sleep_ms(10);
	CHECK_EQ(active_connections(s), CAP);

	char out[512];
	int extra = open_idle(s);
	// The 429 is the server's answer to the accept itself, and the connection is closed behind it.
	// Read it before sending anything: a request written to the closed socket draws a reset, which
	// Winsock (and at times Linux) lets discard the answer before it is read.
	raw_request(extra, "", 0, out, sizeof(out));
	CHECK(strncmp(out, "HTTP/1.1 429", 12) == 0, "over the cap: '%.20s'", out);
	close(extra);

	// A head that arrives a byte at a time is still found (the scan resumes), and frees its slot.
	raw_request(idle[0], "GET /health HTTP/1.1\r\nHost: x\r\n\r\n", 1, out, sizeof(out));
	CHECK(strncmp(out, "HTTP/1.1 200", 12) == 0, "bytewise head: '%.20s'", out);
	extra = open_idle(s);
	raw_request(extra, "GET /health HTTP/1.1\r\nHost: x\r\n\r\n", 0, out, sizeof(out));
	CHECK(strncmp(out, "HTTP/1.1 200", 12) == 0, "a slot came back: '%.20s'", out);
	close(extra);
	for (int i = 0; i < CAP; i++) close(idle[i]);
	hw_server_free(s);

	// From a trusted proxy nothing is counted.
	CHECK_EQ(hw_cidr_parse("127.0.0.1", &cfg.trusted_proxies[0]), 0);
	cfg.trusted_proxy_count = 1;
	s = start(&cfg);
	int many[2 * CAP];
	for (int i = 0; i < 2 * CAP; i++) many[i] = open_idle(s);
	extra = open_idle(s);
	raw_request(extra, "GET /health HTTP/1.1\r\nHost: x\r\n\r\n", 0, out, sizeof(out));
	CHECK(strncmp(out, "HTTP/1.1 200", 12) == 0, "behind a trusted proxy: '%.20s'", out);
	close(extra);
	for (int i = 0; i < 2 * CAP; i++) close(many[i]);
	hw_server_free(s);
}

// idle-timeout-s closes a client that has no streams and has said nothing for that long, and
// leaves one with a stream alone however quiet it is.
static void test_idle_timeout(void) {
	hw_server_config cfg;
	base_config(&cfg);
	cfg.idle_timeout_s = 1;
	cfg.client_write_timeout_s = 0;
	hw_server *s = start(&cfg);
	hw_client *idle = connect_plain(s);
	hw_client *busy = connect_plain(s);
	uint32_t sid;
	CHECK_EQ(hw_client_open(busy, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid), 0);
	hw_client_event ev;
	int r = 0;
	uint64_t deadline = hw_now_ms() + 6000;
	while (r >= 0 && hw_now_ms() < deadline) r = hw_client_poll(idle, 500, &ev);
	CHECK(r < 0, "the idle client was closed");
	CHECK_EQ(hw_client_send(busy, sid, "hello", 5), 0);
	uint8_t buf[8];
	CHECK_EQ(hw_client_read_exact(busy, sid, buf, 5, 5000), 5);
	hw_client_free(idle);
	hw_client_free(busy);
	hw_server_free(s);
}

// A destination is made of the bytes hostnames and address literals are made of. Anything else is
// 0x41 before it is looked up, logged, or put into an upstream proxy's request line.
static void test_host_bytes(void) {
	hw_server_config cfg;
	base_config(&cfg);
	hw_server *s = start(&cfg);
	hw_client *c = connect_plain(s);
	static const char *const bad[] = {
	    "exa mple.com",
	    "example.com\r\nX-Injected: 1",
	    "example.com\t",
	    "exa/mple.com",
	    "user@example.com",
	    "ex\x7f"
	    "ample.com",
	    "ex\xc3\xa4"
	    "mple.com",
	    "example.com?x",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		uint32_t sid;
		uint8_t reason = 0;
		CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, bad[i], 80, &sid), 0);
		CHECK(wait_close(c, sid, &reason, NULL), "closed: %s", bad[i]);
		CHECK(reason == HW_CLOSE_INVALID_INFO, "%s: reason 0x%02x", bad[i], reason);
	}
	// What a name may hold still goes through.
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid), 0);
	CHECK_EQ(hw_client_send(c, sid, "hello", 5), 0);
	uint8_t buf[8];
	CHECK_EQ(hw_client_read_exact(c, sid, buf, 5, 5000), 5);
	hw_client_free(c);
	hw_server_free(s);
}

// Two things a well-behaved client never sends. A terminal stream asked of a server that has no
// Twisp is refused and costs the client nothing (it used to cost 40 points of reputation, which a
// page could spend for its visitors). A CONNECT for a stream id that is already open closes that
// stream: the CLOSE it earns names the id, and the server must agree with what it just said.
static void test_raw_connects(void) {
	hw_server_config cfg;
	base_config(&cfg);
	cfg.reputation_enabled = 1;
	cfg.reputation.store_path[0] = '\0';
	hw_server *s = start(&cfg);
	char head[512];
	int fd = raw_upgrade(s, "", head, sizeof(head));
	CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "status: %.20s", head);
	uint8_t in[256], out[300];
	hw_wisp_packet p;
	CHECK(raw_read_packet(fd, in, sizeof(in), 5000) > 0, "the opening CONTINUE");

	size_t n = hw_wisp_build_connect(out, sizeof(out), 7, HW_STREAM_TERM, 1, "sh", 2);
	raw_send_packet(fd, out, n);
	int len = raw_read_packet(fd, in, sizeof(in), 5000);
	CHECK(len > 0 && hw_wisp_parse(in, (size_t)len, &p) == 0, "an answer");
	CHECK(p.type == HW_WISP_CLOSE && p.stream_id == 7 && p.payload[0] == HW_CLOSE_BLOCKED, "the terminal was refused");
	CHECK_EQ(hw_reputation_source_score(hw_server_reputation(s), "127.0.0.1"), 0);

	n = hw_wisp_build_connect(out, sizeof(out), 9, HW_STREAM_TCP, g_echo_port, "127.0.0.1", 9);
	raw_send_packet(fd, out, n);
	hw_server_stats st;
	uint64_t deadline = hw_now_ms() + 5000;
	do {
		sleep_ms(10);
		hw_server_stats_get(s, &st);
	} while (st.streams_active != 1 && hw_now_ms() < deadline);
	CHECK_EQ(st.streams_active, 1);
	raw_send_packet(fd, out, n); // the same id again
	len = raw_read_packet(fd, in, sizeof(in), 5000);
	CHECK(len > 0 && hw_wisp_parse(in, (size_t)len, &p) == 0, "an answer");
	CHECK(p.type == HW_WISP_CLOSE && p.stream_id == 9 && p.payload[0] == HW_CLOSE_INVALID_INFO,
	      "the duplicate was refused");
	hw_server_stats_get(s, &st);
	CHECK_EQ(st.streams_active, 0);
	close(fd);
	hw_server_free(s);
}

// Passwords: an empty one is not accepted into a config, and with hashed passwords in use a name
// that does not exist is turned away like a wrong password (after the same work, off the loop).
static void test_passwords(void) {
	hw_server_config cfg;
	base_config(&cfg);
	CHECK(hw_server_config_add_user(&cfg, "alice", "") != 0, "an empty password was accepted");
	CHECK_EQ(cfg.password_user_count, 0);
	if (!hw_sys_has_crypt("$6$holywispsalt$")) return;
	char hash[128];
	CHECK_EQ(hw_sys_crypt("hunter2", "$6$holywispsalt$", hash, sizeof(hash)), 0);
	CHECK_EQ(hw_server_config_add_user(&cfg, "alice", hash), 0);
	CHECK_EQ(hw_server_config_add_user(&cfg, "bob", "plain"), 0);
	cfg.password_required = 1;
	hw_server *s = start(&cfg);
	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = hw_server_port(s);
	o.v2 = 1;
	o.timeout_ms = 5000;
	char err[256];
	const struct {
		const char *user;
		const char *pass;
		int ok;
	} cases[] = {
	    {"alice", "hunter2", 1}, {"alice", "hunter3", 0}, {"alice", "", 0}, {"mallory", "hunter2", 0},
	    {"bob", "plain", 1},     {"bob", "plain2", 0},    {"bob", hash, 0}, {"alice", hash, 0},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		o.user = cases[i].user;
		o.pass = cases[i].pass;
		hw_client *c = hw_client_connect(&o, err, sizeof(err));
		CHECK((c != NULL) == cases[i].ok, "%s / %s", cases[i].user, cases[i].pass);
		if (c) hw_client_free(c);
	}
	// A client that leaves while its password is being hashed is not a problem for anyone.
	for (int i = 0; i < 20; i++) {
		char head[512];
		int fd = raw_upgrade(s, "Sec-WebSocket-Protocol: wisp-v2\r\n", head, sizeof(head));
		CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "status: %.20s", head);
		uint8_t info[128];
		size_t n = hw_wisp_build_info(info, HW_WISP_MAJOR, 0);
		// The user name's length, the name, and the password is the rest.
		static const uint8_t meta[13] = {5, 'a', 'l', 'i', 'c', 'e', 'h', 'u', 'n', 't', 'e', 'r', '3'};
		n += hw_wisp_build_extension(info + n, sizeof(info) - n, HW_EXT_PASSWORD, meta, sizeof(meta));
		raw_send_packet(fd, info, n);
		close(fd);
	}
	o.user = "alice";
	o.pass = "hunter2";
	hw_client *c = hw_client_connect(&o, err, sizeof(err));
	CHECK(c != NULL, "still serving: %s", err);
	hw_client_free(c);
	hw_server_free(s);
}

static size_t count_lines_with(const char *text, const char *needle) {
	size_t n = 0;
	for (const char *p = strstr(text, needle); p; p = strstr(p + 1, needle)) n++;
	return n;
}

// A client that sends CONNECTs the server refuses, as fast as it can. Each refusal is a log line,
// and the server used to write every one: a client's CONNECT rate became journald's write rate. A
// statement a client can reach now writes at most HW_LOG_BURST lines a second and says how many it
// did not. The CONNECTs are refused for a direct IP, which costs the client no reputation and no
// violation, so nothing else stops it first.
static void test_refusals_do_not_flood_the_log(void) {
	enum {
		REFUSED = 300
	};
	hw_server_config cfg;
	base_config(&cfg);
	cfg.allow_direct_ip = 0;
	cfg.log_level = HW_LOG_INFO;
	char path[512];
	hw_test_tmp(path, sizeof(path), "hw-abuse-log");
	int fd = mkstemp(path);
	CHECK(fd >= 0, "tmp");
	fflush(stderr);
	int saved = dup(STDERR_FILENO);
	CHECK(saved >= 0 && dup2(fd, STDERR_FILENO) >= 0, "stderr to a file");
	hw_server *s = start(&cfg);
	hw_client *c = connect_plain(s);
	uint64_t t0 = hw_now_ms();
	for (int i = 0; i < REFUSED; i++) {
		uint32_t sid;
		CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid), 0);
	}
	int closed = 0;
	hw_client_event ev;
	while (closed < REFUSED && hw_client_poll(c, 5000, &ev) > 0) {
		if (ev.type == HW_CEV_CLOSE && ev.reason == HW_CLOSE_BLOCKED) closed++;
	}
	uint64_t took = hw_now_ms() - t0;
	// A later refusal is written, behind the count of the ones that were not.
	sleep_ms(1100);
	uint32_t sid;
	uint8_t reason = 0;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid), 0);
	CHECK(wait_close(c, sid, &reason, NULL) && reason == HW_CLOSE_BLOCKED, "refused: 0x%02x", reason);
	hw_client_free(c);
	hw_server_free(s);
	hw_log_set_level(HW_LOG_ERROR);
	CHECK(dup2(saved, STDERR_FILENO) >= 0, "restore stderr");
	close(saved);
	close(fd);
	CHECK_EQ(closed, REFUSED);

	static char log[256 * 1024];
	FILE *f = fopen(path, "rb");
	CHECK(f != NULL, "reopen");
	size_t n = fread(log, 1, sizeof(log) - 1, f);
	fclose(f);
	unlink(path);
	log[n] = '\0';
	size_t written = count_lines_with(log, "blocked direct IP");
	// Each second the burst spanned (and the one after it) may write a budget's worth.
	size_t bound = (size_t)(took / 1000 + 2) * (HW_LOG_BURST + 1) + 1;
	CHECK(written >= HW_LOG_BURST && written <= bound, "%zu refusals written of %d in %llu ms (at most %zu)", written,
	      REFUSED + 1, (unsigned long long)took, bound);
	CHECK(count_lines_with(log, "lines like the next were not written") >= 1, "the held-back count is written");
}

static void *urg_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	static uint8_t bulk[256 * 1024];
	memset(bulk, 'A', sizeof(bulk));
	for (int k = 0; k < 2; k++) {
		size_t off = 0;
		while (off < sizeof(bulk)) {
			ssize_t n = send(fd, bulk + off, sizeof(bulk) - off, HW_MSG_NOSIGNAL);
			if (n <= 0) {
				close(fd);
				return NULL;
			}
			off += (size_t)n;
		}
	}
	sleep_ms(100);
	char oob = '!';
	(void)send(fd, &oob, 1, MSG_OOB | HW_MSG_NOSIGNAL);
	uint8_t tail[4096];
	memset(tail, 'B', sizeof(tail));
	size_t off = 0;
	while (off < sizeof(tail)) {
		ssize_t n = send(fd, tail + off, sizeof(tail) - off, HW_MSG_NOSIGNAL);
		if (n <= 0) break;
		off += (size_t)n;
	}
	sleep_ms(400);
	close(fd);
	return NULL;
}

// R2: TCP urgent data (MSG_OOB) on a bulk stream makes tcp_splice_read return EAGAIN on a
// readable socket until recv() steps over the urgent byte. Without the fallback, epoll wakes the
// worker in a tight loop and the trailing bytes never arrive.
static void test_urgent_data_on_bulk_stream(void) {
	uint16_t port = start_service(urg_conn);
	hw_server_config cfg;
	base_config(&cfg);
	hw_server *s = start(&cfg);
	hw_client *c = connect_plain(s);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", port, &sid), 0);
	size_t got_a = 0;
	size_t got_b = 0;
	uint64_t deadline = hw_now_ms() + 5000;
	while (got_b < 4096 && hw_now_ms() < deadline) {
		hw_client_event ev;
		int r = hw_client_poll(c, 200, &ev);
		CHECK(r >= 0, "connection alive");
		if (r == 1 && ev.type == HW_CEV_DATA) {
			for (size_t i = 0; i < ev.len; i++) {
				if (ev.data[i] == 'A') {
					got_a++;
				} else if (ev.data[i] == 'B') {
					got_b++;
				}
			}
		}
		if (r == 1 && ev.type == HW_CEV_CLOSE) break;
	}
	CHECK_EQ(got_a, (size_t)512 * 1024);
	CHECK_EQ(got_b, (size_t)4096);
	hw_client_free(c);
	hw_server_free(s);
}

int main(void) {
	g_echo_port = start_service(echo_conn);
	g_blast_port = start_service(blast_conn);
	g_reset_port = start_service(reset_conn);
	g_trickle_port = start_service(trickle_conn);
	g_fill_port = start_service(fill_conn);

	RUN(test_client_that_never_reads);
	RUN(test_remote_resets_while_paused);
	RUN(test_remote_resets_while_held);
	RUN(test_relay_pipe_out_of_slots);
	RUN(test_urgent_data_on_bulk_stream);
	RUN(test_origin_allowlist);
	RUN(test_forwarded_address);
	RUN(test_connections_per_ip);
	RUN(test_in_flight_syns_per_ip);
	RUN(test_lookups_per_ip);
	RUN(test_stream_cap_is_not_a_violation);
	RUN(test_bandwidth_limits_downloads);
	RUN(test_pause_keeps_buffered_frames);
	RUN(test_queue_budget_per_ip);
	RUN(test_handshakes_per_ip);
	RUN(test_idle_timeout);
	RUN(test_host_bytes);
	RUN(test_raw_connects);
	RUN(test_passwords);
	RUN(test_refusals_do_not_flood_the_log);
	printf("ok all abuse cases\n");
	return 0;
}
