/*
 * holywisp/client.h implementation. Blocking, single-threaded; see the header for the model.
 */
#include "holywisp/client.h"

#include "holywisp/base64.h"
#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/net.h"
#include "holywisp/sys.h"
#include "holywisp/webtransport.h"
#include "holywisp/wisp.h"
#include "holywisp/ws.h"

#include "wt_client.h"

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CLIENT_READ_CHUNK   (256 * 1024) // the room a read has at least: two of the server's 128 KiB frames
#define CLIENT_QUEUE_BYTES  ((size_t)32 * 1024 * 1024) // default opts.max_queue_bytes
#define CLIENT_QUEUE_EVENTS ((size_t)65536)            // default opts.max_queue_events
#define CLIENT_ERR_EXCERPT  64                         // bytes of a bad upgrade response quoted in the error
#define CLIENT_USER_MAX     255                        // the password extension carries the user's length in a u8
#define CLIENT_PASS_MAX     127
#define CLIENT_HOST_MAX     HW_WISP_HOST_MAX // the longest hostname a server takes in a CONNECT
#define CLIENT_STACK_FRAME  256              // small frames avoid touching sbuf
#define CLIENT_QFREE_MAX    64               // recycled zero-payload qevent nodes
#define CLIENT_QFREE_DATA   32               // recycled payload-carrying qevent nodes
#define CLIENT_QFREE_DCAP   (256 * 1024)     // max recycled payload buffer size
#define CLIENT_QFREE_DBYTES (1024 * 1024)    // total byte cap across recycled payload nodes
#define CLIENT_WQ_COALESCE  (64 * 1024)      // coalesce send_all behind a small wq tail into one send()
#define TIMER_FOREVER       UINT64_MAX

typedef struct cstream {
	uint32_t id;
	uint8_t type;
	uint32_t remaining;
	int lane; // WebTransport: the lane its CONNECT went on, which all its packets take
	// Stream credit: DATA bytes handed to the caller, what that was at the last grant (the server
	// may send up to it plus the window), and whether that grant could not go out yet (owed).
	uint64_t taken;
	uint64_t granted_at;
	int owed;
	// Upload credit: DATA payload bytes sent on the stream, and the most the server lets it have
	// sent before the next DATA starts; up_limit 0 when the stream is paced by CONTINUE instead.
	uint64_t up_sent;
	uint64_t up_limit;
} cstream;

typedef struct qevent {
	hw_client_event ev;
	size_t size; // bytes charged to the queue budget
	size_t cap;  // usable bytes trailing this struct (single allocation)
	struct qevent *next;
} qevent;

// One per public call: when the call has to return, and whether it has read the socket yet. Every
// wait inside the call runs against the same deadline, so nothing the server sends can restart it.
// A call whose time is up is still owed one read (a zero timeout must drain a readable socket, not
// report it idle) and gets none after that.
typedef struct ctimer {
	uint64_t deadline; // on the hw_now_ms() clock; TIMER_FOREVER never comes
	int has_read;
} ctimer;

struct hw_client {
	int fd;     // the WebSocket's TCP socket; -1 over WebTransport
	hw_wtc *wt; // the WebTransport session, NULL on a WebSocket
	int closed;
	int is_v2;
	int server_udp;
	int server_confirm;   // the server's INFO offers stream-open confirmation
	uint32_t max_streams; // the server's stream limit (0xE3), 0 for none or none known
	int server_lanes;     // WebTransport: the lanes the server's INFO offers, 0 for none
	int lanes;            // the lanes open, lane 0 included
	int authenticated;    // the password extension went out and the server completed the handshake
	int timeout_ms;       // opts.timeout_ms: the longest a send waits for a CONTINUE
	uint32_t buffer_size;
	uint32_t credit;    // stream credit's window, 0 when off
	int credit_manual;  // opts.credit_manual: no grants but the caller's
	int credit_owed;    // a stream has a grant that could not be sent at once (credit_flush)
	uint32_t up_window; // upload credit's initial window, 0 when off
	int up_granted;     // an upload credit grant raised a limit (pump_one returns for it)
	char motd[512];
	size_t max_message;

	hw_buf rbuf;
	size_t pending_consume; // bytes of rbuf handed out by the last read, consumed on the next
	hw_buf frag;
	hw_buf sbuf; // scratch for masked frames
	hw_buf wq;   // the rest of a frame hw_client_try_send wrote in part: at most one frame

	cstream *streams;
	size_t nstreams;
	size_t streams_cap;
	size_t last_sidx; // O(1) cache for stream_find
	uint32_t next_id;

	qevent *qhead;
	qevent *qtail;
	qevent *last;       // the event handed out by the last poll; freed on the next
	qevent *qfree;      // recycled zero-payload qevent nodes
	size_t qfree_n;
	qevent *qfree_data; // recycled payload-bearing qevent nodes
	size_t qfree_data_n;
	size_t qfree_data_bytes;
	// Every qevent alive, queued or handed out, counts against a budget: the server decides how
	// much arrives while a call waits for something else, so it must not decide how much is kept.
	size_t queue_bytes;
	size_t queue_events;
	size_t max_queue_bytes;
	size_t max_queue_events;
	uint64_t rng;
};

void hw_client_opts_defaults(hw_client_opts *o) {
	memset(o, 0, sizeof(*o));
	o->host = "127.0.0.1";
	o->port = 6001;
	o->path = "/";
	o->timeout_ms = 10000;
	o->max_message = 1024 * 1024 + HW_WISP_HEADER_LEN;
	o->max_queue_bytes = CLIENT_QUEUE_BYTES;
	o->max_queue_events = CLIENT_QUEUE_EVENTS;
}

size_t hw_client_printable(char *out, size_t cap, const void *data, size_t len) {
	static const char hex[] = "0123456789abcdef";
	const uint8_t *p = data;
	size_t n = 0;
	if (cap == 0) return 0;
	for (size_t i = 0; i < len; i++) {
		// Printable ASCII only. Bytes from 0x80 up are escaped too: a terminal in UTF-8 mode takes
		// U+0080 to U+009F (0xc2 0x9b is CSI) for the same controls as the ones below 0x20.
		if (p[i] >= 0x20 && p[i] < 0x7f) {
			if (n + 1 >= cap) break;
			out[n++] = (char)p[i];
		} else {
			if (n + 4 >= cap) break;
			out[n++] = '\\';
			out[n++] = 'x';
			out[n++] = hex[p[i] >> 4];
			out[n++] = hex[p[i] & 15];
		}
	}
	out[n] = '\0';
	return n;
}

// ---------------------------------------------------------------------------------- helpers

static uint32_t rng_next(hw_client *c) {
	// xorshift64*: mask keys only need to be unpredictable enough to defeat proxy caches.
	c->rng ^= c->rng >> 12;
	c->rng ^= c->rng << 25;
	c->rng ^= c->rng >> 27;
	return (uint32_t)((c->rng * 0x2545F4914F6CDD1Dull) >> 32);
}

static void seed_rng(hw_client *c) {
	uint64_t seed = 0;
	FILE *f = fopen("/dev/urandom", "rb");
	if (f) {
		if (fread(&seed, sizeof(seed), 1, f) != 1) seed = 0;
		fclose(f);
	}
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	seed ^= (uint64_t)ts.tv_nsec << 20 ^ (uint64_t)ts.tv_sec ^ (uint64_t)getpid() << 48;
	c->rng = seed ? seed : 0x9E3779B97F4A7C15ull;
}

