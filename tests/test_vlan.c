/*
 * The virtual LAN (INFO 0xE6, docs/extensions.md): a real server on two workers, so bridges cross
 * threads, and a raw Wisp v2 client written here, so every byte on the wire is the test's.
 */
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/net.h"
#include "holywisp/server.h"
#include "holywisp/sys.h"
#include "holywisp/wisp.h"
#include "holywisp/ws.h"

#include "test.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/socket.h>

#define WINDOW (1u << 20) // the stream-credit window each client names

// ---------------------------------------------------------------------------------- raw client

typedef struct {
	uint8_t *p;
	size_t len;
} pkt;

typedef struct {
	int fd;
	pkt q[512];
	int nq;
	hw_wisp_info server;
	uint8_t rx[1 << 20];
	size_t rx_len;
} vc;

static void sleep_ms(int ms) {
	usleep((useconds_t)ms * 1000);
}

static void vc_send_frame(vc *c, const uint8_t *payload, size_t len) {
	static const uint8_t mask[4] = {0x5a, 0x1c, 0x33, 0x81};
	uint8_t *f = malloc(len + HW_WS_MAX_HEADER);
	CHECK(f != NULL, "oom");
	size_t h = hw_ws_write_header(f, 1, HW_WS_BINARY, len, mask);
	memcpy(f + h, payload, len);
	hw_ws_mask(f + h, len, mask, 0);
	size_t off = 0;
	while (off < h + len) {
		ssize_t n = send(c->fd, f + off, h + len - off, HW_MSG_NOSIGNAL);
		if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
			struct pollfd pfd = {.fd = c->fd, .events = POLLOUT};
			poll(&pfd, 1, 1000);
			continue;
		}
		CHECK(n > 0, "send: %s", strerror(errno));
		off += (size_t)n;
	}
	free(f);
}

// Reads whatever has arrived (waiting up to timeout_ms for something) and queues every whole
// server frame's payload. 0 on progress or timeout, -1 when the socket closed.
static int vc_pump(vc *c, int timeout_ms) {
	struct pollfd pfd = {.fd = c->fd, .events = POLLIN};
	if (poll(&pfd, 1, timeout_ms) <= 0) return 0;
	ssize_t n = recv(c->fd, c->rx + c->rx_len, sizeof(c->rx) - c->rx_len, 0);
	if (n <= 0) return -1;
	c->rx_len += (size_t)n;
	for (;;) {
		if (c->rx_len < 2) break;
		size_t len = c->rx[1] & 0x7f, h = 2;
		if (len == 126) {
			if (c->rx_len < 4) break;
			len = (size_t)c->rx[2] << 8 | c->rx[3];
			h = 4;
		} else if (len == 127) {
			if (c->rx_len < 10) break;
			len = 0;
			for (int i = 0; i < 8; i++) len = len << 8 | c->rx[2 + i];
			h = 10;
		}
		if (c->rx_len < h + len) break;
		if ((c->rx[0] & 0x0f) == HW_WS_BINARY) {
			CHECK(c->nq < (int)HW_ARRAY_LEN(c->q), "packet queue full");
			c->q[c->nq].p = malloc(len ? len : 1);
			CHECK(c->q[c->nq].p != NULL, "oom");
			memcpy(c->q[c->nq].p, c->rx + h, len);
			c->q[c->nq].len = len;
			c->nq++;
		}
		memmove(c->rx, c->rx + h + len, c->rx_len - h - len);
		c->rx_len -= h + len;
	}
	return 0;
}

typedef int (*pkt_match)(const hw_wisp_packet *p, uint32_t arg);

