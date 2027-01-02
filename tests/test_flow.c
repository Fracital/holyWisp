/*
 * End to end for the data path under pressure, the four classes of bug the wispurr relay needed
 * patches for in production: DATA that arrives while a CONNECT is still in flight, egress DATA
 * frames that must fit the negotiated message size, a client that reads slower than its remotes
 * send (connection-level backpressure, never a close), and a client that spends its whole CONTINUE
 * window into a remote that does not drain (the window must be sized so this never trips the
 * 0x49 backstop). A real server, real helper services, the real client library.
 */
#include "holywisp/client.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/net.h"
#include "holywisp/server.h"
#include "holywisp/sys.h"
#include "holywisp/wisp.h"
#include "holywisp/ws.h"

#include "server/internal.h"
#include "test.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

static uint16_t g_echo_port;
static uint16_t g_blast_port;
static uint16_t g_big_port;
static uint16_t g_flood_port;

#define BLAST_BYTES  (2u * 1024 * 1024)
#define BLAST_SEED   77u
#define BLAST_SNDBUF (64 * 1024)

static _Atomic int g_blast_done; // blast connections that wrote every byte

// ---------------------------------------------------------------------------------- helpers

static void fill_pattern(uint8_t *buf, size_t n, uint32_t seed) {
	uint32_t x = seed * 2654435761u + 1;
	for (size_t i = 0; i < n; i++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		buf[i] = (uint8_t)x;
	}
}

static int write_full(int fd, const uint8_t *buf, size_t n) {
	size_t off = 0;
	while (off < n) {
		ssize_t w = write(fd, buf + off, n - off);
		if (w <= 0) return -1;
		off += (size_t)w;
	}
	return 0;
}

// Whether a socket from accept(2) has its listener's O_NONBLOCK depends on the kernel (Linux: no;
// the BSDs and Windows: yes). A sink the test reads with read_full has to block either way.
static void set_blocking(int fd) {
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) & ~O_NONBLOCK);
}

static int read_full(int fd, uint8_t *buf, size_t n) {
	size_t got = 0;
	while (got < n) {
		ssize_t r = read(fd, buf + got, n - got);
		if (r <= 0) return -1;
		got += (size_t)r;
	}
	return 0;
}

static void spawn_detached(void *(*fn)(void *), int fd) {
	pthread_t th;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_create(&th, &attr, fn, (void *)(intptr_t)fd);
	pthread_attr_destroy(&attr);
}

static void *accept_loop(int lfd, void *(*handler)(void *)) {
	for (;;) {
		int fd = accept(lfd, NULL, NULL);
		if (fd < 0) {
			if (errno == EINTR) continue;
			return NULL;
		}
		spawn_detached(handler, fd);
	}
}

// TCP echo service.
static void *echo_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	uint8_t buf[16384];
	for (;;) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n <= 0 || write_full(fd, buf, (size_t)n) != 0) break;
	}
	close(fd);
	return NULL;
}

static void *echo_main(void *arg) {
	return accept_loop((int)(intptr_t)arg, echo_conn);
}

// Blast service: a fast origin. Writes BLAST_BYTES of a fixed pattern as quickly as the peer takes
// them, then closes. The send buffer is pinned small so the kernel cannot absorb the whole payload
// on the origin's behalf: when the relay stops reading, the origin's write(2) has to block.
static void *blast_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	int sz = BLAST_SNDBUF;
	setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
	uint8_t *data = malloc(BLAST_BYTES);
	fill_pattern(data, BLAST_BYTES, BLAST_SEED);
	if (write_full(fd, data, BLAST_BYTES) == 0) atomic_fetch_add(&g_blast_done, 1);
	free(data);
	close(fd);
	return NULL;
}

static void *blast_main(void *arg) {
	return accept_loop((int)(intptr_t)arg, blast_conn);
}

// Big service: once the peer says go (one byte), a download larger than the kernels between it and
// a client can hold, in small unbuffered writes; then it waits for the peer to go. With the relay's
// receive buffer small too, its reads of it are small and the relay copies it into the queue (a
// stream that splices queues one frame at a time: it parks until its pipe has drained).
#define BIG_BYTES  (6u * 1024 * 1024)
#define BIG_SNDBUF (8 * 1024)
static void *big_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	int sz = BIG_SNDBUF, on = 1;
	setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, sizeof(sz));
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
	static const uint8_t chunk[BIG_SNDBUF];
	uint8_t go;
	if (read(fd, &go, 1) != 1) {
		close(fd);
		return NULL;
	}
	for (size_t sent = 0; sent < BIG_BYTES; sent += sizeof(chunk)) {
		if (write_full(fd, chunk, sizeof(chunk)) != 0) break;
	}
	uint8_t buf[256];
	while (read(fd, buf, sizeof(buf)) > 0) {
	}
	close(fd);
	return NULL;
}

static void *big_main(void *arg) {
	return accept_loop((int)(intptr_t)arg, big_conn);
}

// Flood service: FLOOD_BYTES of a pattern as fast as the peer takes them, in large writes with the
// kernel's own buffers, so the relay reads it in full chunks and splices it; then it closes.
#define FLOOD_BYTES (24u * 1024 * 1024)
#define FLOOD_SEED  91u
static void *flood_conn(void *arg) {
	int fd = (int)(intptr_t)arg;
	uint8_t *data = malloc(FLOOD_BYTES);
	if (data) {
		fill_pattern(data, FLOOD_BYTES, FLOOD_SEED);
		(void)write_full(fd, data, FLOOD_BYTES);
		free(data);
	}
	close(fd);
	return NULL;
}

static void *flood_main(void *arg) {
	return accept_loop((int)(intptr_t)arg, flood_conn);
}

static void start_service(void *(*fn)(void *), uint16_t *port) {
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 64, port);
	CHECK(lfd >= 0, "listen: %s", strerror(errno));
	fcntl(lfd, F_SETFL, fcntl(lfd, F_GETFL, 0) & ~O_NONBLOCK); // the helpers block in accept(2)
	pthread_t th;
	pthread_create(&th, NULL, fn, (void *)(intptr_t)lfd);
	pthread_detach(th);
}

static void base_config(hw_server_config *cfg) {
	hw_server_config_defaults(cfg);
	snprintf(cfg->host, sizeof(cfg->host), "127.0.0.1");
	cfg->port = 0;
	cfg->workers = 1;
	cfg->allow_direct_ip = 1;
	cfg->allow_loopback = 1;
	cfg->buffer_remaining = 64;
	cfg->max_message_size = 64 * 1024 + HW_WISP_HEADER_LEN; // keeps the 64-packet window uncapped
	cfg->reputation_enabled = 0;
	cfg->log_level = HW_LOG_ERROR;
}

static hw_server *start_server(const hw_server_config *cfg) {
	hw_server *s = hw_server_new(cfg);
	CHECK(s != NULL, "server: %s", strerror(errno));
	CHECK_EQ(hw_server_start(s), 0);
	return s;
}

static hw_client *connect_plain(hw_server *s, size_t max_message) {
	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = hw_server_port(s);
	o.timeout_ms = 5000;
	o.max_message = max_message;
	char err[256];
	hw_client *c = hw_client_connect(&o, err, sizeof(err));
	CHECK(c != NULL, "connect: %s", err);
	return c;
}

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

static int echo_once(hw_client *c, uint32_t sid, const char *msg) {
	if (hw_client_send(c, sid, msg, strlen(msg)) != 0) return 0;
	uint8_t buf[64];
	long long n = hw_client_read_exact(c, sid, buf, strlen(msg), 5000);
	return n == (long)strlen(msg) && memcmp(buf, msg, strlen(msg)) == 0;
}

// ---------------------------------------------------------------------------------- cases

