/*
 * GET /stats: hw_server_stats as JSON. Fields are only ever added, never renamed or moved to
 * another object, because the edges' wispstats and anything else that polls it read them by name.
 * Nothing in it names a file, a mark or a secret: on a deploy that is not an edge it may be public.
 */
#include "holywisp/buf.h"
#include "holywisp/hw.h"
#include "holywisp/wisp.h"

#include "internal.h"

#include <stdlib.h>
#include <string.h>

static const char DIGITS2[201] =
    "0001020304050607080910111213141516171819202122232425262728293031323334353637383940414243444546474849"
    "5051525354555657585960616263646566676869707172737475767778798081828384858687888990919293949596979899";

static inline char *put_u64(char *p, uint64_t v) {
	if (v < 10) {
		*p++ = (char)('0' + v);
		return p;
	}
	if (v < 100) {
		memcpy(p, DIGITS2 + v * 2, 2);
		return p + 2;
	}
	char tmp[20];
	char *t = tmp + sizeof(tmp);
	while (v >= 100) {
		uint64_t q = v / 100;
		uint64_t r = v - q * 100;
		t -= 2;
		memcpy(t, DIGITS2 + r * 2, 2);
		v = q;
	}
	if (v >= 10) {
		t -= 2;
		memcpy(t, DIGITS2 + v * 2, 2);
	} else {
		*--t = (char)('0' + v);
	}
	size_t n = (size_t)((tmp + sizeof(tmp)) - t);
	memcpy(p, t, n);
	return p + n;
}

static inline char *put_i64(char *p, int64_t v) {
	if (v < 0) {
		*p++ = '-';
		return put_u64(p, (uint64_t)(-(v + 1)) + 1u);
	}
	return put_u64(p, (uint64_t)v);
}

static inline char *put_raw(char *p, const char *s, size_t n) {
	memcpy(p, s, n);
	return p + n;
}

typedef struct {
	hw_buf *b;
	char *base;
	char *p;
	char *end;
	int failed;
} json_out;

static int jensure(json_out *j, size_t need) {
	if (j->failed) return 0;
	if (j->p && (size_t)(j->end - j->p) >= need) return 1;
	if (j->p) {
		hw_buf_commit(j->b, (size_t)(j->p - j->base));
		j->base = j->p = j->end = NULL;
	}
	if (hw_buf_reserve(j->b, need) != 0) {
		j->failed = 1;
		return 0;
	}
	j->base = (char *)hw_buf_tail(j->b);
	j->p = j->base;
	j->end = j->base + hw_buf_room(j->b);
	return 1;
}

static inline void jcommit(json_out *j) {
	if (!j->failed && j->p) {
		hw_buf_commit(j->b, (size_t)(j->p - j->base));
		j->base = j->p = j->end = NULL;
	}
}

#define JPUT_LIT(p, s) put_raw((p), (s), sizeof(s) - 1)

static inline char *put_str(char *p, const char *s) {
	size_t n = strlen(s);
	memcpy(p, s, n);
	return p + n;
}

static inline char *put_int_or_null(char *p, int64_t ms) {
	if (ms >= 0) return put_i64(p, ms);
	return JPUT_LIT(p, "null");
}

const uint32_t HW_STATS_HIST_BOUNDS_MS[HW_STATS_HIST_BUCKETS - 1] = {1,   2,   5,    10,   20,   50,   100,
                                                                     200, 500, 1000, 2000, 5000, 10000};

static inline int hist_bucket(uint64_t us) {
	if (us <= 1000ULL) return 0;
	if (us <= 50000ULL) {
		if (us <= 5000ULL) return (us <= 2000ULL) ? 1 : 2;
		if (us <= 20000ULL) return (us <= 10000ULL) ? 3 : 4;
		return 5;
	}
	if (us <= 1000000ULL) {
		if (us <= 200000ULL) return (us <= 100000ULL) ? 6 : 7;
		return (us <= 500000ULL) ? 8 : 9;
	}
	if (us <= 5000000ULL) return (us <= 2000000ULL) ? 10 : 11;
	return (us <= 10000000ULL) ? 12 : 13;
}

