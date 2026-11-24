/*
 * bench/pump.c - Wisp load generator built on libholywisp-client.
 *
 * One process is one connection to the server under test: a WebSocket (ws://) or a WebTransport
 * session (https://). Five modes:
 *
 *   tp     open N TCP streams to an echo service and keep every one of them full for D seconds,
 *          honouring the server's CONTINUE window and an in-flight byte cap per stream (what a
 *          real client's bufferedAmount check does). Reports bytes sent / received.
 *   up     the same toward a sink (echo --sink), which echoes nothing: what one direction of
 *          uploads costs, without the downloads that an echo brings back. Reports bytes sent.
 *   down   open N TCP streams to a source (echo --source), which sends without being asked, and
 *          read them for D seconds. Reports bytes received.
 *   rtt    one stream, one small message at a time, round-trip latency distribution.
 *   churn  keep K streams in flight: open, echo one byte, close, open another. Reports
 *          completed stream lifecycles per second, and how long each took from its CONNECT to
 *          its echoed byte.
 *
 * With --udp, tp and rtt open Wisp UDP streams (CONNECT type 0x02) to a UDP echo instead:
 *
 *   tp --udp   keep --inflight datagrams (default 32) of --chunk bytes (default 1200) in flight on
 *              each of N UDP streams for D seconds. UDP has no flow control and may drop, so the
 *              load is a closed loop, as a congestion-controlled sender's is: a datagram leaves when
 *              one comes back or is declared lost, which is when three sent after it have come back
 *              or it has been out for --loss-ms (default 200). Each datagram carries its sequence
 *              number and send time. After --warmup-ms the window opens: the pump prints
 *              {"event":"window"} and, D seconds later, {"event":"window_end"} (one line each,
 *              flushed, for the harness to sample the server's CPU at), then stops sending and
 *              waits --drain-ms (default 1000) for what is still on its way. The report counts the
 *              datagrams sent inside the window and those of them that came back at any time:
 *              mib_s is what came back per second of window, loss_pct what did not, and
 *              p50_us / p99_us the round trips under that load.
 *   rtt --udp  one UDP stream, one datagram in flight; one that has not come back in --loss-ms is
 *              counted lost and the next one goes. Reports the rtt fields plus lost.
 *
 * Every mode also reports connect_us, the WebSocket or WebTransport connect and the Wisp handshake,
 * and tp, up and down report first_byte_us: from the first send (down: the CONNECTs) to the first
 * byte that came back.
 *
 * Output is one JSON object on stdout so the harness can parse it.
 *
 *   pump [-s ws://127.0.0.1:6001/ | -s https://127.0.0.1:6001/] [--pin B64|HEX] [--pin-key B64|HEX]
 *        [--insecure] [--v2] --mode tp|up|down|rtt|churn [--streams N] [--duration S]
 *        [--chunk BYTES] [--inflight BYTES|K] [--settle-ms N]
 *        [--udp [--warmup-ms N] [--window-start-us US] [--drain-ms N] [--loss-ms N]] HOST PORT
 *
 * --settle-ms waits after opening the streams before the clock starts and the first byte is sent,
 * so the measurement does not depend on how a server treats DATA that lands while its outbound
 * dial is still in progress. A session's QUIC timers run inside the client's calls, so over
 * WebTransport the wait polls the client instead of sleeping, and discards what it reads.
 */
#define _GNU_SOURCE
#include <holywisp/client.h>
#include <holywisp/hw.h>
#include <holywisp/wisp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_STREAMS   256
#define MAX_KEY_PINS  4
#define CHURN_SAMPLES (4u << 20)

static uint64_t now_us(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000;
}