// Write what the socket takes of data. With nonblock, as much as it takes now: the bytes written,
// which may be fewer than len. Without, all of it, waiting for room (len). HW_ERR_CLOSED when the
// socket failed.
static long long write_some(hw_client *c, const uint8_t *data, size_t len, int nonblock) {
	size_t done = 0;
	while (done < len) {
		ssize_t n = nonblock ? hw_sys_send_now(c->fd, data + done, len - done)
		                     : send(c->fd, data + done, len - done, HW_MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EINTR) continue;
			if (nonblock && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
			c->closed = 1;
			return HW_ERR_CLOSED;
		}
		done += (size_t)n;
	}
	return (long long)done;
}

// Write the rest of the frame hw_client_try_send left unsent. 0 when none is left, HW_ERR_AGAIN
// (nonblock only) when some still is, HW_ERR_CLOSED.
static int wq_flush(hw_client *c, int nonblock) {
	size_t avail = hw_buf_avail(&c->wq);
	if (avail == 0) return 0;
	long long n = write_some(c, hw_buf_head(&c->wq), avail, nonblock);
	if (n < 0) return (int)n;
	hw_buf_consume(&c->wq, (size_t)n);
	if (hw_buf_avail(&c->wq)) return HW_ERR_AGAIN;
	hw_buf_clear(&c->wq);
	return 0;
}

// Write all of data, blocking, behind what is left of an earlier frame: frames never interleave.
static inline int send_all(hw_client *c, const uint8_t *data, size_t len) {
	size_t wq_avail = hw_buf_avail(&c->wq);
	if (wq_avail != 0) {
		if (wq_avail + len <= CLIENT_WQ_COALESCE && hw_buf_append(&c->wq, data, len) == 0) {
			return wq_flush(c, 0);
		}
		if (wq_flush(c, 0) != 0) return HW_ERR_CLOSED;
	}
	return write_some(c, data, len, 0) < 0 ? HW_ERR_CLOSED : 0;
}

// Write masked bytes from hdr (small) then payload into dst + hl, rotating the mask so the
// payload copy always enters hw_ws_mask_copy at offset 0 (its aligned SIMD fast path).
static inline void frame_mask_parts(uint8_t *out, const uint8_t *hdr, size_t hdr_len, const uint8_t *payload,
                                    size_t len, const uint8_t mask[4]) {
	if (hdr_len == HW_WISP_HEADER_LEN) {
		uint32_t h4, m4;
		memcpy(&h4, hdr, 4);
		memcpy(&m4, mask, 4);
		h4 ^= m4;
		memcpy(out, &h4, 4);
		out[4] = (uint8_t)(hdr[4] ^ mask[0]);
		if (len) {
			uint8_t rmask[4] = {mask[1], mask[2], mask[3], mask[0]};
			hw_ws_mask_copy(out + HW_WISP_HEADER_LEN, payload, len, rmask, 0);
		}
		return;
	}
	for (size_t i = 0; i < hdr_len; i++) out[i] = (uint8_t)(hdr[i] ^ mask[i & 3]);
	if (len) {
		size_t rot = hdr_len & 3;
		if (rot == 0) {
			hw_ws_mask_copy(out + hdr_len, payload, len, mask, 0);
		} else {
			uint8_t rmask[4];
			rmask[0] = mask[rot];
			rmask[1] = mask[(rot + 1) & 3];
			rmask[2] = mask[(rot + 2) & 3];
			rmask[3] = mask[(rot + 3) & 3];
			hw_ws_mask_copy(out + hdr_len, payload, len, rmask, 0);
		}
	}
}

// One masked frame in sbuf: the Wisp packet header followed by payload. Its length in *out_len.
static int frame_build(hw_client *c, uint8_t opcode, const uint8_t *hdr, size_t hdr_len, const uint8_t *payload,
                       size_t len, size_t *out_len) {
	size_t total = hdr_len + len;
	uint8_t mask[4];
	uint32_t m = rng_next(c);
	memcpy(mask, &m, 4);
	size_t need = HW_WS_MAX_HEADER + total;
	c->sbuf.off = 0;
	c->sbuf.len = 0;
	if (c->sbuf.cap < need && hw_buf_reserve(&c->sbuf, need) != 0) return HW_ERR_NOMEM;
	uint8_t *p = c->sbuf.data;
	size_t hl = hw_ws_write_header(p, 1, opcode, total, mask);
	frame_mask_parts(p + hl, hdr, hdr_len, payload, len, mask);
	*out_len = hl + total;
	return 0;
}

// Send one masked frame, blocking. Small frames (CREDIT, CLOSE, CONTINUE, small CONNECT/DATA)
// are built on the stack to avoid touching c->sbuf.
static int send_frame(hw_client *c, uint8_t opcode, const uint8_t *hdr, size_t hdr_len, const uint8_t *payload,
                      size_t len) {
	if (c->closed) return HW_ERR_CLOSED;
	size_t total = hdr_len + len;
	if (total <= CLIENT_STACK_FRAME) {
		uint8_t mask[4];
		uint32_t m = rng_next(c);
		memcpy(mask, &m, 4);
		uint8_t sframe[HW_WS_MAX_HEADER + CLIENT_STACK_FRAME];
		size_t hl = hw_ws_write_header(sframe, 1, opcode, total, mask);
		frame_mask_parts(sframe + hl, hdr, hdr_len, payload, len, mask);
		return send_all(c, sframe, hl + total);
	}
	size_t n;
	int r = frame_build(c, opcode, hdr, hdr_len, payload, len, &n);
	if (r != 0) return r;
	return send_all(c, hw_buf_tail(&c->sbuf), n);
}

static cstream *stream_find(hw_client *c, uint32_t id) {
	if (c->last_sidx < c->nstreams && c->streams[c->last_sidx].id == id) return &c->streams[c->last_sidx];
	for (size_t i = 0; i < c->nstreams; i++) {
		if (c->streams[i].id == id) {
			c->last_sidx = i;
			return &c->streams[i];
		}
	}
	return NULL;
}

static void stream_forget(hw_client *c, uint32_t id) {
	if (c->last_sidx < c->nstreams && c->streams[c->last_sidx].id == id) {
		c->streams[c->last_sidx] = c->streams[c->nstreams - 1];
		c->nstreams--;
		if (c->last_sidx >= c->nstreams) c->last_sidx = 0;
		return;
	}
	for (size_t i = 0; i < c->nstreams; i++) {
		if (c->streams[i].id == id) {
			c->streams[i] = c->streams[c->nstreams - 1];
			c->nstreams--;
			if (c->last_sidx >= c->nstreams) c->last_sidx = 0;
			return;
		}
	}
}

static ctimer timer_start(int timeout_ms) {
	// Skip hw_now_ms() when the bound is 0 (deadline 0 is always <= now) or unbounded.
	uint64_t dl = timeout_ms < 0 ? TIMER_FOREVER : (timeout_ms == 0 ? 0 : hw_now_ms() + (uint64_t)timeout_ms);
	ctimer t = {.deadline = dl, .has_read = 0};
	return t;
}

// What is left of the call's time, as poll(2) takes it: -1 without bound, 0 when it is up.
static int timer_left(const ctimer *t) {
	if (t->deadline == TIMER_FOREVER) return -1;
	if (t->deadline == 0) return 0;
	uint64_t now = hw_now_ms();
	if (now >= t->deadline) return 0;
	return (int)HW_MIN(t->deadline - now, (uint64_t)INT_MAX);
}