// The first queued packet that matches, taken off the queue into *out (its payload is the
// returned buffer's, freed by the caller). NULL when none came in timeout_ms.
static uint8_t *vc_wait(vc *c, pkt_match match, uint32_t arg, hw_wisp_packet *out, int timeout_ms) {
	uint64_t end = hw_now_ms() + (uint64_t)timeout_ms;
	for (;;) {
		for (int i = 0; i < c->nq; i++) {
			hw_wisp_packet p;
			if (hw_wisp_parse(c->q[i].p, c->q[i].len, &p) != 0) continue;
			if (!match(&p, arg)) continue;
			uint8_t *buf = c->q[i].p;
			memmove(&c->q[i], &c->q[i + 1], (size_t)(c->nq - i - 1) * sizeof(c->q[0]));
			c->nq--;
			hw_wisp_parse(buf, p.payload_len + HW_WISP_HEADER_LEN, out);
			return buf;
		}
		uint64_t now = hw_now_ms();
		if (now >= end) return NULL;
		if (vc_pump(c, (int)(end - now)) < 0) return NULL;
	}
}

static int m_vlan_op(const hw_wisp_packet *p, uint32_t op) {
	return p->type == HW_WISP_VLAN && p->payload_len >= 1 && p->payload[0] == op;
}
static int m_close(const hw_wisp_packet *p, uint32_t sid) {
	return p->type == HW_WISP_CLOSE && p->stream_id == sid;
}
static int m_data(const hw_wisp_packet *p, uint32_t sid) {
	return p->type == HW_WISP_DATA && p->stream_id == sid;
}
static int m_info(const hw_wisp_packet *p, uint32_t unused) {
	return p->type == HW_WISP_INFO;
}
static int m_continue(const hw_wisp_packet *p, uint32_t sid) {
	return p->type == HW_WISP_CONTINUE && p->stream_id == sid;
}
static int m_up_credit(const hw_wisp_packet *p, uint32_t sid) {
	return p->type == HW_WISP_UPLOAD_CREDIT && p->stream_id == sid && p->payload_len >= 8;
}

// Connects, upgrades as v2, reads the server's INFO and answers with credit, upload credit,
// stream-confirm and (when vlan) 0xE6 with UDP.
static vc *vc_open(hw_server *s, int vlan) {
	vc *c = calloc(1, sizeof(*c));
	CHECK(c != NULL, "oom");
	c->fd = hw_connect_tcp("127.0.0.1", hw_server_port(s), 3000);
	CHECK(c->fd >= 0, "connect");
	const char *req = "GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
	                  "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n"
	                  "Sec-WebSocket-Protocol: wisp-v2\r\n\r\n";
	CHECK_EQ(send(c->fd, req, strlen(req), HW_MSG_NOSIGNAL), (ssize_t)strlen(req));
	char head[1024];
	size_t got = 0;
	while (got + 1 < sizeof(head)) {
		struct pollfd pfd = {.fd = c->fd, .events = POLLIN};
		CHECK(poll(&pfd, 1, 3000) > 0, "upgrade answer");
		CHECK(recv(c->fd, head + got, 1, 0) == 1, "upgrade answer");
		got++;
		if (got >= 4 && memcmp(head + got - 4, "\r\n\r\n", 4) == 0) break;
	}
	head[got] = '\0';
	CHECK(strncmp(head, "HTTP/1.1 101", 12) == 0, "status: %.20s", head);
	hw_wisp_packet p;
	uint8_t *buf = vc_wait(c, m_info, 0, &p, 3000);
	CHECK(buf != NULL, "server INFO");
	CHECK_EQ(hw_wisp_parse_info(&p, &c->server), 0);
	free(buf);
	uint8_t out[128];
	size_t n = hw_wisp_build_info(out, HW_WISP_MAJOR, HW_WISP_MINOR);
	uint8_t win[4];
	hw_put_le32(win, WINDOW);
	n += hw_wisp_build_extension(out + n, sizeof(out) - n, HW_EXT_CREDIT, win, 4);
	n += hw_wisp_build_extension(out + n, sizeof(out) - n, HW_EXT_UPLOAD_CREDIT, NULL, 0);
	n += hw_wisp_build_extension(out + n, sizeof(out) - n, HW_EXT_STREAM_CONFIRM, NULL, 0);
	if (vlan) {
		uint8_t meta[2] = {HW_VLAN_VERSION, HW_VLAN_FLAG_UDP};
		n += hw_wisp_build_extension(out + n, sizeof(out) - n, HW_EXT_VLAN, meta, 2);
	}
	vc_send_frame(c, out, n);
	buf = vc_wait(c, m_continue, 0, &p, 3000);
	CHECK(buf != NULL, "stream-0 CONTINUE");
	free(buf);
	return c;
}