// wispurr 0001: DATA sent right behind the CONNECT, before the remote has accepted, is queued and
// written in order once the socket is up. The client sends CONNECT and the whole burst in one go,
// so the server sees the DATA while the connect is still in flight.
static void test_data_before_connect_completes(void) {
	hw_server_config cfg;
	base_config(&cfg);
	hw_server *s = start_server(&cfg);
	hw_client *c = connect_plain(s, 0);
	enum {
		N = 48
	};
	uint8_t *data = malloc(N * 4096);
	fill_pattern(data, N * 4096, 3);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid), 0);
	size_t total = 0;
	for (int i = 0; i < N; i++) {
		size_t len = 1 + (size_t)(i * 97) % 4000; // uneven packet sizes so a reorder shows
		CHECK_EQ(hw_client_send(c, sid, data + total, len), 0);
		total += len;
	}
	uint8_t *back = malloc(total);
	CHECK_EQ(hw_client_read_exact(c, sid, back, total, 5000), (long)total);
	CHECK(memcmp(data, back, total) == 0, "burst behind CONNECT intact and in order");
	free(data);
	free(back);
	hw_client_free(c);
	hw_server_free(s);
}

// wispurr 0002: a 64 KiB read from the remote must not become one 64 KiB DATA frame when the
// negotiated message size is smaller. The client is told the same limit and fails the socket on
// an oversize frame, exactly as a strict peer would.
static void test_egress_frames_within_max_message(void) {
	enum {
		LIMIT = 16 * 1024 + HW_WISP_HEADER_LEN,
		CHUNK = 8 * 1024,
		N = 32
	};
	hw_server_config cfg;
	base_config(&cfg);
	cfg.max_message_size = LIMIT;
	hw_server *s = start_server(&cfg);
	hw_client *c = connect_plain(s, LIMIT);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid), 0);
	uint8_t *data = malloc((size_t)N * CHUNK);
	fill_pattern(data, (size_t)N * CHUNK, 11);
	for (int i = 0; i < N; i++) CHECK_EQ(hw_client_send(c, sid, data + (size_t)i * CHUNK, CHUNK), 0);
	uint8_t *back = malloc((size_t)N * CHUNK);
	long long got = hw_client_read_exact(c, sid, back, (size_t)N * CHUNK, 5000);
	CHECK(got == (long)N * CHUNK, "echo of %d bytes through %d-byte frames: got %lld", N * CHUNK, LIMIT, got);
	CHECK(memcmp(data, back, (size_t)N * CHUNK) == 0, "split frames reassemble in order");
	free(data);
	free(back);
	hw_client_free(c);
	hw_server_free(s);
}

// Toward the client a DATA packet carries at most HW_FRAME_MAX of payload (HW_FRAME_BUSY_MAX from a
// worker that is nearly saturated, worker_frame_cap), however large max-message-size is: a client
// holds a whole WebSocket message before it can use any of it, and megabyte ones made its buffer
// outgrow its cache. The client is told the larger cap as its limit and fails the socket on
// anything past it. It reads nothing at first, so the origin's bytes pile up in the server's
// socket and one splice could take far more than the cap.
static void test_egress_frames_capped(void) {
	enum {
		CAP = HW_FRAME_BUSY_MAX
	};
	hw_server_config def;
	hw_server_config_defaults(&def);
	hw_server_config cfg;
	base_config(&cfg);
	cfg.max_message_size = def.max_message_size;
	CHECK(cfg.max_message_size > CAP + HW_WISP_HEADER_LEN, "the default allows frames past the cap");
	hw_server *s = start_server(&cfg);
	hw_client *c = connect_plain(s, CAP + HW_WISP_HEADER_LEN);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_blast_port, &sid), 0);
	usleep(300 * 1000);
	uint8_t *want = malloc(BLAST_BYTES);
	uint8_t *back = malloc(BLAST_BYTES);
	fill_pattern(want, BLAST_BYTES, BLAST_SEED);
	long long got = hw_client_read_exact(c, sid, back, BLAST_BYTES, 10000);
	CHECK(got == (long long)BLAST_BYTES, "%u bytes in frames of at most %d: got %lld", BLAST_BYTES, CAP, got);
	CHECK(memcmp(want, back, BLAST_BYTES) == 0, "capped frames reassemble in order");
	free(want);
	free(back);
	hw_client_free(c);
	hw_server_free(s);
}

// A bulk stream refills its relay pipe while the frames it queued earlier are still owed from it,
// so a client that reads nothing leaves several payloads in one pipe. The origin then finishes
// and closes, and the stream closes with them queued: every byte still arrives, in order, and the
// pipe is freed with the last payload taken from it, not the first.
static void test_pipe_payloads_after_close(void) {
	hw_server_config cfg;
	base_config(&cfg);
	hw_server *s = start_server(&cfg);
	hw_client *c = connect_plain(s, 0);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_blast_port, &sid), 0);
	usleep(500 * 1000); // the origin's bytes pile up in the server: its queue, its pipe, its socket
	uint8_t *want = malloc(BLAST_BYTES);
	uint8_t *back = malloc(BLAST_BYTES);
	fill_pattern(want, BLAST_BYTES, BLAST_SEED);
	long long got = hw_client_read_exact(c, sid, back, BLAST_BYTES, 10000);
	CHECK(got == (long long)BLAST_BYTES, "%u bytes after the origin closed: got %lld", BLAST_BYTES, got);
	CHECK(memcmp(want, back, BLAST_BYTES) == 0, "payloads queued in one pipe arrive in order");
	hw_server_stats st;
	for (int i = 0; i < 300; i++) {
		hw_server_stats_get(s, &st);
		if (st.relay_pipes == 0) break;
		usleep(10000);
	}
	CHECK_EQ(st.relay_pipes, 0); // freed once the queue had taken all of it
	free(want);
	free(back);
	hw_client_free(c);
	hw_server_free(s);
}

// wispurr 0003: four fast origins into a client that does not read. The server's queue toward the
// client passes the high-water mark, every stream stops reading its origin (the origins' writes
// block), nothing is closed, and once the client reads again every byte arrives in order.
static void test_slow_client_backpressure(void) {
	enum {
		N = 4
	};
	hw_server_config cfg;
	base_config(&cfg);
	cfg.ws_write_high_water = 256 * 1024;
	cfg.socket_buffer_size = 64 * 1024;
	hw_server *s = start_server(&cfg);
	hw_client *c = connect_plain(s, 0);
	int rcv = 64 * 1024; // keep the kernel from hiding a slow reader behind a big receive buffer
	setsockopt(hw_client_fd(c), SOL_SOCKET, SO_RCVBUF, &rcv, sizeof(rcv));
	atomic_store(&g_blast_done, 0);
	uint32_t sids[N];
	for (int i = 0; i < N; i++) CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_blast_port, &sids[i]), 0);

	// Do not read. The origins cannot have finished: the relay must have stopped reading them.
	usleep(400 * 1000);
	int done = atomic_load(&g_blast_done);
	hw_server_stats st;
	hw_server_stats_get(s, &st);
	CHECK(done < N, "origins blocked on a slow client: %d of %d finished, %llu bytes relayed", done, N,
	      (unsigned long long)st.bytes_out);

	uint8_t *expect = malloc(BLAST_BYTES);
	fill_pattern(expect, BLAST_BYTES, BLAST_SEED);
	uint8_t *back[N];
	size_t got[N] = {0};
	int closed[N] = {0};
	for (int i = 0; i < N; i++) back[i] = malloc(BLAST_BYTES);
	int remaining = N;
	while (remaining > 0) {
		hw_client_event ev;
		int r = hw_client_poll(c, 10000, &ev);
		CHECK(r > 0, "poll while draining: %d (connection must stay up)", r);
		int idx = -1;
		for (int i = 0; i < N; i++) {
			if (sids[i] == ev.stream_id) idx = i;
		}
		CHECK(idx >= 0, "event for unknown stream %u", ev.stream_id);
		if (ev.type == HW_CEV_DATA) {
			CHECK(got[idx] + ev.len <= BLAST_BYTES, "stream %d overflow", idx);
			memcpy(back[idx] + got[idx], ev.data, ev.len);
			got[idx] += ev.len;
		} else if (ev.type == HW_CEV_CLOSE) {
			CHECK_EQ(ev.reason, HW_CLOSE_VOLUNTARY);
			CHECK_EQ(got[idx], BLAST_BYTES);
			closed[idx] = 1;
			remaining--;
		}
	}
	for (int i = 0; i < N; i++) {
		CHECK(closed[i] && memcmp(back[i], expect, BLAST_BYTES) == 0, "stream %d intact after backpressure", i);
		free(back[i]);
	}
	free(expect);
	CHECK_EQ(atomic_load(&g_blast_done), N);
	// The connection is still healthy and reads resumed: a fresh stream works.
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &sid), 0);
	CHECK(echo_once(c, sid, "still here"), "echo after backpressure");
	hw_client_free(c);
	hw_server_free(s);
}