// One whole packet on a lane of the WebTransport session, waiting while its send queue is full
// for as long as a send waits for a CONTINUE.
static int wt_send(hw_client *c, int lane, const uint8_t *packet, size_t len, int unreliable) {
	if (c->closed) return HW_ERR_CLOSED;
	ctimer t = timer_start(c->timeout_ms);
	int r = hw_wtc_send(c->wt, lane, packet, len, unreliable, t.deadline);
	if (r == HW_ERR_CLOSED) c->closed = 1;
	return r;
}

// A packet on a lane; a WebSocket has lane 0 alone.
static int send_packet_lane(hw_client *c, int lane, const uint8_t *packet, size_t len) {
	if (c->wt) return wt_send(c, lane, packet, len, 0);
	return send_frame(c, HW_WS_BINARY, packet, len, NULL, 0);
}

static int send_packet(hw_client *c, const uint8_t *packet, size_t len) {
	return send_packet_lane(c, 0, packet, len);
}

// The lane a new stream takes: the one with the fewest open streams, the lowest of those.
static int lane_pick(const hw_client *c) {
	if (c->lanes <= 1) return 0;
	size_t count[16] = {0};
	for (size_t i = 0; i < c->nstreams; i++) {
		if (c->streams[i].lane >= 0 && c->streams[i].lane < 16) count[c->streams[i].lane]++;
	}
	int best = 0;
	for (int i = 1; i < c->lanes && i < 16; i++) {
		if (count[i] < count[best]) best = i;
	}
	return best;
}

// Wait until the socket is readable or timeout_ms runs out. 1 ready, 0 time is up, <0 error.
static int wait_readable(hw_client *c, const ctimer *t, int left_ms) {
	// The socket is blocking (hw_connect_tcp clears O_NONBLOCK), so an unbounded wait can go
	// straight to recv(2) without a poll(2) syscall.
	if (t->deadline == TIMER_FOREVER) return 1;
	struct pollfd pfd = {.fd = c->fd, .events = POLLIN};
	for (;;) {
		int r = poll(&pfd, 1, left_ms);
		if (r < 0 && errno == EINTR) {
			left_ms = timer_left(t);
			continue;
		}
		if (r < 0) return HW_ERR_IO;
		return r > 0;
	}
}

// Read one complete WebSocket message. *data points into rbuf/frag until the next call.
// 1 message, 0 when the caller's time is up, HW_ERR_CLOSED, HW_ERR_PROTOCOL.
//
// The timer bounds the socket, not the buffer: frames that are already here are always taken, so 0
// means that no complete message is left in rbuf and a caller may go back to poll(2) on the fd.
// Frames that produce no message (PING, PONG, fragments) therefore cannot keep the call past its
// deadline by more than the time it takes to walk one buffer of them.
static int read_message(hw_client *c, ctimer *t, const uint8_t **data, size_t *len) {
	if (c->pending_consume) {
		hw_buf_consume(&c->rbuf, c->pending_consume);
		c->pending_consume = 0;
	}
	if (c->closed) return HW_ERR_CLOSED;
	if (c->wt) {
		// One Wisp packet per message, framed by the session, which holds it to max_message.
		int r = hw_wtc_next(c->wt, t->deadline, &t->has_read, data, len);
		if (r < 0) c->closed = 1;
		return r;
	}
	for (;;) {
		const uint8_t *head = hw_buf_head(&c->rbuf);
		size_t avail = hw_buf_avail(&c->rbuf);
		hw_ws_frame f;
		int r = hw_ws_parse_header(head, avail, &f);
		if (r > 0) {
			if (f.masked || f.payload_len > c->max_message) {
				c->closed = 1;
				return HW_ERR_PROTOCOL;
			}
			size_t total = f.header_len + (size_t)f.payload_len;
			if (avail >= total) {
				const uint8_t *payload = head + f.header_len;
				size_t plen = (size_t)f.payload_len;
				switch (f.opcode) {
				case HW_WS_BINARY:
					if (f.fin) {
						*data = payload;
						*len = plen;
						c->pending_consume = total;
						return 1;
					}
					c->frag.len = 0;
					c->frag.off = 0;
					if (hw_buf_append(&c->frag, payload, plen) != 0) return HW_ERR_NOMEM;
					hw_buf_consume(&c->rbuf, total);
					continue;
				case HW_WS_CONTINUATION:
					if (hw_buf_avail(&c->frag) + plen > c->max_message) {
						c->closed = 1;
						return HW_ERR_PROTOCOL;
					}
					if (hw_buf_append(&c->frag, payload, plen) != 0) return HW_ERR_NOMEM;
					hw_buf_consume(&c->rbuf, total);
					if (f.fin) {
						*data = hw_buf_head(&c->frag);
						*len = hw_buf_avail(&c->frag);
						return 1;
					}
					continue;
				case HW_WS_PING:
					send_frame(c, HW_WS_PONG, payload, plen, NULL, 0);
					hw_buf_consume(&c->rbuf, total);
					continue;
				case HW_WS_PONG:
					hw_buf_consume(&c->rbuf, total);
					continue;
				case HW_WS_CLOSE: {
					uint8_t reply[2] = {0x03, 0xE8};
					if (plen >= 2) memcpy(reply, payload, 2);
					send_frame(c, HW_WS_CLOSE, reply, 2, NULL, 0);
					c->closed = 1;
					return HW_ERR_CLOSED;
				}
				default:
					c->closed = 1;
					return HW_ERR_PROTOCOL;
				}
			}
			if (hw_buf_reserve(&c->rbuf, total - avail) != 0) return HW_ERR_NOMEM;
		} else if (r != HW_ERR_AGAIN) {
			c->closed = 1;
			return HW_ERR_PROTOCOL;
		}

		int left_ms = t->deadline == TIMER_FOREVER ? -1 : timer_left(t);
		if (t->has_read && left_ms == 0) return 0;
		int ready = wait_readable(c, t, left_ms);
		if (ready <= 0) return ready;
		if (hw_buf_reserve(&c->rbuf, CLIENT_READ_CHUNK) != 0) return HW_ERR_NOMEM;
		ssize_t n = recv(c->fd, hw_buf_tail(&c->rbuf), hw_buf_room(&c->rbuf), 0);
		if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) {
			c->closed = 1;
			return HW_ERR_CLOSED;
		}
		if (n > 0) {
			hw_buf_commit(&c->rbuf, (size_t)n);
			t->has_read = 1;
		}
	}
}