void stats_hist_add(hw_whist *h, uint64_t us) {
	int i = hist_bucket(us);
	HW_WSTAT_ADD(h->n[i], 1);
	HW_WSTAT_ADD(h->sum_us, us);
}

int stats_reason(uint8_t reason) {
	switch (reason) {
	case HW_CLOSE_VOLUNTARY:
		return HW_STATS_REASON_VOLUNTARY;
	case HW_CLOSE_NETWORK_ERROR:
		return HW_STATS_REASON_NETWORK;
	case HW_CLOSE_INVALID_INFO:
		return HW_STATS_REASON_INVALID;
	case HW_CLOSE_UNREACHABLE:
		return HW_STATS_REASON_UNREACHABLE;
	case HW_CLOSE_NO_RESPONSE:
		return HW_STATS_REASON_NO_RESPONSE;
	case HW_CLOSE_REFUSED:
		return HW_STATS_REASON_REFUSED;
	case HW_CLOSE_BLOCKED:
		return HW_STATS_REASON_BLOCKED;
	case HW_CLOSE_THROTTLED:
		return HW_STATS_REASON_THROTTLED;
	default:
		return HW_STATS_REASON_OTHER;
	}
}

typedef struct {
	const char *s;
	size_t n;
} lit_str;

#define LIT(x) {x, sizeof(x) - 1}

static lit_str warp_status_lit(int status) {
	switch (status) {
	case HW_WARP_STATUS_NO_MARK:
		return (lit_str)LIT("noCapability");
	case HW_WARP_STATUS_OK:
		return (lit_str)LIT("ok");
	case HW_WARP_STATUS_MISSING:
		return (lit_str)LIT("missing");
	case HW_WARP_STATUS_UNREADABLE:
		return (lit_str)LIT("unreadable");
	case HW_WARP_STATUS_MALFORMED:
		return (lit_str)LIT("malformed");
	case HW_WARP_STATUS_STALE:
		return (lit_str)LIT("stale");
	default:
		return (lit_str)LIT("off");
	}
}

static lit_str worker_state_lit(int state) {
	switch (state) {
	case HW_WORKER_RUNNING:
		return (lit_str)LIT("running");
	case HW_WORKER_DRAINING:
		return (lit_str)LIT("draining");
	case HW_WORKER_DRAINED:
		return (lit_str)LIT("drained");
	case HW_WORKER_STOPPED:
		return (lit_str)LIT("stopped");
	default:
		return (lit_str)LIT("starting");
	}
}

static void json_reasons(json_out *j, const char *key, size_t key_len, const uint64_t *n) {
	// Worst case: key + 9 uint64s (20 digits each) + fixed labels (~128B) < 400B.
	if (!jensure(j, key_len + 400)) return;
	char *p = j->p;
	*p++ = '"';
	p = put_raw(p, key, key_len);
	p = JPUT_LIT(p, "\":{\"voluntary\":");
	p = put_u64(p, n[0]);
	p = JPUT_LIT(p, ",\"networkError\":");
	p = put_u64(p, n[1]);
	p = JPUT_LIT(p, ",\"invalid\":");
	p = put_u64(p, n[2]);
	p = JPUT_LIT(p, ",\"unreachable\":");
	p = put_u64(p, n[3]);
	p = JPUT_LIT(p, ",\"noResponse\":");
	p = put_u64(p, n[4]);
	p = JPUT_LIT(p, ",\"refused\":");
	p = put_u64(p, n[5]);
	p = JPUT_LIT(p, ",\"blocked\":");
	p = put_u64(p, n[6]);
	p = JPUT_LIT(p, ",\"throttled\":");
	p = put_u64(p, n[7]);
	p = JPUT_LIT(p, ",\"other\":");
	p = put_u64(p, n[8]);
	*p++ = '}';
	j->p = p;
}