// wispurr 0004: the window the server advertises must be small enough that a client spending all
// of it with maximum-size packets into a remote that is not reading fits in the stream queue. The
// client is only ever slowed by the held-back CONTINUE, never closed with 0x49.
static void test_ingress_window_stalled_upstream(void) {
	enum {
		PKT = 64 * 1024,
		QUEUE = 1024 * 1024,
		WINDOW = QUEUE / PKT // 16: the queue in max-size packets
	};
	hw_server_config cfg;
	base_config(&cfg);
	cfg.max_message_size = PKT + HW_WISP_HEADER_LEN;
	cfg.stream_queue_max = QUEUE;
	cfg.socket_buffer_size = 64 * 1024;
	hw_server *s = start_server(&cfg);

	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0, "sink listen");
	int rcv = 64 * 1024; // inherited by the accepted socket: the kernel holds far less than a window
	setsockopt(lfd, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof(rcv));

	hw_client *c = connect_plain(s, 0);
	CHECK_EQ(hw_client_buffer_size(c), WINDOW);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", port, &sid), 0);
	struct pollfd pfd = {.fd = lfd, .events = POLLIN};
	CHECK_EQ(poll(&pfd, 1, 5000), 1);
	int sink = accept(lfd, NULL, NULL);
	CHECK(sink >= 0, "accept");
	set_blocking(sink);

	// Spend the whole window into a sink that reads nothing.
	uint8_t *data = malloc((size_t)WINDOW * PKT);
	fill_pattern(data, (size_t)WINDOW * PKT, 5);
	for (int i = 0; i < WINDOW; i++) CHECK_EQ(hw_client_send(c, sid, data + (size_t)i * PKT, PKT), 0);
	hw_client_event ev;
	int r = hw_client_poll(c, 300, &ev);
	CHECK(r == 0, "nothing from the server while the remote is stalled: got %d (type %d reason %u)", r, ev.type,
	      ev.reason);

	// The remote drains: every byte in order, then the held CONTINUE hands the window back.
	uint8_t *back = malloc((size_t)WINDOW * PKT);
	CHECK_EQ(read_full(sink, back, (size_t)WINDOW * PKT), 0);
	CHECK(memcmp(data, back, (size_t)WINDOW * PKT) == 0, "queued window intact");
	CHECK_EQ(wait_event(c, sid, HW_CEV_CONTINUE, &ev, 5000), 1);
	CHECK_EQ(ev.buffer_remaining, WINDOW);
	CHECK_EQ(hw_client_send(c, sid, data, 100), 0);
	CHECK_EQ(read_full(sink, back, 100), 0);
	CHECK(memcmp(data, back, 100) == 0, "stream still relays after the stall");
	free(data);
	free(back);
	close(sink);
	close(lfd);
	hw_client_free(c);
	hw_server_free(s);
}

// A DNS server the test answers itself, when it chooses: every A question gets 127.0.0.1 and every
// AAAA question nothing. Until it answers, a stream to a name is still dialling.
static int gate_dns_open(uint16_t *port) {
	int fd = hw_sys_socket(AF_INET, SOCK_DGRAM, 0, 0);
	CHECK(fd >= 0, "dns socket");
	struct sockaddr_in sin = {.sin_family = AF_INET};
	sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	CHECK_EQ(bind(fd, (struct sockaddr *)&sin, sizeof(sin)), 0);
	socklen_t sl = sizeof(sin);
	CHECK_EQ(getsockname(fd, (struct sockaddr *)&sin, &sl), 0);
	*port = ntohs(sin.sin_port);
	return fd;
}

// Waits for one question and answers it. Returns 1 for an answer sent, 0 for none in time.
static int gate_dns_answer(int fd, int timeout_ms) {
	struct pollfd pfd = {.fd = fd, .events = POLLIN};
	if (poll(&pfd, 1, timeout_ms) != 1) return 0;
	uint8_t q[512];
	struct sockaddr_storage from;
	socklen_t fl = sizeof(from);
	ssize_t n = recvfrom(fd, q, sizeof(q), 0, (struct sockaddr *)&from, &fl);
	if (n < 17) return 0;
	size_t o = 12;
	while (o < (size_t)n && q[o] != 0) o += (size_t)q[o] + 1;
	size_t qend = o + 5;
	if (qend > (size_t)n) return 0;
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
	return sendto(fd, resp, rlen, 0, (struct sockaddr *)&from, fl) == (ssize_t)rlen;
}

// The 4 bytes a UDP datagram's length takes in the queue are not a TCP stream's: with
// stream-queue-max an exact multiple of the payload, a whole window of max-size packets fills the
// queue to the byte, and none of it may be refused. Here none of the window reaches a socket: it
// all comes while the name is being looked up, the way an upload right behind its CONNECT does.
static void test_window_fills_queue_exactly(void) {
	enum {
		PKT = 64 * 1024,
		QUEUE = 1024 * 1024,
		WINDOW = QUEUE / PKT // 16, below buffer-remaining: the queue sets the window
	};
	uint16_t dns_port = 0;
	int dns = gate_dns_open(&dns_port);
	hw_server_config cfg;
	base_config(&cfg);
	cfg.max_message_size = PKT + HW_WISP_HEADER_LEN;
	cfg.stream_queue_max = QUEUE;
	cfg.socket_buffer_size = 64 * 1024;
	snprintf(cfg.dns_servers[0], sizeof(cfg.dns_servers[0]), "127.0.0.1:%u", dns_port);
	cfg.dns_server_count = 1;
	CHECK(cfg.buffer_remaining > WINDOW, "the window is capped by the queue");
	hw_server *s = start_server(&cfg);

	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0, "sink listen");
	hw_client *c = connect_plain(s, 0);
	CHECK_EQ(hw_client_buffer_size(c), WINDOW);

	uint8_t *data = malloc((size_t)WINDOW * PKT);
	fill_pattern(data, (size_t)WINDOW * PKT, 17);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "exact.test", port, &sid), 0);
	for (int i = 0; i < WINDOW; i++) CHECK_EQ(hw_client_send(c, sid, data + (size_t)i * PKT, PKT), 0);
	hw_client_event ev;
	int r = hw_client_poll(c, 300, &ev);
	CHECK(r == 0, "a whole window queued: got %d (type %d reason 0x%02x)", r, ev.type, ev.reason);

	// The name resolves: the queue goes out in order, and the held CONTINUE follows it.
	CHECK(gate_dns_answer(dns, 5000), "A question");
	CHECK(gate_dns_answer(dns, 5000), "AAAA question");
	struct pollfd pfd = {.fd = lfd, .events = POLLIN};
	CHECK_EQ(poll(&pfd, 1, 5000), 1);
	int sink = accept(lfd, NULL, NULL);
	CHECK(sink >= 0, "accept");
	set_blocking(sink);
	uint8_t *back = malloc((size_t)WINDOW * PKT);
	CHECK_EQ(read_full(sink, back, (size_t)WINDOW * PKT), 0);
	CHECK(memcmp(data, back, (size_t)WINDOW * PKT) == 0, "queued window intact");
	CHECK_EQ(wait_event(c, sid, HW_CEV_CONTINUE, &ev, 5000), 1);
	CHECK_EQ(hw_client_send(c, sid, data, 100), 0);
	CHECK_EQ(read_full(sink, back, 100), 0);
	CHECK(memcmp(data, back, 100) == 0, "stream still relays");
	free(data);
	free(back);
	close(sink);
	close(lfd);
	close(dns);
	hw_client_free(c);
	hw_server_free(s);
}