// Bookkeeping common to every incoming Wisp packet; fills ev (data pointing into the message).
static int packet_to_event(hw_client *c, const uint8_t *msg, size_t len, hw_client_event *ev) {
	hw_wisp_packet p;
	if (hw_wisp_parse(msg, len, &p) != 0) return 0;
	switch (p.type) {
	case HW_WISP_DATA:
		ev->type = HW_CEV_DATA;
		ev->stream_id = p.stream_id;
		ev->reason = 0;
		ev->buffer_remaining = 0;
		ev->data = p.payload;
		ev->len = p.payload_len;
		return 1;
	case HW_WISP_CONTINUE: {
		if (p.payload_len < 4) return 0;
		ev->type = HW_CEV_CONTINUE;
		ev->stream_id = p.stream_id;
		ev->reason = 0;
		ev->buffer_remaining = hw_le32(p.payload);
		ev->data = NULL;
		ev->len = 0;
		cstream *s = stream_find(c, p.stream_id);
		if (s) s->remaining = ev->buffer_remaining;
		if (p.stream_id == 0) c->buffer_size = ev->buffer_remaining;
		return 1;
	}
	case HW_WISP_UPLOAD_CREDIT: {
		// Not an event: it only lets a send go on. A lower or repeated limit changes nothing.
		uint64_t limit;
		cstream *s = stream_find(c, p.stream_id);
		if (!s || !s->up_limit || hw_wisp_parse_upload_credit(&p, &limit) != 0 || limit <= s->up_limit) return 0;
		s->up_limit = limit;
		c->up_granted = 1;
		return 0;
	}
	case HW_WISP_CLOSE:
		if (p.payload_len < 1) return 0;
		ev->type = HW_CEV_CLOSE;
		ev->stream_id = p.stream_id;
		ev->reason = p.payload[0];
		ev->buffer_remaining = 0;
		ev->data = NULL;
		ev->len = 0;
		stream_forget(c, p.stream_id);
		if (p.stream_id == 0) c->closed = 1;
		return 1;
	default:
		return 0;
	}
}

static size_t qevent_alloc_cap(size_t size) {
	// Round small payload capacities to power-of-2 classes (min 64 B) up to 16 KiB so slightly
	// varying packet sizes reuse recycled nodes instead of missing first-fit and calling malloc.
	if (size <= 64) return 64;
	if (size <= 16384) {
		return (size_t)1 << (sizeof(size_t) * 8 - (unsigned)__builtin_clzll((unsigned long long)(size - 1)));
	}
	return size;
}

// Copy an event so that it outlives the read buffer using a single allocation (or a recycled
// node from the bounded freelist). Returns 0 and *out, HW_ERR_NOMEM, or HW_ERR_TOOBIG when the
// copy would take the queue past its budget.
static int qevent_new(hw_client *c, const hw_client_event *ev, qevent **out) {
	size_t size = ev->type == HW_CEV_DATA ? ev->len : 0;
	if (c->queue_events >= c->max_queue_events || size > c->max_queue_bytes - c->queue_bytes) {
		c->closed = 1;
		return HW_ERR_TOOBIG;
	}
	qevent *q = NULL;
	if (size == 0) {
		if (c->qfree) {
			q = c->qfree;
			c->qfree = q->next;
			c->qfree_n--;
		} else {
			q = malloc(sizeof(*q));
			if (!q) return HW_ERR_NOMEM;
			q->cap = 0;
		}
		q->ev = *ev;
		q->ev.data = NULL;
	} else {
		qevent **prev = &c->qfree_data;
		while (*prev) {
			qevent *cand = *prev;
			if (cand->cap >= size && cand->cap <= size * 2 + 1024) {
				*prev = cand->next;
				c->qfree_data_n--;
				c->qfree_data_bytes -= cand->cap;
				q = cand;
				break;
			}
			prev = &cand->next;
		}
		if (!q) {
			size_t cap = qevent_alloc_cap(size);
			q = malloc(sizeof(*q) + cap);
			if (!q) return HW_ERR_NOMEM;
			q->cap = cap;
		}
		uint8_t *buf = (uint8_t *)(q + 1);
		memcpy(buf, ev->data, size);
		q->ev = *ev;
		q->ev.data = buf;
	}
	q->size = size;
	q->next = NULL;
	c->queue_events++;
	c->queue_bytes += size;
	*out = q;
	return 0;
}

static void qevent_free(hw_client *c, qevent *q) {
	if (!q) return;
	c->queue_events--;
	c->queue_bytes -= q->size;
	if (q->cap == 0) {
		if (c->qfree_n < CLIENT_QFREE_MAX) {
			q->next = c->qfree;
			c->qfree = q;
			c->qfree_n++;
			return;
		}
	} else if (q->cap <= CLIENT_QFREE_DCAP && c->qfree_data_n < CLIENT_QFREE_DATA &&
	           c->qfree_data_bytes + q->cap <= CLIENT_QFREE_DBYTES) {
		q->next = c->qfree_data;
		c->qfree_data = q;
		c->qfree_data_n++;
		c->qfree_data_bytes += q->cap;
		return;
	}
	free(q);
}

static void queue_push(hw_client *c, qevent *q) {
	q->next = NULL;
	if (c->qtail) {
		c->qtail->next = q;
	} else {
		c->qhead = q;
	}
	c->qtail = q;
}

static void queue_push_front(hw_client *c, qevent *q) {
	q->next = c->qhead;
	c->qhead = q;
	if (!c->qtail) c->qtail = q;
}

static qevent *queue_pop(hw_client *c) {
	qevent *q = c->qhead;
	if (!q) return NULL;
	c->qhead = q->next;
	if (!c->qhead) c->qtail = NULL;
	return q;
}

// Read packets until one is an event. 1 and ev filled (its data pointing into the message, valid
// until the next read), 0 when the caller's time is up, <0 error.
static int next_event(hw_client *c, ctimer *t, hw_client_event *ev) {
	for (;;) {
		const uint8_t *msg;
		size_t len;
		int r = read_message(c, t, &msg, &len);
		if (r <= 0) return r;
		if (packet_to_event(c, msg, len, ev)) return 1;
	}
}

// Read the next event from the socket and queue it. 1 queued, or an upload credit grant raised a
// limit and there is nothing to queue, 0 time is up, <0 error.
static int pump_one(hw_client *c, ctimer *t) {
	hw_client_event ev;
	for (;;) {
		const uint8_t *msg;
		size_t len;
		int r = read_message(c, t, &msg, &len);
		if (r <= 0) return r;
		if (packet_to_event(c, msg, len, &ev)) break;
		if (c->up_granted) { // nothing to queue: a send may go on
			c->up_granted = 0;
			return 1;
		}
	}
	qevent *q;
	int r = qevent_new(c, &ev, &q);
	if (r != 0) return r;
	queue_push(c, q);
	return 1;
}

// ---------------------------------------------------------------------------------- stream credit

// Send the CREDIT a stream is due: a window past what its caller has taken. With can_wait 0 it
// goes only if it can go at once: the event the caller was just handed may point into the
// session's receive queue, and a WebTransport send that has to wait for room receives, which can
// move that queue. Then it is owed, and the next call into the client sends it (credit_flush).
static void credit_grant_opt(hw_client *c, cstream *s, int can_wait, int flush) {
	uint8_t pkt[HW_WISP_HEADER_LEN + 8];
	size_t n = hw_wisp_build_credit(pkt, s->id, s->taken + c->credit);
	int r;
	if (c->wt) {
		if (!can_wait) {
			r = c->closed ? HW_ERR_CLOSED : hw_wtc_send_opt(c->wt, s->lane, pkt, n, 0, 0, flush);
		} else if (c->closed) {
			r = HW_ERR_CLOSED;
		} else {
			ctimer t = timer_start(c->timeout_ms);
			r = hw_wtc_send_opt(c->wt, s->lane, pkt, n, 0, t.deadline, flush);
		}
		if (r == HW_ERR_CLOSED) c->closed = 1;
	} else {
		r = send_frame(c, HW_WS_BINARY, pkt, n, NULL, 0);
	}
	if (r == HW_ERR_TIMEOUT) {
		s->owed = 1;
		c->credit_owed = 1;
		return;
	}
	s->owed = 0;
	if (r == 0) s->granted_at = s->taken;
}