__attribute__((noreturn)) static void die(const char *what, const char *detail) {
	fprintf(stderr, "pump: %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
	exit(1);
}

typedef struct {
	uint32_t id;
	uint64_t sent;
	uint64_t recv;
} pstream;

static int find_stream(pstream *st, int n, uint32_t id) {
	for (int i = 0; i < n; i++)
		if (st[i].id == id) return i;
	return -1;
}

static int g_settle_ms;
static uint64_t g_connect_us;
static int g_webtransport;

// The packets a stream may send before the next CONTINUE, as the library counts them.
static uint32_t window_of(const hw_client *c, uint32_t sid) {
	uint32_t w = 0;
	if (hw_client_window(c, sid, &w) != 0) die("stream gone", NULL);
	return w;
}

// --settle-ms. A WebSocket sleeps; a session keeps its QUIC timers running and drops what comes.
static void settle(hw_client *c) {
	if (!g_settle_ms) return;
	if (!g_webtransport) {
		usleep((useconds_t)g_settle_ms * 1000);
		return;
	}
	uint64_t until = now_us() + (uint64_t)g_settle_ms * 1000;
	hw_client_event ev;
	for (uint64_t t = now_us(); t < until; t = now_us()) {
		int r = hw_client_poll(c, (int)((until - t + 999) / 1000), &ev);
		if (r < 0) die("connection lost", NULL);
		if (r > 0 && ev.type == HW_CEV_CLOSE) die("stream closed", hw_close_reason_str(ev.reason));
	}
}

static void open_streams(hw_client *c, const char *host, uint16_t port, pstream *st, int nstreams) {
	for (int i = 0; i < nstreams; i++) {
		if (hw_client_open(c, HW_STREAM_TCP, host, port, &st[i].id) != 0) die("open failed", NULL);
		st[i].sent = st[i].recv = 0;
	}
}

// tp and up: keep every stream's window and in-flight cap full for the duration. An echo's bytes
// come back (tp); a sink's never do (up), and then only the window holds a stream back.
static int run_send(hw_client *c, const char *host, uint16_t port, int nstreams, int duration_s, size_t chunk,
                    uint64_t inflight_cap, int echoed) {
	pstream st[MAX_STREAMS];
	uint8_t *buf = malloc(chunk);
	if (!buf) die("oom", NULL);
	for (size_t i = 0; i < chunk; i++) buf[i] = (uint8_t)(i * 31 + 7);
	uint32_t window = hw_client_buffer_size(c);
	open_streams(c, host, port, st, nstreams);
	settle(c);
	uint64_t start = now_us(), deadline = start + (uint64_t)duration_s * 1000000ull;
	uint64_t total_sent = 0, total_recv = 0, last_progress = start, stalled_at = 0, first_byte = 0;
	int stalls = 0;
	hw_client_event ev;
	while (now_us() < deadline) {
		int progressed = 0;
		for (int i = 0; i < nstreams; i++) {
			pstream *s = &st[i];
			if (window_of(c, s->id) == 0 || (echoed && s->sent - s->recv + chunk > inflight_cap)) continue;
			if (hw_client_send(c, s->id, buf, chunk) != 0) die("send failed", NULL);
			s->sent += chunk;
			total_sent += chunk;
			progressed = 1;
		}
		int r;
		while ((r = hw_client_poll(c, progressed ? 0 : 20, &ev)) > 0) {
			if (ev.type == HW_CEV_DATA) {
				int i = find_stream(st, nstreams, ev.stream_id);
				if (i >= 0) st[i].recv += ev.len;
				if (!first_byte) first_byte = now_us() - start;
				total_recv += ev.len;
				progressed = 1;
			} else if (ev.type == HW_CEV_CONTINUE) {
				progressed = 1;
			} else if (ev.type == HW_CEV_CLOSE) {
				fprintf(stderr, "pump: stream %u closed: %s\n", ev.stream_id, hw_close_reason_str(ev.reason));
				return 1;
			}
			if (progressed) break; // go refill before draining everything
		}
		if (r < 0) die("connection lost", NULL);
		uint64_t t = now_us();
		if (progressed) {
			last_progress = t;
		} else if (t - last_progress > 2000000ull) {
			// Every stream has spent its window and the server has not sent a CONTINUE for 2 s:
			// a flow-control stall. Recorded, not fatal; the throughput number carries it.
			if (!stalled_at) stalled_at = t - start;
			stalls++;
			last_progress = t;
		}
	}
	uint64_t el = now_us() - start;
	uint64_t counted = echoed ? total_recv : total_sent;
	printf("{\"mode\":\"%s\",\"streams\":%d,\"elapsed_us\":%llu,\"sent\":%llu,\"received\":%llu,"
	       "\"window\":%u,\"mib_s\":%.2f,\"stalls\":%d,\"stalled_at_us\":%llu,\"connect_us\":%llu,"
	       "\"first_byte_us\":%llu}\n",
	       echoed ? "tp" : "up", nstreams, (unsigned long long)el, (unsigned long long)total_sent,
	       (unsigned long long)total_recv, window, (double)counted / 1048576.0 / ((double)el / 1e6), stalls,
	       (unsigned long long)stalled_at, (unsigned long long)g_connect_us, (unsigned long long)first_byte);
	for (int i = 0; i < nstreams; i++) hw_client_close_stream(c, st[i].id, HW_CLOSE_VOLUNTARY);
	free(buf);
	return 0;
}

// down: read N streams from a source for the duration. The first byte is timed from the CONNECTs;
// what arrives during --settle-ms is not counted.
static int run_down(hw_client *c, const char *host, uint16_t port, int nstreams, int duration_s) {
	pstream st[MAX_STREAMS];
	uint64_t opened = now_us();
	open_streams(c, host, port, st, nstreams);
	hw_client_event ev;
	uint64_t first_byte = 0;
	while (!first_byte) {
		int r = hw_client_poll(c, 5000, &ev);
		if (r <= 0) die(r < 0 ? "connection lost" : "no byte from the source in 5 s", NULL);
		if (ev.type == HW_CEV_CLOSE) die("stream closed", hw_close_reason_str(ev.reason));
		if (ev.type == HW_CEV_DATA) first_byte = now_us() - opened;
	}
	uint64_t until = now_us() + (uint64_t)g_settle_ms * 1000;
	while (now_us() < until) {
		int r = hw_client_poll(c, 10, &ev);
		if (r < 0) die("connection lost", NULL);
		if (r > 0 && ev.type == HW_CEV_CLOSE) die("stream closed", hw_close_reason_str(ev.reason));
	}
	uint64_t start = now_us(), deadline = start + (uint64_t)duration_s * 1000000ull, total = 0;
	int stalls = 0;
	for (uint64_t t = start; t < deadline; t = now_us()) {
		int r = hw_client_poll(c, (int)HW_MIN((deadline - t + 999) / 1000, 2000), &ev);
		if (r < 0) die("connection lost", NULL);
		if (r == 0) {
			stalls += now_us() - t >= 2000000ull; // two seconds without a byte
			continue;
		}
		if (ev.type == HW_CEV_CLOSE) {
			fprintf(stderr, "pump: stream %u closed: %s\n", ev.stream_id, hw_close_reason_str(ev.reason));
			return 1;
		}
		if (ev.type != HW_CEV_DATA) continue;
		int i = find_stream(st, nstreams, ev.stream_id);
		if (i >= 0) st[i].recv += ev.len;
		total += ev.len;
	}
	uint64_t el = now_us() - start;
	printf("{\"mode\":\"down\",\"streams\":%d,\"elapsed_us\":%llu,\"received\":%llu,\"mib_s\":%.2f,\"stalls\":%d,"
	       "\"connect_us\":%llu,\"first_byte_us\":%llu}\n",
	       nstreams, (unsigned long long)el, (unsigned long long)total, (double)total / 1048576.0 / ((double)el / 1e6),
	       stalls, (unsigned long long)g_connect_us, (unsigned long long)first_byte);
	for (int i = 0; i < nstreams; i++) hw_client_close_stream(c, st[i].id, HW_CLOSE_VOLUNTARY);
	return 0;
}

static int cmp_u64(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return x < y ? -1 : x > y;
}

static int run_rtt(hw_client *c, const char *host, uint16_t port, int duration_s, size_t chunk) {
	uint32_t sid;
	if (hw_client_open(c, HW_STREAM_TCP, host, port, &sid) != 0) die("open failed", NULL);
	settle(c);
	size_t cap = 4u << 20, n = 0;
	uint64_t *samples = malloc(cap * sizeof *samples);
	uint8_t *buf = malloc(chunk), *in = malloc(chunk);
	if (!samples || !buf || !in) die("oom", NULL);
	memset(buf, 0x5a, chunk);
	int stalls = 0;
	uint64_t start = now_us(), deadline = start + (uint64_t)duration_s * 1000000ull;
	hw_client_event ev;
	while (now_us() < deadline && n < cap) {
		if (window_of(c, sid) == 0) {
			// Wait up to 1 s for the server's CONTINUE. A server that never sends it after exactly
			// one window has a flow-control bug; measure on a fresh stream and count the stall.
			uint64_t until = now_us() + 1000000ull;
			while (window_of(c, sid) == 0 && now_us() < until) {
				int r = hw_client_poll(c, 100, &ev);
				if (r < 0) die("connection lost", NULL);
				if (r > 0 && ev.type == HW_CEV_CLOSE) die("stream closed", hw_close_reason_str(ev.reason));
			}
			if (window_of(c, sid) == 0) {
				stalls++;
				hw_client_close_stream(c, sid, HW_CLOSE_VOLUNTARY);
				if (hw_client_open(c, HW_STREAM_TCP, host, port, &sid) != 0) die("open failed", NULL);
				settle(c);
			}
		}
		uint64_t t0 = now_us();
		if (hw_client_send(c, sid, buf, chunk) != 0) die("send failed", NULL);
		long long got = hw_client_read_exact(c, sid, in, chunk, 5000);
		if (got != (long)chunk) die("echo failed", NULL);
		samples[n++] = now_us() - t0;
		// read_exact queues the CONTINUE events it skipped past (the library has counted them);
		// drain them without blocking.
		int r;
		while ((r = hw_client_poll(c, 0, &ev)) > 0) {
		}
		if (r < 0) die("connection lost", NULL);
	}
	uint64_t el = now_us() - start;
	qsort(samples, n, sizeof *samples, cmp_u64);
	double sum = 0;
	for (size_t i = 0; i < n; i++) sum += (double)samples[i];
#define PCT(p) ((unsigned long long)samples[(size_t)((double)(n - 1) * (p))])
	printf("{\"mode\":\"rtt\",\"bytes\":%zu,\"elapsed_us\":%llu,\"count\":%zu,\"mean_us\":%.2f,\"p50_us\":%llu,"
	       "\"p90_us\":%llu,\"p99_us\":%llu,\"p999_us\":%llu,\"max_us\":%llu,\"rps\":%.1f,\"stalls\":%d,"
	       "\"connect_us\":%llu}\n",
	       chunk, (unsigned long long)el, n, sum / (double)n, PCT(0.50), PCT(0.90), PCT(0.99), PCT(0.999),
	       (unsigned long long)samples[n - 1], (double)n / ((double)el / 1e6), stalls,
	       (unsigned long long)g_connect_us);
#undef PCT
	hw_client_close_stream(c, sid, HW_CLOSE_VOLUNTARY);
	free(samples);
	free(buf);
	free(in);
	return 0;
}

static int run_churn(hw_client *c, const char *host, uint16_t port, int duration_s, int k) {
	uint32_t ids[MAX_STREAMS];
	uint64_t opened[MAX_STREAMS];
	uint8_t one = 0x42;
	uint64_t completed = 0, failed = 0;
	uint64_t *samples = malloc(CHURN_SAMPLES * sizeof *samples); // CONNECT to echoed byte, per stream
	size_t n = 0;
	if (!samples) die("oom", NULL);
	for (int i = 0; i < k; i++) {
		opened[i] = now_us();
		if (hw_client_open(c, HW_STREAM_TCP, host, port, &ids[i]) != 0) die("open failed", NULL);
		if (hw_client_send(c, ids[i], &one, 1) != 0) die("send failed", NULL);
	}
	uint64_t start = now_us(), deadline = start + (uint64_t)duration_s * 1000000ull;
	hw_client_event ev;
	while (now_us() < deadline) {
		int r = hw_client_poll(c, 100, &ev);
		if (r < 0) die("connection lost", NULL);
		if (r == 0) continue;
		if (ev.type != HW_CEV_DATA && ev.type != HW_CEV_CLOSE) continue;
		if (ev.stream_id == 0) die("connection closed by server", NULL);
		int slot = -1;
		for (int j = 0; j < k; j++)
			if (ids[j] == ev.stream_id) slot = j;
		if (slot < 0) continue;
		uint64_t t = now_us();
		if (ev.type == HW_CEV_DATA) {
			completed++;
			if (n < CHURN_SAMPLES) samples[n++] = t - opened[slot];
			hw_client_close_stream(c, ev.stream_id, HW_CLOSE_VOLUNTARY);
		} else {
			failed++;
		}
		opened[slot] = t;
		if (hw_client_open(c, HW_STREAM_TCP, host, port, &ids[slot]) != 0) die("open failed", NULL);
		if (hw_client_send(c, ids[slot], &one, 1) != 0) die("send failed", NULL);
	}
	uint64_t el = now_us() - start;
	qsort(samples, n, sizeof *samples, cmp_u64);
#define PCT(p) (n ? (unsigned long long)samples[(size_t)((double)(n - 1) * (p))] : 0ull)
	printf("{\"mode\":\"churn\",\"inflight\":%d,\"elapsed_us\":%llu,\"completed\":%llu,\"failed\":%llu,"
	       "\"per_s\":%.1f,\"open_p50_us\":%llu,\"open_p99_us\":%llu,\"connect_us\":%llu}\n",
	       k, (unsigned long long)el, (unsigned long long)completed, (unsigned long long)failed,
	       (double)completed / ((double)el / 1e6), PCT(0.50), PCT(0.99), (unsigned long long)g_connect_us);
#undef PCT
	free(samples);
	return 0;
}

// ---- UDP streams ---------------------------------------------------------------------------------
// A datagram: sequence number (u64 LE), send time in microseconds (u64 LE), then a pattern.

#define UDP_HDR     16
#define UDP_RING    (1u << 20) // send times of the datagrams not yet resolved, by seq % UDP_RING
#define UDP_SEQ_MAX (1u << 28) // per stream: 256 Mi datagrams, 32 MiB of bitmap
#define UDP_REORDER 3          // declared lost once this many sent after it have come back
#define UDP_SAMPLES (8u << 20)

static int g_warmup_ms, g_drain_ms = 1000, g_loss_ms = 200;
static uint64_t g_window_start_us; // CLOCK_MONOTONIC, shared by every pump in a multi-client row

typedef struct {
	uint32_t id;
	uint64_t next;     // next seq to send
	uint64_t lo;       // oldest seq neither back nor declared lost
	uint64_t hi;       // highest seq back, +1 (0: none yet)
	uint64_t inflight; // sent, not back, not declared lost
	uint8_t *back;     // bitmap: came back
	uint64_t *sent_at; // ring
} ustream;

static void put_le64(uint8_t *p, uint64_t v) {
	for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint64_t get_le64(const uint8_t *p) {
	uint64_t v = 0;
	for (int i = 7; i >= 0; i--) v = v << 8 | p[i];
	return v;
}

static void event_line(const char *name) {
	printf("{\"event\":\"%s\"}\n", name);
	fflush(stdout);
}

// Move lo past what is resolved: back, or lost by the reorder or the time threshold.
static void udp_resolve(ustream *s, uint64_t t, uint64_t *declared) {
	while (s->lo < s->next) {
		uint64_t q = s->lo;
		if (s->back[q >> 3] & (1u << (q & 7))) {
			s->lo++;
			continue;
		}
		if (q + UDP_REORDER < s->hi || t - s->sent_at[q % UDP_RING] >= (uint64_t)g_loss_ms * 1000 ||
		    s->next - q >= UDP_RING) {
			s->inflight--;
			(*declared)++;
			s->lo++;
			continue;
		}
		break;
	}
}

static int run_udp_tp(hw_client *c, const char *host, uint16_t port, int nstreams, int duration_s, size_t chunk,
                      uint64_t k) {
	if (chunk < UDP_HDR) die("--udp needs --chunk of 16 bytes or more", NULL);
	ustream st[MAX_STREAMS];
	uint8_t *buf = malloc(chunk);
	uint64_t *samples = malloc(UDP_SAMPLES * sizeof *samples);
	if (!buf || !samples) die("oom", NULL);
	for (size_t i = 0; i < chunk; i++) buf[i] = (uint8_t)(i * 31 + 7);
	for (int i = 0; i < nstreams; i++) {
		memset(&st[i], 0, sizeof st[i]);
		if (hw_client_open(c, HW_STREAM_UDP, host, port, &st[i].id) != 0) die("open failed", NULL);
		st[i].back = calloc(UDP_SEQ_MAX / 8, 1);
		st[i].sent_at = malloc(UDP_RING * sizeof(uint64_t));
		if (!st[i].back || !st[i].sent_at) die("oom", NULL);
	}
	settle(c);
	uint64_t start = now_us();
	uint64_t w_open = g_window_start_us ? g_window_start_us : start + (uint64_t)g_warmup_ms * 1000;
	if (w_open < start) die("--window-start-us passed before the streams were ready", NULL);
	uint64_t w_close = w_open + (uint64_t)duration_s * 1000000ull;
	uint64_t drain_end = w_close + (uint64_t)g_drain_ms * 1000;
	// Per stream, the seqs that were sent inside the window: [w_lo, w_hi).
	uint64_t w_lo[MAX_STREAMS], w_hi[MAX_STREAMS];
	for (int i = 0; i < nstreams; i++) w_lo[i] = w_hi[i] = UINT64_MAX;
	int phase = 0; // 0 warmup, 1 window, 2 drain
	uint64_t sent_w = 0, back_w = 0, back_all = 0, late = 0, declared = 0, dup = 0, bad = 0, first_byte = 0,
	         last_back = start;
	size_t n = 0;
	int stalls = 0;
	hw_client_event ev;
	for (;;) {
		uint64_t t = now_us();
		if (phase == 0 && t >= w_open) {
			for (int i = 0; i < nstreams; i++) w_lo[i] = st[i].next;
			event_line("window");
			phase = 1;
		}
		if (phase == 1 && t >= w_close) {
			for (int i = 0; i < nstreams; i++) w_hi[i] = st[i].next;
			event_line("window_end");
			phase = 2;
		}
		if (phase == 2 && t >= drain_end) break;
		int sent_any = 0;
		if (phase < 2) {
			for (int i = 0; i < nstreams; i++) {
				ustream *s = &st[i];
				while (s->inflight < k) {
					if (s->next >= UDP_SEQ_MAX) die("too many datagrams for one stream", NULL);
					uint64_t ts = now_us();
					put_le64(buf, s->next);
					put_le64(buf + 8, ts);
					int r = hw_client_send(c, s->id, buf, chunk);
					if (r == HW_ERR_TIMEOUT) break; // a WebTransport session's queue is full
					if (r != 0) die("send failed", NULL);
					s->sent_at[s->next % UDP_RING] = ts;
					s->next++;
					s->inflight++;
					if (phase == 1) sent_w++;
					sent_any = 1;
				}
			}
		}
		// Wait for what comes back: not at all when something was just sent (go read and refill),
		// otherwise up to 10 ms, which is also how late a time-threshold loss may be declared.
		int timeout = sent_any ? 0 : 10;
		int r;
		while ((r = hw_client_poll(c, timeout, &ev)) > 0) {
			timeout = 0;
			if (ev.type == HW_CEV_CLOSE) {
				fprintf(stderr, "pump: stream %u closed: %s\n", ev.stream_id, hw_close_reason_str(ev.reason));
				return 1;
			}
			if (ev.type != HW_CEV_DATA) continue;
			int i;
			for (i = 0; i < nstreams && st[i].id != ev.stream_id; i++) {
			}
			if (i == nstreams) continue;
			ustream *s = &st[i];
			if (ev.len != chunk) {
				bad++;
				continue;
			}
			uint64_t q = get_le64(ev.data), ts = get_le64(ev.data + 8), now = now_us();
			if (q >= s->next) {
				bad++;
				continue;
			}
			if (s->back[q >> 3] & (1u << (q & 7))) {
				dup++;
				continue;
			}
			s->back[q >> 3] |= (uint8_t)(1u << (q & 7));
			if (!first_byte) first_byte = now - start;
			last_back = now;
			back_all++;
			if (q >= s->lo) {
				s->inflight--;
			} else {
				late++; // already declared lost; delivered all the same
			}
			if (q + 1 > s->hi) s->hi = q + 1;
			if (q >= w_lo[i] && q < w_hi[i]) {
				back_w++;
				if (n < UDP_SAMPLES) samples[n++] = now - ts;
			}
		}
		if (r < 0) die("connection lost", NULL);
		uint64_t t2 = now_us();
		for (int i = 0; i < nstreams; i++) udp_resolve(&st[i], t2, &declared);
		if (t2 - last_back > 2000000ull && phase < 2) {
			stalls++; // two seconds without a datagram back: everything sent in them is lost
			last_back = t2;
		}
	}
	uint64_t el = w_close - w_open, sent_all = 0;
	for (int i = 0; i < nstreams; i++) sent_all += st[i].next;
	qsort(samples, n, sizeof *samples, cmp_u64);
#define PCT(p) (n ? (unsigned long long)samples[(size_t)((double)(n - 1) * (p))] : 0ull)
	// sent_all and received_all: the whole run, warmup and drain included, for a count that has
	// no window edges to line up with (the harness compares them with the echo's).
	printf("{\"mode\":\"udp\",\"streams\":%d,\"chunk\":%zu,\"inflight\":%llu,\"elapsed_us\":%llu,"
	       "\"window_open_us\":%llu,\"window_close_us\":%llu,\"sent\":%llu,"
	       "\"received\":%llu,\"lost\":%llu,\"loss_pct\":%.4f,\"late\":%llu,\"duplicates\":%llu,\"bad\":%llu,"
	       "\"sent_all\":%llu,\"received_all\":%llu,"
	       "\"mib_s\":%.2f,\"offered_mib_s\":%.2f,\"p50_us\":%llu,\"p99_us\":%llu,\"stalls\":%d,"
	       "\"connect_us\":%llu,\"first_byte_us\":%llu}\n",
	       nstreams, chunk, (unsigned long long)k, (unsigned long long)el, (unsigned long long)w_open,
	       (unsigned long long)w_close, (unsigned long long)sent_w, (unsigned long long)back_w,
	       (unsigned long long)(sent_w - back_w), sent_w ? 100.0 * (double)(sent_w - back_w) / (double)sent_w : 0.0,
	       (unsigned long long)late, (unsigned long long)dup, (unsigned long long)bad, (unsigned long long)sent_all,
	       (unsigned long long)back_all, (double)back_w * (double)chunk / 1048576.0 / ((double)el / 1e6),
	       (double)sent_w * (double)chunk / 1048576.0 / ((double)el / 1e6), PCT(0.50), PCT(0.99), stalls,
	       (unsigned long long)g_connect_us, (unsigned long long)first_byte);
#undef PCT
	(void)declared;
	for (int i = 0; i < nstreams; i++) {
		hw_client_close_stream(c, st[i].id, HW_CLOSE_VOLUNTARY);
		free(st[i].back);
		free(st[i].sent_at);
	}
	free(buf);
	free(samples);
	return 0;
}

static int run_udp_rtt(hw_client *c, const char *host, uint16_t port, int duration_s, size_t chunk) {
	if (chunk < UDP_HDR) die("--udp needs --chunk of 16 bytes or more", NULL);
	uint32_t sid;
	if (hw_client_open(c, HW_STREAM_UDP, host, port, &sid) != 0) die("open failed", NULL);
	settle(c);
	size_t cap = 4u << 20, n = 0;
	uint64_t *samples = malloc(cap * sizeof *samples);
	uint8_t *buf = malloc(chunk);
	if (!samples || !buf) die("oom", NULL);
	memset(buf, 0x5a, chunk);
	uint64_t lost = 0, late = 0, seq = 0;
	uint64_t start = now_us(), deadline = start + (uint64_t)duration_s * 1000000ull;
	hw_client_event ev;
	while (now_us() < deadline && n < cap) {
		put_le64(buf, seq);
		uint64_t t0 = now_us();
		put_le64(buf + 8, t0);
		if (hw_client_send(c, sid, buf, chunk) != 0) die("send failed", NULL);
		uint64_t until = t0 + (uint64_t)g_loss_ms * 1000;
		int got = 0;
		for (uint64_t t = t0; !got && t < until; t = now_us()) {
			// Milliseconds are too coarse to wait in, but a WebSocket's poll with 0 does not block:
			// wait in whole milliseconds and let the event cut it short.
			int r = hw_client_poll(c, (int)((until - t + 999) / 1000), &ev);
			if (r < 0) die("connection lost", NULL);
			if (r == 0) continue;
			if (ev.type == HW_CEV_CLOSE) die("stream closed", hw_close_reason_str(ev.reason));
			if (ev.type != HW_CEV_DATA || ev.stream_id != sid || ev.len != chunk) continue;
			if (get_le64(ev.data) == seq) {
				got = 1;
			} else if (get_le64(ev.data) < seq) {
				late++; // counted lost already: it came after --loss-ms
			}
		}
		if (got) {
			samples[n++] = now_us() - t0;
		} else {
			lost++;
		}
		seq++;
	}
	uint64_t el = now_us() - start;
	if (!n) {
		// A server that holds each answer until the client sends again (an unflushed write) has
		// every one of them come back late, as the next one goes out.
		fprintf(stderr, "pump: no datagram came back within %d ms; %llu of %llu came back later\n", g_loss_ms,
		        (unsigned long long)late, (unsigned long long)seq);
		exit(1);
	}
	qsort(samples, n, sizeof *samples, cmp_u64);
	double sum = 0;
	for (size_t i = 0; i < n; i++) sum += (double)samples[i];
#define PCT(p) ((unsigned long long)samples[(size_t)((double)(n - 1) * (p))])
	printf("{\"mode\":\"rtt\",\"udp\":1,\"bytes\":%zu,\"elapsed_us\":%llu,\"count\":%zu,\"lost\":%llu,\"late\":%llu,"
	       "\"mean_us\":%.2f,\"p50_us\":%llu,\"p90_us\":%llu,\"p99_us\":%llu,\"p999_us\":%llu,\"max_us\":%llu,"
	       "\"rps\":%.1f,\"stalls\":0,\"connect_us\":%llu}\n",
	       chunk, (unsigned long long)el, n, (unsigned long long)lost, (unsigned long long)late, sum / (double)n,
	       PCT(0.50), PCT(0.90), PCT(0.99), PCT(0.999), (unsigned long long)samples[n - 1],
	       (double)n / ((double)el / 1e6), (unsigned long long)g_connect_us);
#undef PCT
	hw_client_close_stream(c, sid, HW_CLOSE_VOLUNTARY);
	free(samples);
	free(buf);
	return 0;
}

// A SHA-256 as base64 or hex, as holywisp-client's --pin takes it.
static int parse_hash(const char *s, uint8_t out[32]) {
	static const char hex[] = "0123456789abcdef0123456789ABCDEF";
	static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t n = strlen(s);
	if (n == 64) {
		for (size_t i = 0; i < 64; i++) {
			const char *q = strchr(hex, s[i]);
			if (!q) return -1;
			int v = (int)(q - hex) & 15;
			out[i / 2] = (uint8_t)(i % 2 ? out[i / 2] | v : v << 4);
		}
		return 0;
	}
	uint32_t acc = 0;
	int bits = 0;
	size_t got = 0;
	for (size_t i = 0; i < n && s[i] != '='; i++) {
		const char *q = strchr(b64, s[i]);
		if (!q) return -1;
		acc = acc << 6 | (uint32_t)(q - b64);
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (got == 32) return -1;
			out[got++] = (uint8_t)(acc >> bits);
		}
	}
	return got == 32 ? 0 : -1;
}

int main(int argc, char **argv) {
	const char *url = "ws://127.0.0.1:6001/";
	const char *mode = "tp";
	int streams = 1, duration = 10, v2 = 0, insecure = 0, udp = 0;
	size_t chunk = 0;
	uint64_t inflight = 0;
	uint8_t pin[32], key_pins[32 * MAX_KEY_PINS];
	int has_pin = 0;
	size_t key_pin_count = 0;
	const char *pos[2] = {NULL, NULL};
	int npos = 0;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (!strcmp(a, "-s") && i + 1 < argc)
			url = argv[++i];
		else if (!strcmp(a, "--v2"))
			v2 = 1;
		else if (!strcmp(a, "--mode") && i + 1 < argc)
			mode = argv[++i];
		else if (!strcmp(a, "--streams") && i + 1 < argc)
			streams = atoi(argv[++i]);
		else if (!strcmp(a, "--duration") && i + 1 < argc)
			duration = atoi(argv[++i]);
		else if (!strcmp(a, "--chunk") && i + 1 < argc)
			chunk = (size_t)strtoull(argv[++i], NULL, 10);
		else if (!strcmp(a, "--inflight") && i + 1 < argc)
			inflight = strtoull(argv[++i], NULL, 10);
		else if (!strcmp(a, "--settle-ms") && i + 1 < argc)
			g_settle_ms = atoi(argv[++i]);
		else if (!strcmp(a, "--pin") && i + 1 < argc) {
			if (parse_hash(argv[++i], pin) != 0) die("bad --pin", argv[i]);
			has_pin = 1;
		} else if (!strcmp(a, "--pin-key") && i + 1 < argc) {
			const char *k = argv[++i];
			if (!strncmp(k, "sha256//", 8)) k += 8;
			if (key_pin_count == MAX_KEY_PINS || parse_hash(k, key_pins + 32 * key_pin_count) != 0)
				die("bad --pin-key", argv[i]);
			key_pin_count++;
		} else if (!strcmp(a, "--insecure"))
			insecure = 1;
		else if (!strcmp(a, "--udp"))
			udp = 1;
		else if (!strcmp(a, "--warmup-ms") && i + 1 < argc)
			g_warmup_ms = atoi(argv[++i]);
		else if (!strcmp(a, "--window-start-us") && i + 1 < argc)
			g_window_start_us = strtoull(argv[++i], NULL, 10);
		else if (!strcmp(a, "--drain-ms") && i + 1 < argc)
			g_drain_ms = atoi(argv[++i]);
		else if (!strcmp(a, "--loss-ms") && i + 1 < argc)
			g_loss_ms = atoi(argv[++i]);
		else if (a[0] == '-')
			die("unknown option", a);
		else if (npos < 2)
			pos[npos++] = a;
	}
	if (npos != 2 || streams < 1 || streams > MAX_STREAMS) die("usage: pump [opts] HOST PORT", NULL);
	if (!strcmp(mode, "churn") && inflight > MAX_STREAMS) die("churn: --inflight is at most 256 streams", NULL);
	if (udp && strcmp(mode, "tp") && strcmp(mode, "rtt")) die("--udp goes with --mode tp or rtt", NULL);
	if (udp && (inflight > UDP_RING / 2 || g_loss_ms < 1 || g_warmup_ms < 0 || g_drain_ms < 0))
		die("bad --udp option", NULL);
	if (g_window_start_us && (!udp || strcmp(mode, "tp"))) die("--window-start-us goes with UDP throughput", NULL);

	// ws://host:port/path, or https:// for WebTransport
	g_webtransport = !strncmp(url, "https://", 8);
	char hostbuf[256], pathbuf[256] = "/";
	const char *p = strstr(url, "://");
	p = p ? p + 3 : url;
	const char *slash = strchr(p, '/');
	size_t hl = slash ? (size_t)(slash - p) : strlen(p);
	if (hl >= sizeof hostbuf) die("bad url", url);
	memcpy(hostbuf, p, hl);
	hostbuf[hl] = 0;
	if (slash) snprintf(pathbuf, sizeof pathbuf, "%s", slash);
	char *colon = strrchr(hostbuf, ':');
	uint16_t sport = g_webtransport ? 443 : 6001;
	if (colon) {
		*colon = 0;
		sport = (uint16_t)atoi(colon + 1);
	}
	if (g_webtransport && !has_pin && !key_pin_count && !insecure)
		die("an https:// server needs --pin, --pin-key or --insecure", NULL);

	hw_client_opts o;
	hw_client_opts_defaults(&o);
	o.host = hostbuf;
	o.port = sport;
	o.path = pathbuf;
	o.v2 = v2;
	o.max_message = 2u << 20;
	o.webtransport = g_webtransport;
	o.pin_sha256 = has_pin ? pin : NULL;
	o.key_pins_sha256 = key_pin_count ? key_pins : NULL;
	o.key_pin_count = key_pin_count;
	char err[256];
	uint64_t t0 = now_us();
	hw_client *c = hw_client_connect(&o, err, sizeof err);
	if (!c) die("connect failed", err);
	g_connect_us = now_us() - t0;

	int rc;
	uint16_t port = (uint16_t)atoi(pos[1]);
	if (udp && !strcmp(mode, "tp"))
		rc = run_udp_tp(c, pos[0], port, streams, duration, chunk ? chunk : 1200, inflight ? inflight : 32);
	else if (udp)
		rc = run_udp_rtt(c, pos[0], port, duration, chunk ? chunk : 64);
	else if (!strcmp(mode, "tp"))
		rc = run_send(c, pos[0], port, streams, duration, chunk ? chunk : 64 * 1024, inflight ? inflight : 4u << 20, 1);
	else if (!strcmp(mode, "up"))
		rc = run_send(c, pos[0], port, streams, duration, chunk ? chunk : 64 * 1024, 0, 0);
	else if (!strcmp(mode, "down"))
		rc = run_down(c, pos[0], port, streams, duration);
	else if (!strcmp(mode, "rtt"))
		rc = run_rtt(c, pos[0], port, duration, chunk ? chunk : 64);
	else if (!strcmp(mode, "churn"))
		rc = run_churn(c, pos[0], port, duration, inflight ? (int)inflight : 32);
	else
		die("unknown mode", mode);
	hw_client_free(c);
	return rc;
}