// Stream-confirm carries what is left of the window, W less the R packets that came during the
// dial, and a client sets its credit to it. Packets it sent after those R but before it read the
// confirm (R' of them) are then paid for twice on its side and once on the server's: the client
// may send W + R' in the first window. Into a remote that reads nothing, all of it is queued while
// the refill is held, and that must slow the client, never close the stream 0x49.
static void test_confirm_window_in_flight(void) {
	enum {
		PKT = 64 * 1024,
		QUEUE = 1024 * 1024,
		WINDOW = QUEUE / PKT, // 16: the queue in max-size packets
		DURING = 2,           // R: sent while the name is being looked up
		BEHIND = 10           // R': sent after the confirm left the server, before it is read
	};
	uint16_t dns_port = 0;
	int dns = gate_dns_open(&dns_port);
	hw_server_config cfg;
	base_config(&cfg);
	cfg.max_message_size = PKT + HW_WISP_HEADER_LEN;
	cfg.stream_queue_max = QUEUE;
	cfg.socket_buffer_size = 64 * 1024;
	snprintf(cfg.dns_servers[0], sizeof(cfg.dns_servers[0]), "127.0.0.1:%u", dns_port);
	cfg.dns_server_count = 1;
	hw_server *s = start_server(&cfg);

	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0, "sink listen");
	int rcv = 64 * 1024; // inherited by the accepted socket: the kernel holds far less than a window
	setsockopt(lfd, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof(rcv));

	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = hw_server_port(s);
	o.timeout_ms = 5000;
	o.v2 = 1;
	o.stream_confirm = 1;
	char err[256];
	hw_client *c = hw_client_connect(&o, err, sizeof(err));
	CHECK(c != NULL, "connect: %s", err);
	CHECK_EQ(hw_client_buffer_size(c), WINDOW);

	const int total = WINDOW + BEHIND;
	uint8_t *data = malloc((size_t)total * PKT);
	fill_pattern(data, (size_t)total * PKT, 13);
	uint32_t sid;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "confirm.test", port, &sid), 0);
	int sent = 0;
	for (; sent < DURING; sent++) CHECK_EQ(hw_client_send(c, sid, data + (size_t)sent * PKT, PKT), 0);
	usleep(100 * 1000); // the server has counted them before the name resolves
	CHECK(gate_dns_answer(dns, 5000), "A question");
	CHECK(gate_dns_answer(dns, 5000), "AAAA question");
	struct pollfd pfd = {.fd = lfd, .events = POLLIN};
	CHECK_EQ(poll(&pfd, 1, 5000), 1);
	int sink = accept(lfd, NULL, NULL);
	CHECK(sink >= 0, "accept");
	set_blocking(sink);
	// The confirm is on its way (nothing else comes on this connection); it is not read yet.
	struct pollfd cfd = {.fd = hw_client_fd(c), .events = POLLIN};
	CHECK_EQ(poll(&cfd, 1, 5000), 1);
	for (; sent < DURING + BEHIND; sent++) CHECK_EQ(hw_client_send(c, sid, data + (size_t)sent * PKT, PKT), 0);
	hw_client_event ev;
	CHECK_EQ(wait_event(c, sid, HW_CEV_CONTINUE, &ev, 5000), 1);
	CHECK_EQ(ev.buffer_remaining, WINDOW - DURING);
	// The client's credit is now W - R, as every client sets it: spend it into the stalled remote.
	for (; sent < total; sent++) CHECK_EQ(hw_client_send(c, sid, data + (size_t)sent * PKT, PKT), 0);
	int r = hw_client_poll(c, 300, &ev);
	CHECK(r == 0, "nothing from the server while the remote is stalled: got %d (type %d reason 0x%02x)", r, ev.type,
	      ev.reason);

	// The remote drains: every byte in order, then the held CONTINUE hands a window back.
	uint8_t *back = malloc((size_t)total * PKT);
	CHECK_EQ(read_full(sink, back, (size_t)total * PKT), 0);
	CHECK(memcmp(data, back, (size_t)total * PKT) == 0, "queued packets intact");
	CHECK_EQ(wait_event(c, sid, HW_CEV_CONTINUE, &ev, 5000), 1);
	CHECK_EQ(hw_client_send(c, sid, data, 100), 0);
	CHECK_EQ(read_full(sink, back, 100), 0);
	CHECK(memcmp(data, back, 100) == 0, "stream still relays after the stall");
	free(data);
	free(back);
	close(sink);
	close(lfd);
	close(dns);
	hw_client_free(c);
	hw_server_free(s);
}

// Opens a TCP stream to a fresh sink and returns the sink's socket.
static int open_to_sink(hw_client *c, int lfd, uint16_t port, uint32_t *sid) {
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", port, sid), 0);
	struct pollfd pfd = {.fd = lfd, .events = POLLIN};
	CHECK_EQ(poll(&pfd, 1, 5000), 1);
	int sink = accept(lfd, NULL, NULL);
	CHECK(sink >= 0, "accept");
	set_blocking(sink);
	return sink;
}

// Spends stream sid's window of `window` packets of pkt bytes into its sink, reads them there and
// returns what the refill CONTINUE grants.
static uint32_t spend_window(hw_client *c, uint32_t sid, int sink, uint32_t window, size_t pkt) {
	size_t total = (size_t)window * pkt;
	uint8_t *data = malloc(total);
	fill_pattern(data, total, 9 + sid);
	for (uint32_t i = 0; i < window; i++) CHECK_EQ(hw_client_send(c, sid, data + (size_t)i * pkt, pkt), 0);
	uint8_t *back = malloc(total);
	CHECK_EQ(read_full(sink, back, total), 0);
	CHECK(memcmp(data, back, total) == 0, "window intact");
	hw_client_event ev;
	CHECK_EQ(wait_event(c, sid, HW_CEV_CONTINUE, &ev, 5000), 1);
	free(data);
	free(back);
	return ev.buffer_remaining;
}

// The refill CONTINUE grants the connection's upload budget in packets of the size the client
// sends: ws-write-high-water by default, upload-window when set. The mark bounds how long a reply
// waits behind a download; with only it, a short mark capped every upload too. The budget is
// shared by the streams that are uploading: `idle` streams that each did one small exchange and a
// UDP stream take none of it, and with `second` another stream that spends a window right after
// the first one gets half. Returns the first stream's refill, or the second's.
static uint32_t refill_after_window(size_t mark, size_t upload, int idle, int second) {
	enum {
		PKT = 16 * 1024
	};
	hw_server_config cfg;
	base_config(&cfg);
	cfg.ws_write_high_water = mark;
	cfg.upload_window = upload;
	hw_server *s = start_server(&cfg);

	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 64, &port);
	CHECK(lfd >= 0, "sink listen");
	hw_client *c = connect_plain(s, 0);
	uint32_t window = hw_client_buffer_size(c);
	CHECK(window > 32, "advertised window %u leaves room for the budgets below", window);
	for (int i = 0; i < idle; i++) {
		uint32_t isid;
		CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &isid), 0);
		CHECK(echo_once(c, isid, "keep-alive"), "idle stream %d echoes", i);
	}
	uint32_t usid;
	if (idle > 0) CHECK_EQ(hw_client_open(c, HW_STREAM_UDP, "127.0.0.1", 9, &usid), 0);
	uint32_t sid;
	int sink = open_to_sink(c, lfd, port, &sid);
	uint32_t got = spend_window(c, sid, sink, window, PKT);
	if (second) {
		uint32_t sid2;
		int sink2 = open_to_sink(c, lfd, port, &sid2);
		got = spend_window(c, sid2, sink2, window, PKT);
		close(sink2);
	}
	close(sink);
	close(lfd);
	hw_client_free(c);
	hw_server_free(s);
	return got;
}