static void vc_free(vc *c) {
	close(c->fd);
	for (int i = 0; i < c->nq; i++) free(c->q[i].p);
	free(c);
}

static void vc_op(vc *c, uint32_t sid, uint8_t op, const void *body, size_t len) {
	uint8_t out[2048];
	size_t n = hw_wisp_build_vlan(out, sizeof(out), sid, op, body, len);
	CHECK(n > 0, "vlan packet");
	vc_send_frame(c, out, n);
}

static void vc_connect(vc *c, uint32_t sid, uint8_t type, uint32_t vip, uint16_t port) {
	char host[16];
	snprintf(host, sizeof(host), "%u.%u.%u.%u", vip >> 24, (vip >> 16) & 255, (vip >> 8) & 255, vip & 255);
	uint8_t out[64];
	size_t n = hw_wisp_build_connect(out, sizeof(out), sid, type, port, host, strlen(host));
	vc_send_frame(c, out, n);
}

static void vc_data(vc *c, uint32_t sid, const void *data, size_t len) {
	uint8_t *out = malloc(HW_WISP_HEADER_LEN + len);
	CHECK(out != NULL, "oom");
	hw_wisp_write_header(out, HW_WISP_DATA, sid);
	memcpy(out + HW_WISP_HEADER_LEN, data, len);
	vc_send_frame(c, out, HW_WISP_HEADER_LEN + len);
	free(out);
}

static void vc_credit(vc *c, uint32_t sid, uint64_t limit) {
	uint8_t out[HW_WISP_HEADER_LEN + 8];
	vc_send_frame(c, out, hw_wisp_build_credit(out, sid, limit));
}

static void vc_close(vc *c, uint32_t sid, uint8_t reason) {
	uint8_t out[HW_WISP_HEADER_LEN + 1];
	vc_send_frame(c, out, hw_wisp_build_close(out, sid, reason));
}