static void json_hist(json_out *j, const char *key, size_t key_len, const hw_stats_hist *h) {
	// Worst case: key + 16 uint64s (21 chars each) + fixed labels (~40B) < 440B.
	if (!jensure(j, key_len + 440)) return;
	char *p = j->p;
	*p++ = '"';
	p = put_raw(p, key, key_len);
	p = JPUT_LIT(p, "\":{\"count\":");
	p = put_u64(p, h->count);
	p = JPUT_LIT(p, ",\"sumUs\":");
	p = put_u64(p, h->sum_us);
	p = JPUT_LIT(p, ",\"buckets\":[");
	p = put_u64(p, h->buckets[0]);
	for (int i = 1; i < HW_STATS_HIST_BUCKETS; i++) {
		*p++ = ',';
		p = put_u64(p, h->buckets[i]);
	}
	p = JPUT_LIT(p, "]}");
	j->p = p;
}

// The tunnel's name in the worker's own copy of the state (the stats are answered on its loop),
// or NULL when that does not list the mark now.
static const char *tunnel_name(const hw_worker *w, uint32_t mark) {
	const hw_warp_state *st = w->warp;
	if (!st) return NULL;
	for (int i = 0; i < st->n4; i++) {
		if (st->v4[i].mark == mark) return st->v4[i].name;
	}
	for (int i = 0; i < st->n6; i++) {
		if (st->v6[i].mark == mark) return st->v6[i].name;
	}
	return NULL;
}

#define JREASONS(j, k, arr) json_reasons((j), (k), sizeof(k) - 1, (arr))
#define JHIST(j, k, h)      json_hist((j), (k), sizeof(k) - 1, (h))

// Every worker by index, and what says whether the process is well: whichever worker answers,
// it reads all of them, so one probe tells a stuck worker (its loopAgeMs growing) from a busy one.
static void json_liveness(json_out *j, const hw_server *srv, const hw_server_stats *st) {
	int n = st->worker_count;
	hw_stats_worker ws_stack[64];
	hw_stats_worker *ws = NULL;
	if (n > 0) {
		if (n <= (int)HW_ARRAY_LEN(ws_stack)) {
			memset(ws_stack, 0, (size_t)n * sizeof(*ws_stack));
			ws = ws_stack;
		} else {
			ws = calloc((size_t)n, sizeof(*ws));
			if (!ws) {
				j->failed = 1;
				return;
			}
		}
	}
	if (jensure(j, 16)) {
		j->p = JPUT_LIT(j->p, ",\"workers\":[");
	}
	if (n > 0) {
		n = HW_MIN(hw_server_stats_workers(srv, ws, n), n);
		for (int i = 0; i < n; i++) {
			const hw_stats_worker *o = &ws[i];
			if (!jensure(j, 768)) break;
			char *p = j->p;
			if (i) *p++ = ',';
			p = JPUT_LIT(p, "{\"index\":");
			p = put_i64(p, o->index);
			p = JPUT_LIT(p, ",\"state\":\"");
			lit_str sl = worker_state_lit(o->state);
			p = put_raw(p, sl.s, sl.n);
			p = JPUT_LIT(p, "\",\"connections\":");
			p = put_u64(p, o->connections);
			p = JPUT_LIT(p, ",\"streams\":");
			p = put_u64(p, o->streams);
			p = JPUT_LIT(p, ",\"bytesIn\":");
			p = put_u64(p, o->bytes_in);
			p = JPUT_LIT(p, ",\"bytesOut\":");
			p = put_u64(p, o->bytes_out);
			p = JPUT_LIT(p, ",\"queuedBytes\":");
			p = put_u64(p, o->queued_bytes);
			p = JPUT_LIT(p, ",\"loopAgeMs\":");
			p = put_int_or_null(p, o->loop_age_ms);
			*p++ = ',';
			j->p = p;
			JHIST(j, "loopLag", &o->loop_lag);
			if (!jensure(j, 1)) break;
			*j->p++ = '}';
		}
	}
	if (ws != ws_stack) free(ws);
	if (!jensure(j, 448)) return;
	char *p = j->p;
	p = JPUT_LIT(p, "],\"liveness\":{\"workerLoopAgeMaxMs\":");
	p = put_int_or_null(p, st->worker_loop_age_max_ms);
	p = JPUT_LIT(p, ",\"maintenanceAgeMs\":");
	p = put_int_or_null(p, st->maintenance_age_ms);
	p = JPUT_LIT(p, ",\"watchdogSeconds\":");
	p = put_i64(p, srv->cfg.worker_watchdog_s);
	p = JPUT_LIT(p, "},\"drain\":{\"draining\":");
	p = st->draining ? JPUT_LIT(p, "true") : JPUT_LIT(p, "false");
	p = JPUT_LIT(p, ",\"leftMs\":");
	p = put_int_or_null(p, st->drain_left_ms);
	p = JPUT_LIT(p, ",\"timeoutSeconds\":");
	p = put_i64(p, srv->cfg.drain_timeout_s);
	p = JPUT_LIT(p, "},\"memory\":{\"cgroupBytes\":");
	p = put_int_or_null(p, st->memory_current ? (int64_t)st->memory_current : -1);
	p = JPUT_LIT(p, ",\"cgroupMaxBytes\":");
	p = put_int_or_null(p, st->memory_max ? (int64_t)st->memory_max : -1);
	p = JPUT_LIT(p, ",\"serverQueueMax\":");
	p = put_u64(p, srv->cfg.server_queue_max);
	*p++ = '}';
	j->p = p;
}