static void test_upload_window(void) {
	CHECK_EQ(refill_after_window(256 * 1024, 0, 0, 0), 16);          // the mark: 256 KiB / 16 KiB
	CHECK_EQ(refill_after_window(256 * 1024, 512 * 1024, 0, 0), 32); // upload-window: 512 KiB / 16 KiB
	CHECK_EQ(refill_after_window(256 * 1024, 64 * 1024, 0, 0), 4);   // never under 4 packets
	CHECK_EQ(refill_after_window(256 * 1024, 0, 30, 0), 16);         // idle and UDP streams take no share
	CHECK_EQ(refill_after_window(256 * 1024, 0, 30, 1), 8);          // two uploading streams split it
}

// A refill CONTINUE is not queued behind a download already waiting for the client: it goes at the
// next frame boundary. The client reads nothing until the server holds megabytes of a download on
// one stream, then spends a window on another stream and counts the download's bytes that reach it
// before that stream's CONTINUE: what the kernels held and the frame under way, not the queue. A
// byte count, not a time, so it does not depend on the machine's speed. Returns 0 for a run whose
// download went to the splice path early (a remote read that filled HW_READ_CHUNK while the relay
// was busy, which a loaded machine cannot rule out) and so never queued much: try again.
static int download_before_continue(int v2, size_t *before_out) {
	enum {
		PKT = 256 // a window of them fits the kernel toward the sink, so the CONTINUE is never held
	};
	hw_server_config cfg;
	base_config(&cfg);
	// The kernels hold little, so the rest is the server's queue; and the remote's reads are small,
	// so the stream copies (big_conn).
	cfg.socket_buffer_size = 16 * 1024;
	hw_server *s = start_server(&cfg);
	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0, "sink listen");

	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = hw_server_port(s);
	o.timeout_ms = 5000;
	o.v2 = v2;
	char err[256];
	hw_client *c = hw_client_connect(&o, err, sizeof(err));
	CHECK(c != NULL, "connect: %s", err);
	int small = 64 * 1024;
	setsockopt(hw_client_fd(c), SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
	uint32_t window = hw_client_buffer_size(c);

	uint32_t down;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_big_port, &down), 0);
	CHECK_EQ(hw_client_send(c, down, "g", 1), 0); // goes once the relay's socket is connected and sized
	// Until the download stops moving: the client reads nothing, so what is not in the kernels is
	// queued.
	hw_server_stats st = {0};
	uint64_t last = 0, still = hw_now_ms(), deadline = still + 10000;
	while (last < BIG_BYTES && hw_now_ms() - still < 1000 && hw_now_ms() < deadline) {
		usleep(20 * 1000);
		hw_server_stats_get(s, &st);
		if (st.bytes_out != last) still = hw_now_ms();
		last = st.bytes_out;
	}
	int queued = st.bytes_out >= 2u * 1024 * 1024;
	uint64_t up_before = st.bytes_in;

	uint32_t up;
	int sink = open_to_sink(c, lfd, port, &up);
	uint8_t pkt[PKT];
	memset(pkt, 'u', sizeof(pkt));
	for (uint32_t i = 0; i < window; i++) CHECK_EQ(hw_client_send(c, up, pkt, sizeof(pkt)), 0);
	// The server has handled the whole window, and so queued the CONTINUE, before the client reads:
	// a reader as fast as loopback could otherwise take the whole queue in the one flush the server
	// does before it reads the upload. (bytes_in counts a packet as it is handled; the pass that
	// makes the CONTINUE ends a moment later.)
	deadline = hw_now_ms() + 5000;
	for (;;) {
		hw_server_stats_get(s, &st);
		if (st.bytes_in - up_before >= (uint64_t)window * PKT || hw_now_ms() > deadline) break;
		usleep(1000);
	}
	CHECK_EQ(st.bytes_in - up_before, (uint64_t)window * PKT);
	usleep(20 * 1000);
	size_t before = 0;
	for (;;) {
		hw_client_event ev;
		CHECK_EQ(hw_client_poll(c, 5000, &ev), 1);
		if (ev.stream_id == down && ev.type == HW_CEV_DATA) before += ev.len;
		if (ev.stream_id == up && ev.type == HW_CEV_CONTINUE) break;
		CHECK(ev.type != HW_CEV_CLOSE || ev.stream_id != up, "upload stream closed (reason %u)", ev.reason);
	}
	close(sink);
	close(lfd);
	hw_client_free(c);
	hw_server_free(s);
	*before_out = before;
	return queued;
}

static void test_continue_ahead_of_download(void) {
	for (int v2 = 0; v2 <= 1; v2++) {
		size_t before = 0;
		int tries = 0;
		while (!download_before_continue(v2, &before)) CHECK(++tries < 5, "v%d: the download never queued", v2 + 1);
		CHECK(before < 1024 * 1024, "v%d: %zu bytes of the download came before the CONTINUE", v2 + 1, before);
	}
}

// The other half: a CONTINUE goes ahead of other streams' data, never of its own stream's. As in
// download_before_continue the client reads nothing until the server holds megabytes of a
// download, but the window is then spent on that same stream (big_conn reads it once its download
// is written): every byte of it queued before the window must reach the client before the
// CONTINUE. Ahead of them, an echo or a request and its answer would pile more of the upload into
// a loop the client cannot drain. Returns 0 for a run whose download never queued much.
static int own_download_before_continue(int v2, size_t *before_out, uint64_t *queued_out) {
	enum {
		PKT = 256
	};
	hw_server_config cfg;
	base_config(&cfg);
	cfg.socket_buffer_size = 16 * 1024;
	hw_server *s = start_server(&cfg);

	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = "127.0.0.1";
	o.port = hw_server_port(s);
	o.timeout_ms = 5000;
	o.v2 = v2;
	char err[256];
	hw_client *c = hw_client_connect(&o, err, sizeof(err));
	CHECK(c != NULL, "connect: %s", err);
	int small = 64 * 1024;
	setsockopt(hw_client_fd(c), SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
	uint32_t window = hw_client_buffer_size(c);

	uint32_t down;
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_big_port, &down), 0);
	CHECK_EQ(hw_client_send(c, down, "g", 1), 0);
	hw_server_stats st = {0};
	uint64_t last = 0, still = hw_now_ms(), deadline = still + 10000;
	while (last < BIG_BYTES && hw_now_ms() - still < 1000 && hw_now_ms() < deadline) {
		usleep(20 * 1000);
		hw_server_stats_get(s, &st);
		if (st.bytes_out != last) still = hw_now_ms();
		last = st.bytes_out;
	}
	int queued = st.bytes_out >= 2u * 1024 * 1024;
	uint64_t queued_before = st.bytes_out, up_before = st.bytes_in;

	uint8_t pkt[PKT];
	memset(pkt, 'u', sizeof(pkt));
	for (uint32_t i = 0; i < window; i++) CHECK_EQ(hw_client_send(c, down, pkt, sizeof(pkt)), 0);
	deadline = hw_now_ms() + 5000;
	for (;;) {
		hw_server_stats_get(s, &st);
		if (st.bytes_in - up_before >= (uint64_t)window * PKT || hw_now_ms() > deadline) break;
		usleep(1000);
	}
	CHECK_EQ(st.bytes_in - up_before, (uint64_t)window * PKT);
	usleep(20 * 1000);
	size_t before = 0;
	for (;;) {
		hw_client_event ev;
		CHECK_EQ(hw_client_poll(c, 5000, &ev), 1);
		CHECK(ev.stream_id == down, "an event for stream %u", ev.stream_id);
		CHECK(ev.type != HW_CEV_CLOSE, "the stream closed (reason %u)", ev.reason);
		if (ev.type == HW_CEV_DATA) before += ev.len;
		if (ev.type == HW_CEV_CONTINUE) break;
	}
	hw_client_free(c);
	hw_server_free(s);
	*before_out = before;
	*queued_out = queued_before;
	return queued;
}

static void test_continue_behind_own_download(void) {
	for (int v2 = 0; v2 <= 1; v2++) {
		size_t before = 0;
		uint64_t queued = 0;
		int tries = 0;
		while (!own_download_before_continue(v2, &before, &queued)) {
			CHECK(++tries < 5, "v%d: the download never queued", v2 + 1);
		}
		CHECK(before >= queued, "v%d: the CONTINUE came after %zu of the %llu bytes queued before it", v2 + 1, before,
		      (unsigned long long)queued);
	}
}