// The caller has taken n bytes of a stream's DATA.
static void credit_take(hw_client *c, uint32_t id, size_t n, int can_wait) {
	if (!c->credit || n == 0) return;
	cstream *s = stream_find(c, id);
	if (!s || s->type == HW_STREAM_UDP) return;
	s->taken += n;
	if (c->credit_manual || s->taken - s->granted_at < c->credit / 2) return;
	credit_grant_opt(c, s, can_wait, 1);
}

// The grants that could not go when they were due. Called where no event the client handed out
// is still valid, so the send may wait for room. Coalesces multiple owed grants into one flush.
static void credit_flush(hw_client *c) {
	if (!c->credit_owed) return;
	c->credit_owed = 0;
	if (c->wt) {
		int queued = 0;
		for (size_t i = 0; i < c->nstreams && !c->closed; i++) {
			if (c->streams[i].owed) {
				credit_grant_opt(c, &c->streams[i], 1, 0);
				queued = 1;
			}
		}
		if (queued && !c->closed) hw_wtc_flush(c->wt);
		return;
	}
	size_t owed_n = 0;
	for (size_t i = 0; i < c->nstreams; i++) owed_n += (size_t)(c->streams[i].owed != 0);
	if (owed_n == 0) return;
	if (owed_n == 1) {
		for (size_t i = 0; i < c->nstreams && !c->closed; i++) {
			if (c->streams[i].owed) {
				credit_grant_opt(c, &c->streams[i], 1, 1);
				break;
			}
		}
		return;
	}
	const size_t pkt_len = HW_WISP_HEADER_LEN + 8;
	const size_t frame_len = HW_WS_MAX_HEADER + pkt_len;
	hw_buf_clear(&c->sbuf);
	if (hw_buf_reserve(&c->sbuf, owed_n * frame_len) != 0) {
		for (size_t i = 0; i < c->nstreams && !c->closed; i++) {
			if (c->streams[i].owed) credit_grant_opt(c, &c->streams[i], 1, 1);
		}
		return;
	}
	uint8_t *out = hw_buf_tail(&c->sbuf);
	size_t off = 0;
	for (size_t i = 0; i < c->nstreams; i++) {
		cstream *s = &c->streams[i];
		if (!s->owed) continue;
		uint8_t pkt[HW_WISP_HEADER_LEN + 8];
		hw_wisp_build_credit(pkt, s->id, s->taken + c->credit);
		uint8_t mask[4];
		uint32_t m = rng_next(c);
		memcpy(mask, &m, 4);
		size_t hl = hw_ws_write_header(out + off, 1, HW_WS_BINARY, pkt_len, mask);
		frame_mask_parts(out + off + hl, pkt, pkt_len, NULL, 0, mask);
		off += hl + pkt_len;
		s->owed = 0;
		s->granted_at = s->taken;
	}
	if (off) (void)send_all(c, out, off);
}

// ---------------------------------------------------------------------------------- handshake

static int do_upgrade(hw_client *c, const hw_client_opts *o, ctimer *t, char *err, size_t err_cap) {
	uint8_t raw[16];
	for (int i = 0; i < 4; i++) {
		uint32_t v = rng_next(c);
		memcpy(raw + i * 4, &v, 4);
	}
	char key[HW_BASE64_LEN(16)];
	hw_base64_encode(raw, sizeof(raw), key, sizeof(key));
	char req[1024];
	size_t n = hw_http_write_upgrade(req, sizeof(req), o->host, o->port, o->path, key,
	                                 o->v2 ? HW_WISP_V2_PROTOCOL : NULL, NULL);
	if (n == 0) {
		// Nothing was sent and no call failed: the request could not be written as it stands.
		snprintf(err, err_cap,
		         "the host or path cannot go into an upgrade request (too long, empty, or a space in it)");
		return -1;
	}
	if (send_all(c, (const uint8_t *)req, n) != 0) {
		snprintf(err, err_cap, "cannot send upgrade request: %s", strerror(errno));
		return -1;
	}
	char accept[HW_WS_ACCEPT_LEN + 1];
	hw_ws_accept_key(key, accept);
	for (;;) {
		char proto[64];
		int r = hw_http_parse_upgrade_response(hw_buf_head(&c->rbuf), hw_buf_avail(&c->rbuf), accept, proto,
		                                       sizeof(proto));
		if (r > 0) {
			hw_buf_consume(&c->rbuf, (size_t)r);
			// RFC 6455 4.1: a subprotocol the client did not offer fails the connection. Taking it
			// for v2 would let the server choose the protocol, and with it whether an INFO is sent.
			if (!o->v2 && proto[0]) {
				snprintf(err, err_cap, "server chose a subprotocol that was not offered");
				return -1;
			}
			c->is_v2 = o->v2 && strcasecmp(proto, HW_WISP_V2_PROTOCOL) == 0;
			if (o->v2 && !c->is_v2) {
				snprintf(err, err_cap, "server did not accept %s", HW_WISP_V2_PROTOCOL);
				return -1;
			}
			return 0;
		}
		if (r != HW_ERR_AGAIN) {
			// The excerpt is the server's bytes and err is headed for a terminal or a log.
			char shown[CLIENT_ERR_EXCERPT * 4 + 1];
			hw_client_printable(shown, sizeof(shown), hw_buf_head(&c->rbuf),
			                    HW_MIN(hw_buf_avail(&c->rbuf), (size_t)CLIENT_ERR_EXCERPT));
			snprintf(err, err_cap, "bad upgrade response: %s", shown);
			return -1;
		}
		int left_ms = timer_left(t);
		int ready = left_ms ? wait_readable(c, t, left_ms) : 0;
		if (ready <= 0) {
			snprintf(err, err_cap, "upgrade timed out");
			return -1;
		}
		if (hw_buf_reserve(&c->rbuf, 4096) != 0) {
			snprintf(err, err_cap, "out of memory");
			return -1;
		}
		ssize_t got = recv(c->fd, hw_buf_tail(&c->rbuf), hw_buf_room(&c->rbuf), 0);
		if (got <= 0) {
			snprintf(err, err_cap, "server closed during upgrade");
			return -1;
		}
		hw_buf_commit(&c->rbuf, (size_t)got);
	}
}