static uint32_t be32(const uint8_t *p) {
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

typedef struct {
	uint32_t vip, member_id;
	uint8_t player_id[8];
} assign;

// A length byte, then the bytes (no NUL on the wire).
static void put_str(uint8_t *out, size_t *n, const char *str) {
	size_t len = strlen(str);
	out[(*n)++] = (uint8_t)len;
	for (size_t i = 0; i < len; i++) out[(*n)++] = (uint8_t)str[i];
}

// JOIN and its answer: ASSIGN, then the snapshot up to SYNCED (left queued for the caller's
// checks except SYNCED itself). 0, or the REFUSED reason.
static int vc_join(vc *c, const char *room, const char *name, const uint8_t key[16], assign *a) {
	memset(a, 0, sizeof(*a));
	uint8_t body[128];
	size_t n = 0;
	put_str(body, &n, room);
	put_str(body, &n, name);
	static const uint8_t zero[16] = {0};
	memcpy(body + n, key ? key : zero, 16);
	n += 16;
	vc_op(c, 0, HW_VLAN_JOIN, body, n);
	uint64_t end = hw_now_ms() + 3000;
	for (;;) {
		hw_wisp_packet p;
		uint8_t *buf = vc_wait(c, m_vlan_op, HW_VLAN_ASSIGN, &p, 50);
		if (buf) {
			CHECK_EQ(p.payload_len, (size_t)1 + 18);
			a->vip = be32(p.payload + 1);
			a->member_id = hw_le32(p.payload + 5);
			memcpy(a->player_id, p.payload + 9, 8);
			free(buf);
			buf = vc_wait(c, m_vlan_op, HW_VLAN_SYNCED, &p, 3000);
			CHECK(buf != NULL, "SYNCED");
			free(buf);
			return 0;
		}
		buf = vc_wait(c, m_vlan_op, HW_VLAN_REFUSED, &p, 50);
		if (buf) {
			CHECK_EQ(p.payload[1], HW_VLAN_JOIN);
			int r = p.payload[2];
			free(buf);
			return r;
		}
		CHECK(hw_now_ms() < end, "no answer to JOIN");
	}
}

static void vc_listen(vc *c, uint8_t proto, uint16_t port) {
	uint8_t body[3] = {proto, (uint8_t)port, (uint8_t)(port >> 8)};
	vc_op(c, 0, HW_VLAN_LISTEN, body, 3);
}

// The next ACCEPT: its stream id, and the addresses.
static uint32_t vc_accept(vc *c, uint32_t *src_vip, uint16_t *src_port, uint32_t *dst_vip, uint16_t *dst_port) {
	hw_wisp_packet p;
	uint8_t *buf = vc_wait(c, m_vlan_op, HW_VLAN_ACCEPT, &p, 3000);
	CHECK(buf != NULL, "ACCEPT");
	CHECK_EQ(p.payload_len, (size_t)1 + 13);
	uint32_t sid = p.stream_id;
	if (src_vip) *src_vip = be32(p.payload + 2);
	if (src_port) *src_port = hw_le16(p.payload + 6);
	if (dst_vip) *dst_vip = be32(p.payload + 8);
	if (dst_port) *dst_port = hw_le16(p.payload + 12);
	free(buf);
	CHECK(sid & HW_VLAN_SERVER_ID, "server stream id %08x", sid);
	return sid;
}

static uint8_t vc_wait_close(vc *c, uint32_t sid) {
	hw_wisp_packet p;
	uint8_t *buf = vc_wait(c, m_close, sid, &p, 3000);
	CHECK(buf != NULL, "CLOSE for %u", sid);
	uint8_t r = p.payload_len ? p.payload[0] : 0;
	free(buf);
	return r;
}

// ---------------------------------------------------------------------------------- server

static hw_server *start_vlan(int vlan) {
	hw_server_config cfg;
	hw_server_config_defaults(&cfg);
	snprintf(cfg.host, sizeof(cfg.host), "127.0.0.1");
	cfg.port = 0;
	cfg.workers = 2;
	cfg.reputation_enabled = 0;
	cfg.flood.enabled = 0;
	cfg.log_level = HW_LOG_ERROR;
	cfg.vlan = vlan;
	snprintf(cfg.vlan_id_secret, sizeof(cfg.vlan_id_secret), "a test secret of enough length");
	hw_server *s = hw_server_new(&cfg);
	CHECK(s != NULL, "server");
	CHECK_EQ(hw_server_start(s), 0);
	return s;
}

// Nothing of the vLAN left once the clients are gone, then the server goes.
static void stop(hw_server *s) {
	hw_server_stats st;
	uint64_t end = hw_now_ms() + 5000;
	do {
		sleep_ms(20);
		hw_server_stats_get(s, &st);
	} while ((st.vlan_members || st.vlan_streams || st.connections_active) && hw_now_ms() < end);
	CHECK_EQ(st.vlan_members, 0);
	CHECK_EQ(st.vlan_streams, 0);
	hw_server_free(s);
}

// ---------------------------------------------------------------------------------- cases

// Offered only with vlan on; without it named back, a vLAN address is an ordinary private one.
static void test_not_negotiated(void) {
	hw_server *s = start_vlan(0);
	vc *c = vc_open(s, 0);
	CHECK(!c->server.has_vlan, "offered with vlan off");
	vc_free(c);
	hw_server_free(s);

	s = start_vlan(1);
	c = vc_open(s, 0);
	CHECK(c->server.has_vlan && c->server.has_vlan_prefix, "offered");
	CHECK_EQ(c->server.vlan_prefix, 0x0A420000u);
	CHECK_EQ(c->server.vlan_prefix_len, 16);
	vc_connect(c, 1, HW_STREAM_TCP, 0x0A420005u, 80);
	CHECK_EQ(vc_wait_close(c, 1), HW_CLOSE_BLOCKED);
	vc_free(c);
	// Named back but not joined: still refused, and nothing is dialled.
	c = vc_open(s, 1);
	vc_connect(c, 3, HW_STREAM_TCP, 0x0A420005u, 80);
	CHECK_EQ(vc_wait_close(c, 3), HW_CLOSE_BLOCKED);
	vc_free(c);
	stop(s);
}

// Two members see each other: the snapshot, then pushes.
static void test_join_and_peers(void) {
	hw_server *s = start_vlan(1);
	vc *a = vc_open(s, 1), *b = vc_open(s, 1);
	uint8_t ka[16], kb[16];
	memset(ka, 0xa1, 16);
	memset(kb, 0xb2, 16);
	assign aa, ab;
	CHECK_EQ(vc_join(a, "", "alice", ka, &aa), 0);
	CHECK_EQ(aa.vip & 0xFFFF0000u, 0x0A420000u);
	CHECK(aa.vip != 0x0A420000u && aa.vip != 0x0A42FFFFu, "vip %08x", aa.vip);
	CHECK_EQ(vc_join(b, "", "bob", kb, &ab), 0);
	CHECK(aa.vip != ab.vip, "two members, one address");
	hw_wisp_packet p;
	// b's snapshot named alice; a heard of bob.
	uint8_t *buf = vc_wait(b, m_vlan_op, HW_VLAN_PEER, &p, 3000);
	CHECK(buf != NULL, "PEER alice");
	CHECK_EQ(p.payload[1], 1);
	CHECK_EQ(be32(p.payload + 6), aa.vip);
	CHECK(memcmp(p.payload + 19, "alice", 5) == 0, "name");
	free(buf);
	buf = vc_wait(a, m_vlan_op, HW_VLAN_PEER, &p, 3000);
	CHECK(buf != NULL, "PEER bob");
	CHECK_EQ(be32(p.payload + 6), ab.vip);
	free(buf);
	// A service, pushed to both.
	uint8_t svc[64];
	size_t n = 0;
	hw_put_le16(svc, 1);
	n += 2;
	svc[n++] = HW_STREAM_TCP;
	hw_put_le16(svc + n, 25565);
	n += 2;
	put_str(svc, &n, "world");
	hw_put_le16(svc + n, 4);
	n += 2;
	static const uint8_t txt[4] = {3, 'v', '=', '1'}; // one DNS-SD entry, "v=1"
	memcpy(svc + n, txt, sizeof(txt));
	n += 4;
	vc_op(a, 0, HW_VLAN_ANNOUNCE, svc, n);
	buf = vc_wait(b, m_vlan_op, HW_VLAN_SERVICE, &p, 3000);
	CHECK(buf != NULL, "SERVICE");
	CHECK_EQ(p.payload[1], 1);
	CHECK_EQ(hw_le32(p.payload + 2), aa.member_id);
	free(buf);
	// Leaving: the other hears PEER 0 (and the service's withdrawal).
	vc_op(a, 0, HW_VLAN_LEAVE, NULL, 0);
	buf = vc_wait(b, m_vlan_op, HW_VLAN_PEER, &p, 3000);
	CHECK(buf != NULL, "PEER gone");
	CHECK_EQ(p.payload[1], 0);
	free(buf);
	vc_free(a);
	vc_free(b);
	stop(s);
}

// A TCP stream between two members, both ways, more than a window, in order; then closes.
static void test_tcp_bridge(void) {
	hw_server *s = start_vlan(1);
	vc *a = vc_open(s, 1), *b = vc_open(s, 1);
	assign aa, ab;
	CHECK_EQ(vc_join(a, "game", "host", NULL, &aa), 0);
	CHECK_EQ(vc_join(b, "game", "player", NULL, &ab), 0);
	vc_listen(a, HW_STREAM_TCP, 25565);
	sleep_ms(50);
	vc_connect(b, 1, HW_STREAM_TCP, aa.vip, 25565);
	uint32_t src;
	uint16_t sport, dport;
	uint32_t sid = vc_accept(a, &src, &sport, NULL, &dport);
	CHECK_EQ(src, ab.vip);
	CHECK_EQ(dport, 25565);
	CHECK(sport >= 49152, "source port %u", sport);
	hw_wisp_packet p;
	uint8_t *buf = vc_wait(b, m_continue, 1, &p, 3000);
	CHECK(buf != NULL, "the connector's stream is confirmed");
	free(buf);
	vc_data(b, 1, "hello", 5);
	buf = vc_wait(a, m_data, sid, &p, 3000);
	CHECK(buf != NULL && p.payload_len == 5 && memcmp(p.payload, "hello", 5) == 0, "hello across");
	free(buf);
	vc_data(a, sid, "world!", 6);
	buf = vc_wait(b, m_data, 1, &p, 3000);
	CHECK(buf != NULL && p.payload_len == 6 && memcmp(p.payload, "world!", 6) == 0, "world back");
	free(buf);

	// 3 MiB from b, three of a's windows: a grants credit as it reads, b sends as UPLOAD_CREDIT allows.
	enum {
		TOTAL = 3 << 20,
		CHUNK = 60000
	};
	static uint8_t blob[TOTAL];
	for (size_t i = 0; i < TOTAL; i++) blob[i] = (uint8_t)(i * 2654435761u >> 24);
	size_t sent = 5, got = 0; // b already sent 5 bytes
	uint64_t up_limit = b->server.upload_window;
	uint64_t credit_a = WINDOW;
	uint64_t end = hw_now_ms() + 20000;
	while (got < TOTAL) {
		CHECK(hw_now_ms() < end, "stalled: sent %zu got %zu", sent - 5, got);
		while (sent - 5 < TOTAL && sent < up_limit) {
			size_t n = TOTAL - (sent - 5) < CHUNK ? TOTAL - (sent - 5) : CHUNK;
			vc_data(b, 1, blob + sent - 5, n);
			sent += n;
		}
		vc_pump(a, 20);
		vc_pump(b, 0);
		while ((buf = vc_wait(a, m_data, sid, &p, 0))) {
			CHECK(got + p.payload_len <= TOTAL, "overrun");
			CHECK(memcmp(p.payload, blob + got, p.payload_len) == 0, "bytes at %zu", got);
			got += p.payload_len;
			free(buf);
		}
		if (got + 6 + WINDOW / 2 > credit_a) { // a's client reads and grants (6: "world!" was a's own)
			credit_a = got + WINDOW;
			vc_credit(a, sid, credit_a);
		}
		hw_wisp_packet up;
		while ((buf = vc_wait(b, m_up_credit, 1, &up, 0))) {
			uint64_t l = hw_le64(up.payload);
			if (l > up_limit) up_limit = l;
			free(buf);
		}
	}
	vc_close(b, 1, HW_CLOSE_VOLUNTARY);
	CHECK_EQ(vc_wait_close(a, sid), HW_CLOSE_VOLUNTARY);
	vc_free(a);
	vc_free(b);
	stop(s);
}

// Where a CONNECT inside the prefix is refused, and the server's stream ids are its own.
static void test_refusals(void) {
	hw_server *s = start_vlan(1);
	vc *a = vc_open(s, 1), *b = vc_open(s, 1);
	assign aa, ab;
	CHECK_EQ(vc_join(a, "r", "a", NULL, &aa), 0);
	CHECK_EQ(vc_join(b, "r", "b", NULL, &ab), 0);
	uint32_t nobody = aa.vip == 0x0A420001u || ab.vip == 0x0A420001u ? 0x0A420002u : 0x0A420001u;
	if (nobody == aa.vip || nobody == ab.vip) nobody = 0x0A420003u;
	vc_connect(b, 1, HW_STREAM_TCP, nobody, 80);
	CHECK_EQ(vc_wait_close(b, 1), HW_CLOSE_UNREACHABLE);
	vc_connect(b, 3, HW_STREAM_TCP, aa.vip, 80);
	CHECK_EQ(vc_wait_close(b, 3), HW_CLOSE_REFUSED);
	vc_connect(b, 5, HW_STREAM_UDP, aa.vip, 80);
	CHECK_EQ(vc_wait_close(b, 5), HW_CLOSE_UNREACHABLE);
	vc_connect(b, 0x80000007u, HW_STREAM_TCP, aa.vip, 80);
	CHECK_EQ(vc_wait_close(b, 0x80000007u), HW_CLOSE_INVALID_INFO);
	vc_connect(b, 9, HW_STREAM_TCP, 0xFFFFFFFFu, 80); // broadcast is UDP's
	CHECK_EQ(vc_wait_close(b, 9), HW_CLOSE_INVALID_INFO);
	// A JOIN while in a room, and an owner op from a member of the lobby.
	hw_wisp_packet p;
	assign x;
	CHECK_EQ(vc_join(b, "other", "b", NULL, &x), HW_CLOSE_INVALID_INFO);
	vc_op(b, 0, HW_VLAN_CLOSE_ROOM, NULL, 0);
	uint8_t *buf = vc_wait(b, m_vlan_op, HW_VLAN_REFUSED, &p, 3000);
	CHECK(buf != NULL && p.payload[1] == HW_VLAN_CLOSE_ROOM && p.payload[2] == HW_CLOSE_INVALID_INFO, "not the owner");
	free(buf);
	vc_free(a);
	vc_free(b);
	stop(s);
}

// UDP to a member, and a broadcast whose answer comes back with the answerer's address.
static void test_udp_and_broadcast(void) {
	hw_server *s = start_vlan(1);
	vc *a = vc_open(s, 1), *b = vc_open(s, 1);
	assign aa, ab;
	CHECK_EQ(vc_join(a, "", "server", NULL, &aa), 0);
	CHECK_EQ(vc_join(b, "", "phone", NULL, &ab), 0);
	vc_listen(a, HW_STREAM_UDP, 19132);
	sleep_ms(50);
	// RakNet discovery: b pings 255.255.255.255:19132, a answers.
	vc_connect(b, 1, HW_STREAM_UDP, 0xFFFFFFFFu, 19132);
	vc_data(b, 1, "ping", 4);
	uint32_t src, dst;
	uint16_t sport, dport;
	uint32_t sid = vc_accept(a, &src, &sport, &dst, &dport);
	CHECK_EQ(src, ab.vip);
	CHECK_EQ(dst, 0xFFFFFFFFu);
	CHECK_EQ(dport, 19132);
	hw_wisp_packet p;
	uint8_t *buf = vc_wait(a, m_data, sid, &p, 3000);
	CHECK(buf != NULL && p.payload_len == 4 && memcmp(p.payload, "ping", 4) == 0, "ping across");
	free(buf);
	vc_data(a, sid, "pong", 4);
	buf = vc_wait(b, m_data, 1, &p, 3000);
	CHECK(buf != NULL && p.payload_len == 10, "pong with an address");
	CHECK_EQ(be32(p.payload), aa.vip);
	CHECK_EQ(hw_le16(p.payload + 4), 19132);
	CHECK(memcmp(p.payload + 6, "pong", 4) == 0, "pong");
	free(buf);
	// The second ping reuses a's stream.
	vc_data(b, 1, "ping2", 5);
	buf = vc_wait(a, m_data, sid, &p, 3000);
	CHECK(buf != NULL && p.payload_len == 5, "second ping on the same stream");
	free(buf);
	// Unicast: b to a's vIP.
	vc_connect(b, 3, HW_STREAM_UDP, aa.vip, 19132);
	vc_data(b, 3, "join", 4);
	uint32_t sid2 = vc_accept(a, NULL, NULL, &dst, NULL);
	CHECK_EQ(dst, aa.vip);
	buf = vc_wait(a, m_data, sid2, &p, 3000);
	CHECK(buf != NULL && p.payload_len == 4, "unicast datagram");
	free(buf);
	vc_data(a, sid2, "ok", 2);
	buf = vc_wait(b, m_data, 3, &p, 3000);
	CHECK(buf != NULL && p.payload_len == 2 && memcmp(p.payload, "ok", 2) == 0, "unicast answer, no address");
	free(buf);
	// Closing the broadcast stream closes what it opened.
	vc_close(b, 1, HW_CLOSE_VOLUNTARY);
	CHECK_EQ(vc_wait_close(a, sid), HW_CLOSE_VOLUNTARY);
	vc_free(a);
	vc_free(b);
	stop(s);
}

// The same key gets the same vIP back after a reconnect, and takes over a live connection.
static void test_resume_and_takeover(void) {
	hw_server *s = start_vlan(1);
	uint8_t key[16];
	memset(key, 0x42, 16);
	vc *a = vc_open(s, 1);
	vc *other = vc_open(s, 1); // keeps the room alive
	assign first, again, third, o;
	CHECK_EQ(vc_join(other, "keep", "o", NULL, &o), 0);
	CHECK_EQ(vc_join(a, "keep", "me", key, &first), 0);
	vc_free(a);
	hw_server_stats st;
	uint64_t end = hw_now_ms() + 3000;
	do {
		sleep_ms(20);
		hw_server_stats_get(s, &st);
	} while (st.vlan_members != 1 && hw_now_ms() < end);
	a = vc_open(s, 1);
	CHECK_EQ(vc_join(a, "keep", "me", key, &again), 0);
	CHECK_EQ(again.vip, first.vip);
	CHECK(memcmp(again.player_id, first.player_id, 8) == 0, "player id");
	vc *a2 = vc_open(s, 1);
	CHECK_EQ(vc_join(a2, "keep", "me", key, &third), 0);
	CHECK_EQ(third.vip, first.vip);
	hw_wisp_packet p;
	uint8_t *buf = vc_wait(a, m_vlan_op, HW_VLAN_LEFT, &p, 3000);
	CHECK(buf != NULL && p.payload[1] == 0x01, "the older connection is told");
	free(buf);
	vc_free(a);
	vc_free(a2);
	vc_free(other);
	stop(s);
}

// The owner's whitelist, a kick, and closing the room.
static void test_owner(void) {
	hw_server *s = start_vlan(1);
	uint8_t ko[16], kp[16], kq[16];
	memset(ko, 1, 16);
	memset(kp, 2, 16);
	memset(kq, 3, 16);
	vc *o = vc_open(s, 1), *pl = vc_open(s, 1), *q = vc_open(s, 1);
	assign ao, ap, aq;
	CHECK_EQ(vc_join(o, "castle", "owner", ko, &ao), 0);
	hw_wisp_packet p;
	uint8_t *buf = vc_wait(o, m_vlan_op, HW_VLAN_ROOM, &p, 3000);
	CHECK(buf != NULL && hw_le32(p.payload + 2) == ao.member_id, "the maker owns it");
	free(buf);
	CHECK_EQ(vc_join(pl, "castle", "p", kp, &ap), 0);
	uint8_t flags = HW_VLAN_ROOM_WHITELIST;
	vc_op(o, 0, HW_VLAN_ROOM_SET, &flags, 1);
	sleep_ms(50);
	CHECK_EQ(vc_join(q, "castle", "q", kq, &aq), HW_CLOSE_BLOCKED);
	// The owner allows q's player id: q learns it from its own ASSIGN elsewhere (the lobby).
	assign lob;
	CHECK_EQ(vc_join(q, "", "q", kq, &lob), 0);
	vc_op(q, 0, HW_VLAN_LEAVE, NULL, 0);
	vc_op(o, 0, HW_VLAN_ALLOW, lob.player_id, 8);
	sleep_ms(50);
	CHECK_EQ(vc_join(q, "castle", "q", kq, &aq), 0);
	uint8_t kick[4];
	hw_put_le32(kick, ap.member_id);
	vc_op(o, 0, HW_VLAN_KICK, kick, 4);
	buf = vc_wait(pl, m_vlan_op, HW_VLAN_LEFT, &p, 3000);
	CHECK(buf != NULL && p.payload[1] == HW_CLOSE_BLOCKED, "kicked");
	free(buf);
	vc_op(o, 0, HW_VLAN_CLOSE_ROOM, NULL, 0);
	buf = vc_wait(q, m_vlan_op, HW_VLAN_LEFT, &p, 3000);
	CHECK(buf != NULL && p.payload[1] == HW_CLOSE_VOLUNTARY, "room closed");
	free(buf);
	vc_free(o);
	vc_free(pl);
	vc_free(q);
	stop(s);
}

int main(void) {
	hw_log_set_level(HW_LOG_ERROR);
	RUN(test_not_negotiated);
	RUN(test_join_and_peers);
	RUN(test_tcp_bridge);
	RUN(test_refusals);
	RUN(test_udp_and_broadcast);
	RUN(test_resume_and_takeover);
	RUN(test_owner);
	return 0;
}