// A sender thread for the connection-budget test: hw_client_send blocks once the server stops
// reading, which is exactly what the test wants to observe, so it cannot run on the test thread.
static struct {
	hw_client *c;
	uint32_t *sids;
	int streams;
	int window;
	size_t pkt;
	uint8_t *data;
	_Atomic int sent; // packets handed to hw_client_send that returned
} g_sender;

static void *sender_main(void *arg) {
	for (int k = 0; k < g_sender.window; k++) {
		for (int i = 0; i < g_sender.streams; i++) {
			const uint8_t *p = g_sender.data + ((size_t)i * g_sender.window + k) * g_sender.pkt;
			if (hw_client_send(g_sender.c, g_sender.sids[i], p, g_sender.pkt) != 0) return NULL;
			atomic_fetch_add(&g_sender.sent, 1);
		}
	}
	return NULL;
}

static struct {
	uint8_t *buf;
	size_t len;
	int fd;
	int ok;
} g_drain[4];

static void *drain_main(void *arg) {
	int i = (int)(intptr_t)arg;
	g_drain[i].ok = read_full(g_drain[i].fd, g_drain[i].buf, g_drain[i].len) == 0;
	return NULL;
}

// Several streams, each inside its own window, into remotes that read nothing. Their queues add
// up past conn-queue-max, so the server stops reading the client (its sends block) and closes
// nothing. Once the remotes drain, reads resume and every byte is there, in order, per stream.
static void test_conn_queue_pauses_reads(void) {
	enum {
		PKT = 64 * 1024,
		QUEUE = 4 * 1024 * 1024,
		WINDOW = QUEUE / PKT, // 64
		STREAMS = 3
	};
	hw_server_config cfg;
	base_config(&cfg);
	cfg.max_message_size = PKT + HW_WISP_HEADER_LEN;
	cfg.stream_queue_max = QUEUE;
	// One window fits and three do not, by 8 MiB: far more than the socket buffers between the
	// client and the sinks hold on any kernel, whatever it makes of the 64 KiB asked for below.
	cfg.conn_queue_max = QUEUE;
	// A stream's share of the in-flight budget is more than a window, so a refill carries all of it.
	cfg.ws_write_high_water = 2 * STREAMS * QUEUE;
	cfg.socket_buffer_size = 64 * 1024;
	hw_server *s = start_server(&cfg);

	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0, "sink listen");
	int small = 64 * 1024;
	setsockopt(lfd, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));

	hw_client *c = connect_plain(s, 0);
	setsockopt(hw_client_fd(c), SOL_SOCKET, SO_SNDBUF, &small, sizeof(small));
	CHECK_EQ(hw_client_buffer_size(c), WINDOW);
	uint32_t sids[STREAMS];
	int sinks[STREAMS];
	for (int i = 0; i < STREAMS; i++) {
		CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", port, &sids[i]), 0);
		struct pollfd pfd = {.fd = lfd, .events = POLLIN};
		CHECK_EQ(poll(&pfd, 1, 5000), 1);
		sinks[i] = accept(lfd, NULL, NULL);
		CHECK(sinks[i] >= 0, "accept %d", i);
		set_blocking(sinks[i]);
	}

	const size_t per_stream = (size_t)WINDOW * PKT;
	uint8_t *data = malloc(per_stream * STREAMS);
	fill_pattern(data, per_stream * STREAMS, 9);
	g_sender.c = c;
	g_sender.sids = sids;
	g_sender.streams = STREAMS;
	g_sender.window = WINDOW;
	g_sender.pkt = PKT;
	g_sender.data = data;
	atomic_store(&g_sender.sent, 0);
	pthread_t sender;
	CHECK_EQ(pthread_create(&sender, NULL, sender_main, NULL), 0);

	// The budget is 4 MiB of 12 MiB: the server must have stopped reading before the sender is done.
	usleep(500 * 1000);
	int sent = atomic_load(&g_sender.sent);
	hw_server_stats st;
	hw_server_stats_get(s, &st);
	CHECK(sent < WINDOW * STREAMS, "client blocked by the paused server: %d of %d packets sent, %llu bytes relayed",
	      sent, WINDOW * STREAMS, (unsigned long long)st.bytes_in);

	// Drain all sinks at once (draining one alone cannot free enough to resume the client).
	pthread_t drains[STREAMS];
	for (int i = 0; i < STREAMS; i++) {
		g_drain[i].fd = sinks[i];
		g_drain[i].buf = malloc(per_stream);
		g_drain[i].len = per_stream;
		CHECK_EQ(pthread_create(&drains[i], NULL, drain_main, (void *)(intptr_t)i), 0);
	}
	for (int i = 0; i < STREAMS; i++) pthread_join(drains[i], NULL);
	pthread_join(sender, NULL);
	CHECK_EQ(atomic_load(&g_sender.sent), WINDOW * STREAMS);
	for (int i = 0; i < STREAMS; i++) {
		CHECK(g_drain[i].ok, "sink %d drained", i);
		CHECK(memcmp(data + per_stream * (size_t)i, g_drain[i].buf, per_stream) == 0, "stream %d intact", i);
		free(g_drain[i].buf);
	}
	// Nothing was closed and the windows come back: every stream gets its CONTINUE (in whatever
	// order the remotes drained) and still relays.
	int continued = 0;
	uint64_t deadline = hw_now_ms() + 5000;
	while (continued < STREAMS && hw_now_ms() < deadline) {
		hw_client_event ev;
		int r = hw_client_poll(c, 200, &ev);
		CHECK(r >= 0, "poll: %d", r);
		if (r <= 0) continue;
		CHECK(ev.type != HW_CEV_CLOSE, "unexpected CLOSE on stream %u (reason %u)", ev.stream_id, ev.reason);
		if (ev.type != HW_CEV_CONTINUE) continue;
		CHECK_EQ(ev.buffer_remaining, WINDOW);
		continued++;
	}
	CHECK_EQ(continued, STREAMS);
	CHECK_EQ(hw_client_send(c, sids[0], data, 100), 0);
	uint8_t back[100];
	CHECK_EQ(read_full(sinks[0], back, sizeof(back)), 0);
	CHECK(memcmp(data, back, sizeof(back)) == 0, "relays after the pause");
	free(data);
	for (int i = 0; i < STREAMS; i++) close(sinks[i]);
	close(lfd);
	hw_client_free(c);
	hw_server_free(s);
}

// worker_frame_cap: large frames from 60% busy, small ones under 45%, and between the two the cap
// that is in force, so a worker near the line does not change its frames every heartbeat.
static void test_frame_cap_follows_busy(void) {
	CHECK_EQ(worker_frame_cap(HW_FRAME_MAX, 400000, 500000), (size_t)HW_FRAME_BUSY_MAX);      // 80%
	CHECK_EQ(worker_frame_cap(HW_FRAME_MAX, 300000, 500000), (size_t)HW_FRAME_BUSY_MAX);      // 60%
	CHECK_EQ(worker_frame_cap(HW_FRAME_MAX, 260000, 500000), (size_t)HW_FRAME_MAX);           // 52%, was small
	CHECK_EQ(worker_frame_cap(HW_FRAME_BUSY_MAX, 260000, 500000), (size_t)HW_FRAME_BUSY_MAX); // 52%, was large
	CHECK_EQ(worker_frame_cap(HW_FRAME_BUSY_MAX, 224999, 500000), (size_t)HW_FRAME_MAX);      // under 45%
	CHECK_EQ(worker_frame_cap(HW_FRAME_BUSY_MAX, 0, 0), (size_t)HW_FRAME_BUSY_MAX);           // no interval
	CHECK_EQ(worker_frame_cap(HW_FRAME_MAX, 600000, 500000), (size_t)HW_FRAME_BUSY_MAX);      // over 100%
}