// Wait for the server's CONTINUE on stream 0 (v1 and the tail of v2). On v2 also handles INFO.
static int do_wisp_handshake(hw_client *c, const hw_client_opts *o, ctimer *t, char *err, size_t err_cap) {
	int sent_info = !c->is_v2;
	int sent_password = 0;
	for (;;) {
		const uint8_t *msg;
		size_t len;
		int r = read_message(c, t, &msg, &len);
		if (r == 0) {
			snprintf(err, err_cap, "wisp handshake timed out");
			return -1;
		}
		if (r < 0) {
			snprintf(err, err_cap, "connection lost during handshake");
			return -1;
		}
		hw_wisp_packet p;
		if (hw_wisp_parse(msg, len, &p) != 0 || p.stream_id != 0) continue;
		if (p.type == HW_WISP_CLOSE) {
			uint8_t reason = p.payload_len ? p.payload[0] : 0;
			snprintf(err, err_cap, "server closed: %s (0x%02x)", hw_close_reason_str(reason), reason);
			c->closed = 1;
			return -1;
		}
		if (p.type == HW_WISP_INFO && c->is_v2 && !sent_info) {
			hw_wisp_info info;
			if (hw_wisp_parse_info(&p, &info) != 0 || info.major != HW_WISP_MAJOR) {
				snprintf(err, err_cap, "incompatible server INFO");
				return -1;
			}
			c->server_udp = info.has_udp;
			c->server_confirm = info.has_stream_confirm;
			c->max_streams = info.has_max_streams ? info.max_streams : 0;
			c->server_lanes = info.lanes;
			if (info.motd) {
				size_t ml = HW_MIN(info.motd_len, sizeof(c->motd) - 1);
				memcpy(c->motd, info.motd, ml);
				c->motd[ml] = '\0';
			}
			uint8_t meta[1 + CLIENT_USER_MAX + CLIENT_PASS_MAX];
			uint8_t pkt[HW_WISP_HEADER_LEN + 2 + 6 * 5 + 4 + sizeof(meta)];
			size_t n = hw_wisp_build_info(pkt, HW_WISP_MAJOR, HW_WISP_MINOR);
			n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_UDP, NULL, 0);
			if (o->stream_confirm) {
				n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_STREAM_CONFIRM, NULL, 0);
			}
			// Stream credit only toward a server that offered it: one that did not would take no
			// CREDIT, and the window would hold nothing.
			if (o->credit_window && info.has_credit) {
				uint8_t window[4];
				hw_put_le32(window, o->credit_window);
				n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_CREDIT, window, sizeof(window));
				c->credit = o->credit_window > HW_WISP_CREDIT_MIN ? o->credit_window : HW_WISP_CREDIT_MIN;
				c->credit_manual = o->credit_manual;
			}
			// Upload credit only toward a server that offered a window: its grants are what a stream
			// then waits for, instead of a CONTINUE.
			if (o->upload_credit && info.has_upload_window && info.upload_window) {
				n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_UPLOAD_CREDIT, NULL, 0);
				c->up_window = info.upload_window;
			}
			// The stream limit is kept to (hw_client_open), and naming it says so.
			if (info.has_stream_limit) {
				n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_STREAM_LIMIT, NULL, 0);
			}
			// Credentials go only to a server that asked for them. One that did not advertise the
			// extension has no use for a password, and would get it in clear all the same.
			if (o->user && o->pass && info.has_password) {
				size_t ul = strlen(o->user); // both fit: hw_client_connect checked
				size_t pl = strlen(o->pass);
				meta[0] = (uint8_t)ul;
				memcpy(meta + 1, o->user, ul);
				memcpy(meta + 1 + ul, o->pass, pl);
				n += hw_wisp_build_extension(pkt + n, sizeof(pkt) - n, HW_EXT_PASSWORD, meta, (uint32_t)(1 + ul + pl));
				sent_password = 1;
			}
			if (send_packet(c, pkt, n) != 0) {
				snprintf(err, err_cap, "cannot send INFO");
				return -1;
			}
			sent_info = 1;
			continue;
		}
		if (p.type == HW_WISP_CONTINUE && p.payload_len >= 4) {
			c->buffer_size = hw_le32(p.payload);
			c->authenticated = sent_password;
			// The handshake is over on the server's side too: the lanes may open now.
			if (c->wt && c->is_v2 && o->wt_lanes >= 2 && c->server_lanes >= 2) {
				int want = HW_MIN(o->wt_lanes, c->server_lanes);
				c->lanes = hw_wtc_open_lanes(c->wt, HW_MIN(want, 16));
			}
			return 0;
		}
	}
}

// The WebTransport session, under do_upgrade's subprotocol rule: v2 is spoken only when it was
// offered and the server answered with it.
static int wt_open(hw_client *c, const hw_client_opts *o, const ctimer *t, char *err, size_t err_cap) {
	hw_wtc_opts wo = {
	    .host = o->host,
	    .server_name = o->server_name,
	    .port = o->port,
	    .path = o->path,
	    .origin = o->origin,
	    .protocols = !o->v2                ? NULL
	                 : o->wt_server_stream ? "\"" HW_WISP_V2_PROTOCOL "\", \"" HW_WT_SERVER_STREAM "\""
	                                       : "\"" HW_WISP_V2_PROTOCOL "\"",
	    .pin_sha256 = o->pin_sha256,
	    .key_pins_sha256 = o->key_pins_sha256,
	    .key_pin_count = o->key_pin_count,
	    .max_packet = c->max_message,
	    .max_queue = c->max_queue_bytes,
	    .udp_buffer = o->wt_udp_buffer,
	};
	c->wt = hw_wtc_connect(&wo, t->deadline, err, err_cap);
	if (!c->wt) return -1;
	const char *proto = hw_wtc_protocol(c->wt);
	if (!o->v2 && proto[0]) {
		snprintf(err, err_cap, "server chose a subprotocol that was not offered");
		return -1;
	}
	c->is_v2 = o->v2 && (strcmp(proto, HW_WISP_V2_PROTOCOL) == 0 ||
	                     (o->wt_server_stream && strcmp(proto, HW_WT_SERVER_STREAM) == 0));
	if (o->v2 && !c->is_v2) {
		snprintf(err, err_cap, "server did not accept %s", HW_WISP_V2_PROTOCOL);
		return -1;
	}
	return 0;
}

// ---------------------------------------------------------------------------------- public API