int stats_json(const hw_worker *w, hw_buf *out) {
	hw_server_stats st; // some 8 KiB, with every tunnel's histograms
	hw_server_stats_get(w->server, &st);
	json_out j = {out, NULL, NULL, NULL, 0};
	// Single upfront reservation aligned to hw_buf's per-thread TLS slab cache (4 KiB for typical
	// 4-worker deployments, growing seamlessly for large fleets or many tunnels).
	size_t est = 2048 + (size_t)(st.warp_tunnel_count > 0 ? st.warp_tunnel_count : 0) * 384 +
	             (size_t)(st.worker_count > 0 ? st.worker_count : 0) * 256;
	if (!jensure(&j, est)) return -1;

	size_t ver_len = strlen(HW_VERSION) + strlen(HW_VERSION_SUFFIX);
	if (!jensure(&j, 2048 + ver_len)) return -1;
	char *p = j.p;
	p = JPUT_LIT(p, "{\"uptimeSeconds\":");
	p = put_u64(p, st.uptime_s);
	p = JPUT_LIT(p, ",\"connections\":{\"total\":");
	p = put_u64(p, st.connections_total);
	p = JPUT_LIT(p, ",\"active\":");
	p = put_u64(p, st.connections_active);
	p = JPUT_LIT(p, ",\"perWorkerMin\":");
	p = put_u64(p, st.worker_connections_min);
	p = JPUT_LIT(p, ",\"perWorkerMax\":");
	p = put_u64(p, st.worker_connections_max);
	// total and active count every socket, the /health and /stats polls with the rest: these say
	// how many were Wisp clients, and over which transport.
	p = JPUT_LIT(p, ",\"webSocket\":{\"total\":");
	p = put_u64(p, st.ws_connections_total);
	p = JPUT_LIT(p, ",\"active\":");
	p = put_u64(p, st.ws_connections_active);
	p = JPUT_LIT(p, "},\"webTransport\":{\"total\":");
	p = put_u64(p, st.wt_sessions_total);
	p = JPUT_LIT(p, ",\"active\":");
	p = put_u64(p, st.wt_sessions_active);
	p = JPUT_LIT(p, "},\"httpReplies\":");
	p = put_u64(p, st.http_replies);
	p = JPUT_LIT(p, "},\"streams\":{\"total\":");
	p = put_u64(p, st.streams_total);
	p = JPUT_LIT(p, ",\"active\":");
	p = put_u64(p, st.streams_active);
	p = JPUT_LIT(p, "},\"bytes\":{\"in\":");
	p = put_u64(p, st.bytes_in);
	p = JPUT_LIT(p, ",\"out\":");
	p = put_u64(p, st.bytes_out);
	p = JPUT_LIT(p, "},\"refused\":{\"connectionRate\":");
	p = put_u64(p, st.refused_connection_rate);
	p = JPUT_LIT(p, ",\"connectionLimit\":");
	p = put_u64(p, st.refused_connection_limit);
	p = JPUT_LIT(p, ",\"reputation\":");
	p = put_u64(p, st.refused_reputation);
	p = JPUT_LIT(p, "},\"blocked\":{\"filter\":");
	p = put_u64(p, st.blocked_filter);
	p = JPUT_LIT(p, ",\"egress\":");
	p = put_u64(p, st.blocked_egress);
	p = JPUT_LIT(p, "},\"throttled\":{\"source\":");
	p = put_u64(p, st.throttled_source);
	p = JPUT_LIT(p, ",\"dest\":");
	p = put_u64(p, st.throttled_dest);
	p = JPUT_LIT(p, ",\"syns\":");
	p = put_u64(p, st.throttled_syns);
	p = JPUT_LIT(p, ",\"lookups\":");
	p = put_u64(p, st.throttled_lookups);
	p = JPUT_LIT(p, "},\"queueBudget\":{\"held\":");
	p = put_u64(p, st.queue_budget_held);
	p = JPUT_LIT(p, ",\"pauses\":");
	p = put_u64(p, st.queue_budget_pauses);
	p = JPUT_LIT(p, "},\"udpWarp\":{\"marked\":");
	p = put_u64(p, st.udp_warp_marked);
	p = JPUT_LIT(p, ",\"direct\":");
	p = put_u64(p, st.udp_warp_direct);
	p = JPUT_LIT(p, ",\"refused\":");
	p = put_u64(p, st.udp_warp_refused);
	p = JPUT_LIT(p, ",\"bypassed\":");
	p = put_u64(p, st.udp_warp_bypassed);
	p = JPUT_LIT(p, "},\"tcpWarp\":{\"marked\":");
	p = put_u64(p, st.tcp_warp_marked);
	p = JPUT_LIT(p, ",\"direct\":");
	p = put_u64(p, st.tcp_warp_direct);
	p = JPUT_LIT(p, ",\"refused\":");
	p = put_u64(p, st.tcp_warp_refused);
	p = JPUT_LIT(p, ",\"bypassed\":");
	p = put_u64(p, st.tcp_warp_bypassed);
	p = JPUT_LIT(p, "},\"tcpRoute\":{\"proxied\":");
	p = put_u64(p, st.tcp_proxied);
	p = JPUT_LIT(p, ",\"direct\":");
	p = put_u64(p, st.tcp_direct);
	p = JPUT_LIT(p, "},\"synSignatures\":");
	p = put_u64(p, st.syn_signatures);
	p = JPUT_LIT(p, ",\"wsClosedViolations\":");
	p = put_u64(p, st.ws_closed_violations);
	p = JPUT_LIT(p, ",\"authFailures\":");
	p = put_u64(p, st.auth_failures);
	p = JPUT_LIT(p, ",\"dnsCacheEntries\":");
	p = put_u64(p, st.dns_cache_entries);
	p = JPUT_LIT(p, ",\"reputation\":{\"sources\":");
	p = put_u64(p, st.reputation_sources);
	p = JPUT_LIT(p, ",\"destinations\":");
	p = put_u64(p, st.reputation_dests);
	p = JPUT_LIT(p, "},\"webTransport\":{\"sessions\":{\"total\":");
	p = put_u64(p, st.wt_sessions_total);
	p = JPUT_LIT(p, ",\"active\":");
	p = put_u64(p, st.wt_sessions_active);
	p = JPUT_LIT(p, "},\"handshakes\":");
	p = put_u64(p, st.wt_handshakes);
	p = JPUT_LIT(p, ",\"retries\":");
	p = put_u64(p, st.wt_retries);
	p = JPUT_LIT(p, ",\"refusedHandshakes\":");
	p = put_u64(p, st.wt_refused_handshakes);
	p = JPUT_LIT(p, ",\"dropped\":");
	p = put_u64(p, st.wt_dropped);
	p = JPUT_LIT(p, ",\"quic\":{\"sessionsEnded\":");
	p = put_u64(p, st.wt_quic_sessions);
	p = JPUT_LIT(p, ",\"packetsSent\":");
	p = put_u64(p, st.wt_quic_packets_sent);
	p = JPUT_LIT(p, ",\"packetsReceived\":");
	p = put_u64(p, st.wt_quic_packets_received);
	p = JPUT_LIT(p, ",\"packetsLost\":");
	p = put_u64(p, st.wt_quic_packets_lost);
	p = JPUT_LIT(p, ",\"spuriousLost\":");
	p = put_u64(p, st.wt_quic_spurious_lost);
	p = JPUT_LIT(p, ",\"bytesSent\":");
	p = put_u64(p, st.wt_quic_bytes_sent);
	p = JPUT_LIT(p, ",\"bytesReceived\":");
	p = put_u64(p, st.wt_quic_bytes_received);
	p = JPUT_LIT(p, ",\"congestionEvents\":");
	p = put_u64(p, st.wt_quic_congestion_events);
	p = JPUT_LIT(p, ",\"ptos\":");
	p = put_u64(p, st.wt_quic_ptos);
	p = JPUT_LIT(p, ",\"srttUsSum\":");
	p = put_u64(p, st.wt_quic_srtt_us);
	// Which build answers, and whether UDP and TCP go through WARP right now: the state the
	// workers were given at the last look (once a second), not the file's path or its marks.
	p = JPUT_LIT(p, "}},\"version\":\"");
	p = put_str(p, HW_VERSION);
	p = put_str(p, HW_VERSION_SUFFIX);
	p = JPUT_LIT(p, "\",\"relayPipes\":");
	p = put_u64(p, st.relay_pipes);
	p = JPUT_LIT(p, ",\"ktls\":{\"available\":");
	p = st.ktls_available ? JPUT_LIT(p, "true") : JPUT_LIT(p, "false");
	p = JPUT_LIT(p, ",\"txActive\":");
	p = put_u64(p, st.ktls_tx_active);
	p = JPUT_LIT(p, "},\"vlan\":{\"rooms\":");
	p = put_u64(p, st.vlan_rooms);
	p = JPUT_LIT(p, ",\"members\":");
	p = put_u64(p, st.vlan_members);
	p = JPUT_LIT(p, ",\"streams\":");
	p = put_u64(p, st.vlan_streams);
	p = JPUT_LIT(p, ",\"dropped\":");
	p = put_u64(p, st.vlan_dropped);
	int on = st.warp_state != HW_WARP_STATUS_OFF;
	p = JPUT_LIT(p, "},\"warpState\":{\"configured\":");
	p = on ? JPUT_LIT(p, "true") : JPUT_LIT(p, "false");
	p = JPUT_LIT(p, ",\"canMark\":");
	p = (on && st.warp_state != HW_WARP_STATUS_NO_MARK) ? JPUT_LIT(p, "true") : JPUT_LIT(p, "false");
	p = JPUT_LIT(p, ",\"usable\":");
	p = (st.warp_state == HW_WARP_STATUS_OK) ? JPUT_LIT(p, "true") : JPUT_LIT(p, "false");
	p = JPUT_LIT(p, ",\"state\":\"");
	lit_str ws_lit = warp_status_lit(st.warp_state);
	p = put_raw(p, ws_lit.s, ws_lit.n);
	p = JPUT_LIT(p, "\",\"ageSeconds\":");
	p = put_int_or_null(p, st.warp_state_age_s);
	p = JPUT_LIT(p, ",\"tunnels\":{\"v4\":");
	p = put_u64(p, st.warp_tunnels_v4);
	p = JPUT_LIT(p, ",\"v6\":");
	p = put_u64(p, st.warp_tunnels_v6);
	p = JPUT_LIT(p, "}},\"streamEnds\":{");
	j.p = p;

	// Why streams ended, and how long their steps took: overall and per WARP tunnel.
	JREASONS(&j, "ended", st.streams_ended);
	if (jensure(&j, 1)) *j.p++ = ',';
	JREASONS(&j, "failed", st.streams_failed);
	if (jensure(&j, 1)) *j.p++ = ',';
	JREASONS(&j, "refused", st.streams_refused);
	if (jensure(&j, 384)) {
		p = j.p;
		p = JPUT_LIT(p, ",\"clientClose\":{\"beforeOpen\":");
		p = put_u64(p, st.streams_client_closed[0]);
		p = JPUT_LIT(p, ",\"afterOpen\":");
		p = put_u64(p, st.streams_client_closed[1]);
		p = JPUT_LIT(p, "},\"connectionEnd\":{\"beforeOpen\":");
		p = put_u64(p, st.streams_conn_closed[0]);
		p = JPUT_LIT(p, ",\"afterOpen\":");
		p = put_u64(p, st.streams_conn_closed[1]);
		p = JPUT_LIT(p, "}},\"timing\":{\"boundsMs\":[");
		p = put_u64(p, HW_STATS_HIST_BOUNDS_MS[0]);
		for (int i = 1; i < HW_STATS_HIST_BUCKETS - 1; i++) {
			*p++ = ',';
			p = put_u64(p, HW_STATS_HIST_BOUNDS_MS[i]);
		}
		p = JPUT_LIT(p, "],");
		j.p = p;
	}
	JHIST(&j, "resolve", &st.resolve);
	if (jensure(&j, 1)) *j.p++ = ',';
	JHIST(&j, "tcpConnect", &st.tcp_connect);
	if (jensure(&j, 1)) *j.p++ = ',';
	JHIST(&j, "tcpFirstByte", &st.tcp_first_byte);
	if (jensure(&j, 1)) *j.p++ = ',';
	JHIST(&j, "proxiedConnect", &st.proxied_connect);
	if (jensure(&j, 1)) *j.p++ = ',';
	JHIST(&j, "proxiedFirstByte", &st.proxied_first_byte);
	if (jensure(&j, 1)) *j.p++ = ',';
	JHIST(&j, "udpFirstByte", &st.udp_first_byte);
	if (jensure(&j, 18)) j.p = JPUT_LIT(j.p, "},\"warpTunnels\":[");
	for (int i = 0; i < st.warp_tunnel_count; i++) {
		const hw_stats_tunnel *t = &st.warp_tunnels[i];
		// By position in udp-warp-marks, and the router's name for it when the state lists it now:
		// never the mark. Names are interface names, nothing that needs escaping.
		const char *name = tunnel_name(w, w->server->cfg.udp_warp_marks[i]);
		size_t nlen = name ? strlen(name) : 0;
		if (!jensure(&j, nlen + 160)) break;
		p = j.p;
		if (i) *p++ = ',';
		p = JPUT_LIT(p, "{\"index\":");
		p = put_i64(p, i);
		p = JPUT_LIT(p, ",\"name\":");
		if (name) {
			*p++ = '"';
			p = put_raw(p, name, nlen);
			*p++ = '"';
		} else {
			p = JPUT_LIT(p, "null");
		}
		p = JPUT_LIT(p, ",\"tcp\":{\"streams\":");
		p = put_u64(p, t->tcp_streams);
		p = JPUT_LIT(p, ",\"connectFailed\":");
		p = put_u64(p, t->tcp_connect_failed);
		*p++ = ',';
		j.p = p;
		JHIST(&j, "connect", &t->tcp_connect);
		if (jensure(&j, 1)) *j.p++ = ',';
		JHIST(&j, "firstByte", &t->tcp_first_byte);
		if (jensure(&j, 64)) {
			p = j.p;
			p = JPUT_LIT(p, "},\"udp\":{\"streams\":");
			p = put_u64(p, t->udp_streams);
			*p++ = ',';
			j.p = p;
		}
		JHIST(&j, "firstByte", &t->udp_first_byte);
		if (jensure(&j, 2)) j.p = JPUT_LIT(j.p, "}}");
	}
	if (jensure(&j, 1)) *j.p++ = ']';
	json_liveness(&j, w->server, &st);
	if (jensure(&j, 2)) j.p = JPUT_LIT(j.p, "}\n");
	jcommit(&j);
	return j.failed ? -1 : 0;
}