// stream_read_budget: a bulk stream relays four pipes' worth per read event, but two frames while
// its client has bytes waiting that its last read event did not take (rd_backlog), so a worker
// turns back to the client's upload instead of pulling the remote's backlog through first.
static void test_read_budget_yields_to_upload(void) {
	hw_conn c;
	hw_stream st;
	hw_spipe p;
	hw_worker w;
	memset(&c, 0, sizeof(c));
	memset(&st, 0, sizeof(st));
	memset(&p, 0, sizeof(p));
	memset(&w, 0, sizeof(w));
	w.frame_max = HW_FRAME_MAX;
	c.w = &w;
	st.conn = &c;
	CHECK_EQ(stream_read_budget(&st), (size_t)4 * 1024 * 1024); // no pipe yet: four of the one it asks for
	p.size = 256 * 1024;
	st.pipe = &p;
	CHECK_EQ(stream_read_budget(&st), (size_t)4 * 256 * 1024);
	c.rd_backlog = 1;
	CHECK_EQ(stream_read_budget(&st), (size_t)2 * HW_FRAME_MAX);
	st.pipe = NULL;
	CHECK_EQ(stream_read_budget(&st), (size_t)2 * HW_FRAME_MAX);
}

// conn_send_data_batch's header-in-front path sends a burst of UDP datagrams without wbuf. On
// 8684c89 a whole send left fr_end behind wsent, and the next short write's frame walk read
// before wbuf (SIGSEGV on the edge, 2026-12-11); a short send put fr_end at the end of the whole
// tail, so a CONTINUE on pri waited behind every datagram instead of one. A hand-built connection
// on a loopback TCP pair: the server's end has a small send buffer, the test reads the other.
typedef struct {
	hw_server srv;
	hw_worker w;
	hw_conn c;
	hw_stream s, other;
	int sv[2];
} batch_rig;

static void batch_io_cb(hw_loop *loop, int fd, unsigned events, void *ud) {
}

static void batch_rig_open(batch_rig *r, int sndbuf) {
	memset(r, 0, sizeof(*r));
	hw_server_config_defaults(&r->srv.cfg);
	r->w.server = &r->srv;
	r->w.loop = hw_loop_new();
	r->w.frame_max = HW_FRAME_MAX;
	CHECK(r->w.loop != NULL, "hw_loop_new");
	uint16_t port = 0;
	int lfd = hw_listen_tcp("127.0.0.1", 0, 0, 4, &port);
	CHECK(lfd >= 0, "listen: %s", strerror(errno));
	int rcv = 16384; // inherited by the accepted end: loopback holds little beyond the send buffer
	CHECK_EQ(setsockopt(lfd, SOL_SOCKET, SO_RCVBUF, (const void *)&rcv, sizeof(rcv)), 0);
	r->sv[0] = hw_connect_tcp("127.0.0.1", port, 2000);
	CHECK(r->sv[0] >= 0, "connect: %s", strerror(errno));
	struct sockaddr_storage ss;
	socklen_t sl = sizeof(ss);
	r->sv[1] = -1;
	for (int i = 0; i < 2000 && r->sv[1] < 0; i++) {
		r->sv[1] = hw_accept_nb(lfd, &ss, &sl);
		if (r->sv[1] < 0) usleep(1000);
	}
	CHECK(r->sv[1] >= 0, "accept: %s", strerror(errno));
	close(lfd);
	CHECK_EQ(setsockopt(r->sv[0], SOL_SOCKET, SO_SNDBUF, (const void *)&sndbuf, sizeof(sndbuf)), 0);
	fcntl(r->sv[0], F_SETFL, fcntl(r->sv[0], F_GETFL) | O_NONBLOCK);
	hw_conn *c = &r->c;
	c->w = &r->w;
	c->fd = r->sv[0];
	c->state = CONN_WS;
	c->handshake_done = 1;
	snprintf(c->peer, sizeof(c->peer), "batch-rig");
	hw_buf_init(&c->wbuf);
	hw_buf_init(&c->pri);
	hw_map_init(&c->streams);
	r->s.id = 5;
	r->s.conn = c;
	r->other.id = 7;
	r->other.conn = c;
	CHECK_EQ(hw_map_put(&c->streams, 5, &r->s), 0);
	CHECK_EQ(hw_map_put(&c->streams, 7, &r->other), 0);
	CHECK_EQ(hw_loop_add_fd(r->w.loop, c->fd, HW_EV_READ, batch_io_cb, NULL), 0);
}

static void batch_rig_close(batch_rig *r) {
	hw_loop_del_fd(r->w.loop, r->c.fd);
	hw_loop_free(r->w.loop);
	hw_buf_free(&r->c.wbuf);
	hw_buf_free(&r->c.pri);
	hw_map_free(&r->c.streams);
	close(r->sv[0]);
	close(r->sv[1]);
}

// Flush and read until the connection has nothing queued; returns the bytes read.
static size_t batch_rig_drain(batch_rig *r, uint8_t *out, size_t cap) {
	// Loopback is not synchronous everywhere (macOS delivers later): once nothing is queued, read
	// until the socket has been quiet for 300 ms.
	size_t got = 0;
	for (int spins = 0; spins < 100000; spins++) {
		ssize_t n;
		while (got < cap && (n = recv(r->sv[1], (void *)(out + got), cap - got, 0)) > 0) got += (size_t)n;
		if (hw_buf_avail(&r->c.wbuf) == 0 && hw_buf_avail(&r->c.pri) == 0) {
			struct pollfd pfd = {.fd = r->sv[1], .events = POLLIN};
			if (got == cap || poll(&pfd, 1, 300) <= 0) break;
			continue;
		}
		r->c.write_armed = 0; // what epoll's write event would do
		conn_flush(&r->c);
		struct pollfd pfd = {.fd = r->sv[1], .events = POLLIN};
		poll(&pfd, 1, 10);
	}
	return got;
}

// Parse server frames: each is FIN|binary, unmasked, its Wisp packet whole. Returns the count, or
// -1 at the first malformed one. starts[] gets each frame's offset.
static int batch_parse(const uint8_t *p, size_t len, size_t *starts, uint8_t *types, int max) {
	size_t off = 0;
	int n = 0;
	while (off < len) {
		if (n == max || len - off < 2 || p[off] != (0x80u | HW_WS_BINARY) || (p[off + 1] & 0x80)) return -1;
		size_t code = p[off + 1] & 0x7f, hl = 2, pl = code;
		if (code == 126) {
			hl = 4;
			pl = (size_t)p[off + 2] << 8 | p[off + 3];
		} else if (code == 127) {
			return -1; // nothing here is that large
		}
		if (len - off < hl + pl || pl < HW_WISP_HEADER_LEN) return -1;
		starts[n] = off;
		types[n] = p[off + hl];
		n++;
		off += hl + pl;
	}
	return n;
}