hw_client *hw_client_connect(const hw_client_opts *o, char *err, size_t err_cap) {
	// Cutting either one to fit would send the server something the caller did not configure.
	if (o->user && o->pass && (strlen(o->user) > CLIENT_USER_MAX || strlen(o->pass) > CLIENT_PASS_MAX)) {
		snprintf(err, err_cap, "user over %d bytes or password over %d", CLIENT_USER_MAX, CLIENT_PASS_MAX);
		return NULL;
	}
	hw_client *c = calloc(1, sizeof(*c));
	if (!c) {
		snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	hw_buf_init(&c->rbuf);
	hw_buf_init(&c->frag);
	hw_buf_init(&c->sbuf);
	hw_buf_init(&c->wq);
	c->max_message = o->max_message ? o->max_message : 1024 * 1024 + HW_WISP_HEADER_LEN;
	c->max_queue_bytes = o->max_queue_bytes ? o->max_queue_bytes : CLIENT_QUEUE_BYTES;
	c->max_queue_events = o->max_queue_events ? o->max_queue_events : CLIENT_QUEUE_EVENTS;
	c->timeout_ms = o->timeout_ms;
	c->next_id = 1;
	c->lanes = 1;
	seed_rng(c);
	// One deadline for the TCP connect, the upgrade and the Wisp handshake together.
	ctimer t = timer_start(o->timeout_ms);
	if (o->webtransport) {
		c->fd = -1;
		if (wt_open(c, o, &t, err, err_cap) != 0 || do_wisp_handshake(c, o, &t, err, err_cap) != 0) {
			hw_client_free(c);
			return NULL;
		}
		return c;
	}
	c->fd = hw_connect_tcp(o->host, o->port, timer_left(&t)); // within the deadline, which the upgrade shares
	if (c->fd < 0) {
		snprintf(err, err_cap, "connect %s:%u: %s", o->host, o->port, strerror(errno));
		free(c);
		return NULL;
	}
	hw_tcp_tune(c->fd, 1);
	if (do_upgrade(c, o, &t, err, err_cap) != 0 || do_wisp_handshake(c, o, &t, err, err_cap) != 0) {
		hw_client_free(c);
		return NULL;
	}
	return c;
}

void hw_client_free(hw_client *c) {
	if (!c) return;
	if (!c->closed && c->fd >= 0) {
		uint8_t reply[2] = {0x03, 0xE8};
		send_frame(c, HW_WS_CLOSE, reply, 2, NULL, 0);
	}
	if (c->fd >= 0) close(c->fd);
	hw_wtc_free(c->wt);
	hw_buf_free(&c->rbuf);
	hw_buf_free(&c->frag);
	hw_buf_free(&c->sbuf);
	hw_buf_free(&c->wq);
	free(c->streams);
	qevent *q;
	while ((q = queue_pop(c))) qevent_free(c, q);
	qevent_free(c, c->last);
	while ((q = c->qfree)) {
		c->qfree = q->next;
		free(q);
	}
	while ((q = c->qfree_data)) {
		c->qfree_data = q->next;
		free(q);
	}
	free(c);
}

int hw_client_is_v2(const hw_client *c) {
	return c->is_v2;
}

int hw_client_authenticated(const hw_client *c) {
	return c->authenticated;
}

const char *hw_client_motd(const hw_client *c) {
	return c->motd;
}

int hw_client_server_has_udp(const hw_client *c) {
	return c->server_udp;
}

int hw_client_server_has_stream_confirm(const hw_client *c) {
	return c->server_confirm;
}

uint32_t hw_client_max_streams(const hw_client *c) {
	return c->max_streams;
}

uint32_t hw_client_upload_window(const hw_client *c) {
	return c->up_window;
}

int hw_client_lanes(const hw_client *c) {
	return c->lanes;
}

int hw_client_stream_lane(const hw_client *c, uint32_t stream_id) {
	if (c->last_sidx < c->nstreams && c->streams[c->last_sidx].id == stream_id) return c->streams[c->last_sidx].lane;
	for (size_t i = 0; i < c->nstreams; i++) {
		if (c->streams[i].id == stream_id) return c->streams[i].lane;
	}
	return -1;
}

int hw_client_server_stream(const hw_client *c) {
	return c->wt ? hw_wtc_server_stream(c->wt) : 0;
}

uint32_t hw_client_buffer_size(const hw_client *c) {
	return c->buffer_size;
}

uint32_t hw_client_credit_window(const hw_client *c) {
	return c->credit;
}

int hw_client_fd(const hw_client *c) {
	return c->wt ? hw_wtc_fd(c->wt) : c->fd;
}

int hw_client_wait_ms(const hw_client *c) {
	if (c->credit_owed) return 0; // a grant is waiting for the next call, and the server for it
	return c->wt ? hw_wtc_wait_ms(c->wt) : -1;
}

int64_t hw_client_wait_us(const hw_client *c) {
	return c->wt ? hw_wtc_wait_us(c->wt) : -1;
}

int hw_client_open(hw_client *c, uint8_t stream_type, const char *host, uint16_t port, uint32_t *stream_id) {
	if (c->closed) return HW_ERR_CLOSED;
	// A host that does not fit is refused, never cut: the caller may have checked the name it
	// passed (its suffix, say), and a prefix of it is a different name.
	// A Twisp stream's host is its command line, which the server takes up to HW_TWISP_CMD_MAX.
	size_t hl = strlen(host);
	if (hl == 0 || hl > (stream_type == HW_STREAM_TERM ? HW_TWISP_CMD_MAX : CLIENT_HOST_MAX)) return HW_ERR_INVALID;
	// The server would refuse it 0x49: every stream the client has not closed or seen closed is
	// still one of the server's, so this count is never under the server's.
	if (c->max_streams && c->nstreams >= c->max_streams) return HW_ERR_TOOBIG;
	if (c->nstreams == c->streams_cap) {
		size_t cap = c->streams_cap ? c->streams_cap * 2 : 16;
		cstream *p = realloc(c->streams, cap * sizeof(*p));
		if (!p) return HW_ERR_NOMEM;
		c->streams = p;
		c->streams_cap = cap;
	}
	uint8_t pkt[HW_WISP_HEADER_LEN + 3 + HW_TWISP_CMD_MAX];
	size_t n = hw_wisp_build_connect(pkt, sizeof(pkt), c->next_id, stream_type, port, host, hl);
	if (n == 0) return HW_ERR_INVALID;
	uint32_t id = c->next_id++;
	if (c->next_id == 0) c->next_id = 1;
	int lane = lane_pick(c);
	cstream *s = &c->streams[c->nstreams++];
	s->id = id;
	s->type = stream_type;
	s->remaining = c->buffer_size;
	s->lane = lane;
	s->taken = 0;
	s->granted_at = 0;
	s->owed = 0;
	s->up_sent = 0;
	s->up_limit = c->up_window && stream_type != HW_STREAM_UDP ? c->up_window : 0;
	int r = send_packet_lane(c, lane, pkt, n);
	if (r != 0) {
		c->nstreams--;
		return r;
	}
	*stream_id = id;
	return 0;
}

// Put one DATA packet on its way once the window allows it. Over WebTransport the session takes
// the whole packet or none of it, waiting for room until the client's timeout (nonblock: not at
// all, HW_ERR_AGAIN). On a WebSocket a blocking send writes the frame whole; a non-blocking one
// writes what the socket takes now and keeps the rest in wq, which every later write empties first.
// The window is charged only for a packet that went.
static int data_send(hw_client *c, cstream *s, const void *data, size_t len, int nonblock) {
	uint32_t id = s->id;
	int counted = s->type != HW_STREAM_UDP;
	uint8_t hdr[HW_WISP_HEADER_LEN];
	hdr[0] = HW_WISP_DATA;
	hw_put_le32(hdr + 1, id);
	size_t total = sizeof(hdr) + len;
	if (c->wt) {
		// The session takes whole packets: header and payload in one piece.
		c->sbuf.off = 0;
		c->sbuf.len = 0;
		if (c->sbuf.cap < total && hw_buf_reserve(&c->sbuf, total) != 0) return HW_ERR_NOMEM;
		uint8_t *p = c->sbuf.data;
		memcpy(p, hdr, sizeof(hdr));
		if (len) memcpy(p + sizeof(hdr), data, len);
		int unreliable = s->type == HW_STREAM_UDP;
		int r = c->closed ? HW_ERR_CLOSED
		                  : hw_wtc_send(c->wt, s->lane, p, total, unreliable,
		                                nonblock ? 0 : timer_start(c->timeout_ms).deadline);
		if (r == HW_ERR_CLOSED) c->closed = 1;
		// The wait may have received, and a CLOSE among it forgets the stream: look it up again.
		if (r == 0 && counted) {
			s = stream_find(c, id);
			if (s && s->remaining) s->remaining--;
		}
		if (r == HW_ERR_TIMEOUT && nonblock) r = HW_ERR_AGAIN;
		return r;
	}
	size_t n;
	int r = frame_build(c, HW_WS_BINARY, hdr, sizeof(hdr), data, len, &n);
	if (r != 0) return r;
	if (counted) s->remaining--;
	const uint8_t *frame = c->sbuf.data;
	if (!nonblock) return send_all(c, frame, n);
	long long w = write_some(c, frame, n, 1);
	if (w < 0) return (int)w;
	// Started, so it is sent: the rest goes before any other frame.
	if ((size_t)w < n && hw_buf_append(&c->wq, frame + w, n - (size_t)w) != 0) {
		c->closed = 1; // half a frame on the wire and no way to finish it
		return HW_ERR_CLOSED;
	}
	return 0;
}

int hw_client_send(hw_client *c, uint32_t stream_id, const void *data, size_t len) {
	if (c->closed) return HW_ERR_CLOSED;
	credit_flush(c);
	cstream *s = stream_find(c, stream_id);
	if (!s) return HW_ERR_CLOSED;
	if (s->up_limit) {
		// Upload credit: a DATA may start while the stream has sent less than its limit, and may
		// run past it by its own length (docs/extensions.md). The wait is the CONTINUE's below.
		if (s->up_sent >= s->up_limit) {
			ctimer t = timer_start(c->timeout_ms);
			do {
				c->up_granted = 0; // one from before: the limit it raised is already counted
				int r = pump_one(c, &t);
				if (r == 0) return HW_ERR_TIMEOUT;
				if (r < 0) return r;
				s = stream_find(c, stream_id);
				if (!s) return HW_ERR_CLOSED;
			} while (s->up_sent >= s->up_limit);
		}
		s->up_sent += len;
	} else if (s->type != HW_STREAM_UDP) {
		// The window is counted in packets, on every stream but UDP (a terminal's too, as the
		// server counts it); wait for a CONTINUE when it is spent, for as long as
		// the client was told to wait for anything. What arrives meanwhile is queued, within the
		// queue's budget: a server that withholds the CONTINUE decides neither how long this
		// takes nor how much memory it costs.
		if (s->remaining == 0) {
			ctimer t = timer_start(c->timeout_ms);
			do {
				int r = pump_one(c, &t);
				if (r == 0) return HW_ERR_TIMEOUT;
				if (r < 0) return r;
				s = stream_find(c, stream_id);
				if (!s) return HW_ERR_CLOSED;
			} while (s->remaining == 0);
		}
	}
	return data_send(c, s, data, len, 0);
}

int hw_client_try_send(hw_client *c, uint32_t stream_id, const void *data, size_t len) {
	if (c->closed) return HW_ERR_CLOSED;
	cstream *s = stream_find(c, stream_id);
	if (!s) return HW_ERR_CLOSED;
	if (!c->wt) {
		int r = wq_flush(c, 1);
		if (r != 0) return r;
	}
	if (s->type != HW_STREAM_UDP && s->remaining == 0) return HW_ERR_AGAIN;
	return data_send(c, s, data, len, 1);
}

int hw_client_window(const hw_client *c, uint32_t stream_id, uint32_t *packets) {
	if (c->closed) return HW_ERR_CLOSED;
	if (c->last_sidx < c->nstreams && c->streams[c->last_sidx].id == stream_id) {
		*packets = c->streams[c->last_sidx].type == HW_STREAM_UDP ? UINT32_MAX : c->streams[c->last_sidx].remaining;
		return 0;
	}
	for (size_t i = 0; i < c->nstreams; i++) {
		if (c->streams[i].id != stream_id) continue;
		*packets = c->streams[i].type == HW_STREAM_UDP ? UINT32_MAX : c->streams[i].remaining;
		return 0;
	}
	return HW_ERR_CLOSED;
}

size_t hw_client_unsent(const hw_client *c) {
	return hw_buf_avail(&c->wq);
}

int hw_client_flush(hw_client *c) {
	if (c->closed) return HW_ERR_CLOSED;
	return wq_flush(c, 1);
}

int hw_client_close_stream(hw_client *c, uint32_t stream_id, uint8_t reason) {
	if (c->closed) return HW_ERR_CLOSED;
	int lane = hw_client_stream_lane(c, stream_id);
	stream_forget(c, stream_id);
	uint8_t pkt[HW_WISP_HEADER_LEN + 1];
	return send_packet_lane(c, lane < 0 ? 0 : lane, pkt, hw_wisp_build_close(pkt, stream_id, reason));
}

int hw_client_credit(hw_client *c, uint32_t stream_id, uint64_t limit) {
	if (c->closed) return HW_ERR_CLOSED;
	if (!c->credit) return HW_ERR_INVALID;
	int lane = hw_client_stream_lane(c, stream_id);
	uint8_t pkt[HW_WISP_HEADER_LEN + 8];
	return send_packet_lane(c, lane < 0 ? 0 : lane, pkt, hw_wisp_build_credit(pkt, stream_id, limit));
}

int hw_client_poll(hw_client *c, int timeout_ms, hw_client_event *ev) {
	qevent_free(c, c->last);
	c->last = NULL;
	credit_flush(c);
	qevent *q = queue_pop(c);
	if (q) {
		*ev = q->ev;
		c->last = q;
		if (ev->type == HW_CEV_DATA) credit_take(c, ev->stream_id, ev->len, 1); // ev is the client's own copy
		return 1;
	}
	if (c->closed) return HW_ERR_CLOSED;
	ctimer t = timer_start(timeout_ms);
	int r = next_event(c, &t, ev);
	// The event points into the read buffer. A WebSocket's send never touches it; a session's may.
	if (r == 1 && ev->type == HW_CEV_DATA) credit_take(c, ev->stream_id, ev->len, !c->wt);
	return r;
}

long long hw_client_read_exact(hw_client *c, uint32_t stream_id, uint8_t *out, size_t want, int timeout_ms) {
	size_t got = 0;
	qevent *side_head = NULL;
	qevent *side_tail = NULL;
	int result = 0;
	ctimer t = timer_start(timeout_ms);
	qevent_free(c, c->last);
	c->last = NULL;
	credit_flush(c);
	while (got < want) {
		// Queued events first, then the socket. q is the event's copy when it has one: a queued
		// event is moved, never copied again, and one from the socket is copied only if it has to
		// wait, so everything this call sets aside is inside the queue's budget.
		qevent *q = queue_pop(c);
		hw_client_event ev;
		if (q) {
			ev = q->ev;
		} else {
			result = c->closed ? HW_ERR_CLOSED : next_event(c, &t, &ev);
			if (result == 0) result = HW_ERR_TIMEOUT;
			if (result < 0) break;
			result = 0;
		}
		if (ev.stream_id == stream_id && ev.type == HW_CEV_DATA) {
			size_t take = HW_MIN(ev.len, want - got);
			if (take) memcpy(out + got, ev.data, take);
			got += take;
			if (take == ev.len) {
				qevent_free(c, q);
				credit_take(c, stream_id, take, 1); // ev's bytes are not looked at again
				continue;
			}
			// Keep the rest for the caller's next read.
			if (q) {
				q->ev.data += take;
				q->ev.len -= take;
			} else {
				hw_client_event rest = ev;
				rest.data = ev.data + take;
				rest.len = ev.len - take;
				result = qevent_new(c, &rest, &q);
				if (result != 0) break;
			}
			queue_push_front(c, q);
			credit_take(c, stream_id, take, 1);
			continue;
		}
		if (!q) {
			result = qevent_new(c, &ev, &q);
			if (result != 0) break;
		}
		if (ev.stream_id == stream_id && ev.type == HW_CEV_CLOSE) {
			queue_push_front(c, q); // the caller still gets to see the CLOSE
			break;
		}
		q->next = NULL;
		if (side_tail) {
			side_tail->next = q;
		} else {
			side_head = q;
		}
		side_tail = q;
	}
	// Events for other streams go back to the front, in the order they arrived.
	if (side_head) {
		side_tail->next = c->qhead;
		c->qhead = side_head;
		if (!c->qtail) c->qtail = side_tail;
	}
	if (result < 0 && got == 0) return result;
	return (long long)got;
}