static void test_udp_batch_frame_walk(void) {
	enum {
		COUNT = HW_SYS_BATCH_MAX,
		DLEN = 32000, // 32 of them are a megabyte: more than loopback holds, so a send is short
		HEAD = 16
	};
	static uint8_t store[COUNT][HEAD + DLEN];
	static uint8_t out[COUNT * (4 + HW_WISP_HEADER_LEN + DLEN) + 256];
	uint8_t *bufs[COUNT];
	size_t lens[COUNT];
	size_t starts[256];
	uint8_t types[256];
	for (int i = 0; i < COUNT; i++) {
		fill_pattern(store[i] + HEAD, DLEN, (uint32_t)i + 1);
		bufs[i] = store[i] + HEAD;
		lens[i] = DLEN;
	}
	const size_t wire = 4 + HW_WISP_HEADER_LEN + DLEN; // one frame: 126-form header, Wisp header, data

	// The whole burst fits: fr_end must follow wsent, and frames queued after it must walk from
	// there when they go out in pieces.
	batch_rig r;
	batch_rig_open(&r, 1 << 20);
	CHECK_EQ(conn_send_data_batch(&r.c, &r.s, bufs, lens, 4, 1), 0);
	CHECK_EQ(r.c.wsent, (uint64_t)(4 * wire));
	CHECK_EQ(r.c.fr_end, r.c.wsent);
	CHECK_EQ(hw_buf_avail(&r.c.wbuf), (size_t)0);
	size_t got = batch_rig_drain(&r, out, sizeof(out));
	CHECK_EQ(got, 4 * wire);
	int small = 8192;
	CHECK_EQ(setsockopt(r.sv[0], SOL_SOCKET, SO_SNDBUF, (const void *)&small, sizeof(small)), 0);
	static uint8_t big[40000]; // under 64 KiB: one frame each, in the 126 length form
	fill_pattern(big, sizeof(big), 9);
	CHECK_EQ(conn_send_data(&r.c, &r.s, big, sizeof(big)), 0);
	CHECK_EQ(conn_send_data(&r.c, &r.s, big, sizeof(big)), 0);
	CHECK_EQ(conn_send_continue_queued(&r.c, 7, 64), 0); // pri: forces the walk on each short write
	got = batch_rig_drain(&r, out, sizeof(out));
	int n = batch_parse(out, got, starts, types, 256);
	CHECK_EQ(n, 3);
	int conts = 0;
	for (int i = 0; i < n; i++) conts += types[i] == HW_WISP_CONTINUE;
	CHECK_EQ(conts, 1);
	CHECK_EQ(r.c.fr_end, r.c.wsent);
	batch_rig_close(&r);

	// A short send: fr_end is the end of the frame the cut fell in, and a CONTINUE queued on pri
	// right then goes out at exactly that boundary.
	batch_rig_open(&r, 8192);
	CHECK_EQ(conn_send_data_batch(&r.c, &r.s, bufs, lens, COUNT, 1), 0);
	uint64_t sent = r.c.wsent;
	CHECK(sent > 0 && sent < COUNT * wire, "sent %llu of %zu", (unsigned long long)sent, COUNT * wire);
	uint64_t boundary = (sent + wire - 1) / wire * wire;
	CHECK_EQ(r.c.fr_end, boundary);
	CHECK_EQ(conn_send_continue_queued(&r.c, 7, 64), 0);
	got = batch_rig_drain(&r, out, sizeof(out));
	n = batch_parse(out, got, starts, types, 256);
	CHECK_EQ(n, COUNT + 1);
	int at = -1;
	for (int i = 0; i < n; i++) {
		if (types[i] == HW_WISP_CONTINUE) at = i;
	}
	CHECK(at >= 0 && starts[at] == boundary, "CONTINUE at frame %d, offset %zu, boundary %llu", at,
	      at >= 0 ? starts[at] : 0, (unsigned long long)boundary);
	for (int i = 0, d = 0; i < n && d < COUNT; i++) {
		if (i == at) continue;
		uint8_t want[DLEN];
		fill_pattern(want, DLEN, (uint32_t)d + 1);
		CHECK_EQ(memcmp(out + starts[i] + 4 + HW_WISP_HEADER_LEN, want, DLEN), 0);
		d++;
	}
	batch_rig_close(&r);
}

// One connection whose client keeps its upload backlogged (two streams echoing megabytes) beside a
// bulk download from a remote that is never short of bytes: the download relays two frames per
// read event while the client's bytes wait, parks and resumes behind its pipe, and every byte of
// all three streams arrives intact and in order.
static void test_download_beside_echoed_uploads(void) {
	enum {
		UPS = 2,
		PKT = 64 * 1024
	};
	const size_t per_up = 8u * 1024 * 1024;
	hw_server_config cfg;
	base_config(&cfg);
	hw_server *s = start_server(&cfg);
	hw_client *c = connect_plain(s, 0);

	uint8_t *flood = malloc(FLOOD_BYTES);
	uint8_t *up = malloc(per_up * UPS);
	uint8_t *back = malloc(per_up * UPS);
	uint8_t *down = malloc(FLOOD_BYTES);
	CHECK(flood && up && back && down, "oom");
	fill_pattern(flood, FLOOD_BYTES, FLOOD_SEED);
	fill_pattern(up, per_up * UPS, 5);

	uint32_t dsid, usid[UPS];
	CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_flood_port, &dsid), 0);
	for (int i = 0; i < UPS; i++) CHECK_EQ(hw_client_open(c, HW_STREAM_TCP, "127.0.0.1", g_echo_port, &usid[i]), 0);
	size_t sent[UPS] = {0}, got[UPS] = {0}, dgot = 0;
	int down_closed = 0;
	uint64_t deadline = hw_now_ms() + 30000;
	for (;;) {
		int done = down_closed;
		for (int i = 0; i < UPS; i++) done = done && got[i] == per_up;
		if (done) break;
		CHECK(hw_now_ms() < deadline, "stalled: download %zu, echoes %zu and %zu", dgot, got[0], got[1]);
		int progressed = 0;
		for (int i = 0; i < UPS; i++) {
			uint32_t w = 0;
			CHECK_EQ(hw_client_window(c, usid[i], &w), 0);
			// At most 4 MiB unanswered per stream, as a client minding its buffers would.
			if (w == 0 || sent[i] == per_up || sent[i] - got[i] >= 4u * 1024 * 1024) continue;
			size_t n = per_up - sent[i] < PKT ? per_up - sent[i] : PKT;
			CHECK_EQ(hw_client_send(c, usid[i], up + per_up * (size_t)i + sent[i], n), 0);
			sent[i] += n;
			progressed = 1;
		}
		hw_client_event ev;
		int r;
		while ((r = hw_client_poll(c, progressed ? 0 : 50, &ev)) > 0) {
			if (ev.type == HW_CEV_DATA && ev.stream_id == dsid) {
				CHECK(dgot + ev.len <= FLOOD_BYTES, "download overran");
				memcpy(down + dgot, ev.data, ev.len);
				dgot += ev.len;
			} else if (ev.type == HW_CEV_DATA) {
				int i = ev.stream_id == usid[0] ? 0 : 1;
				CHECK(ev.stream_id == usid[i], "data for stream %u", ev.stream_id);
				CHECK(got[i] + ev.len <= per_up, "echo overran");
				memcpy(back + per_up * (size_t)i + got[i], ev.data, ev.len);
				got[i] += ev.len;
			} else if (ev.type == HW_CEV_CLOSE) {
				CHECK(ev.stream_id == dsid, "stream %u closed (reason %u)", ev.stream_id, ev.reason);
				CHECK_EQ(ev.reason, HW_CLOSE_VOLUNTARY);
				down_closed = 1;
			}
			if (ev.type != HW_CEV_CONTINUE) break; // back to sending
		}
		CHECK(r >= 0, "poll: %d", r);
	}
	CHECK_EQ(dgot, (size_t)FLOOD_BYTES);
	CHECK(memcmp(down, flood, FLOOD_BYTES) == 0, "the download arrived intact");
	CHECK(memcmp(back, up, per_up * UPS) == 0, "the echoes arrived intact");
	free(flood);
	free(up);
	free(back);
	free(down);
	hw_client_free(c);
	hw_server_free(s);
}

int main(void) {
	hw_log_set_level(HW_LOG_ERROR);
	start_service(echo_main, &g_echo_port);
	start_service(blast_main, &g_blast_port);
	start_service(big_main, &g_big_port);
	start_service(flood_main, &g_flood_port);
	RUN(test_data_before_connect_completes);
	RUN(test_egress_frames_within_max_message);
	RUN(test_egress_frames_capped);
	RUN(test_pipe_payloads_after_close);
	RUN(test_slow_client_backpressure);
	RUN(test_ingress_window_stalled_upstream);
	RUN(test_confirm_window_in_flight);
	RUN(test_window_fills_queue_exactly);
	RUN(test_conn_queue_pauses_reads);
	RUN(test_upload_window);
	RUN(test_continue_ahead_of_download);
	RUN(test_continue_behind_own_download);
	RUN(test_frame_cap_follows_busy);
	RUN(test_read_budget_yields_to_upload);
	RUN(test_download_beside_echoed_uploads);
	RUN(test_udp_batch_frame_walk);
	return 0;
}
