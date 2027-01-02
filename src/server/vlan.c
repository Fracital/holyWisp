/*
 * Virtual LAN (INFO 0xE6; docs/extensions.md, "0xE6 virtual LAN").
 *
 * Members of a room get a vIP each and open ordinary Wisp streams to each other; the relay joins
 * the two streams (a bridge). Nothing here touches a socket of its own.
 *
 * Threads. The room table is process-wide and taken under one mutex by JOIN, LEAVE, LISTEN,
 * ANNOUNCE, the owner ops, CONNECT routing and broadcast fan-out; DATA never takes it. Each member
 * belongs to the worker its connection is on (a member's connection is never re-homed:
 * conn_rehome_due checks c->vlan), and everything of the member that is not under the room lock is
 * touched by that worker alone: its conn pointer, its rates. A bridge has two sides, each a stream
 * on some worker; a side's end is touched by its own worker alone, and the two talk only through
 * messages posted to each other's loop (hw_loop_post, which keeps their order), so a bridge
 * between two workers takes no lock either. A bridge is freed by its last reference: one per side
 * still open, one per message in flight.
 */
#include "holywisp/blake2b.h"
#include "holywisp/hw.h"
#include "holywisp/limits.h"
#include "holywisp/log.h"
#include "holywisp/smap.h"
#include "holywisp/sys.h"
#include "holywisp/wisp.h"

#include "internal.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>

#define VLAN_NAME_MAX     32
#define VLAN_ROOM_MAX     64
#define VLAN_SVC_NAME     64
#define VLAN_TXT_MAX      1024
#define VLAN_BCAST_MAX    1472
#define VLAN_UDP_INFLIGHT 256 // datagrams posted toward one side and not yet handled: past it they drop
#define VLAN_GRANT_STEP   (32u * 1024)
#define VLAN_PORT_LO      49152

typedef struct hw_vlan hw_vlan;
typedef struct vlan_room vlan_room;
typedef struct vlan_member vlan_member;
typedef struct vlan_bridge vlan_bridge;

typedef struct vlan_service {
	uint16_t id;
	uint8_t proto;
	uint16_t port;
	uint8_t name_len;
	uint16_t txt_len;
	char name[VLAN_SVC_NAME];
	uint8_t txt[VLAN_TXT_MAX];
} vlan_service;

typedef struct vlan_listen {
	uint8_t proto;
	uint16_t port;
} vlan_listen;

struct vlan_member {
	_Atomic int refs;
	// Under the room lock.
	vlan_room *room; // NULL once out of the room
	uint32_t member_id, vip;
	uint8_t key[16];
	int keyed;
	uint8_t player_id[8];
	uint8_t name_len;
	char name[VLAN_NAME_MAX];
	vlan_listen *listen;
	int nlisten;
	vlan_service **svc;
	int nsvc;
	// Fixed at JOIN.
	hw_worker *w;
	// The member's worker alone.
	hw_conn *conn;
	uint32_t next_port;
	uint64_t ann_minute;
	int ann_count;
	uint64_t bc_second;
	int bc_count;
	// Any thread.
	_Atomic int accepted; // streams opened toward it with ACCEPT and still open
};

typedef struct vlan_resv {
	uint8_t key[16];
	uint32_t vip;
	uint64_t seen_ms;
} vlan_resv;

struct vlan_room {
	char hkey[33];
	uint8_t hash[16];
	int lobby;
	uint8_t flags;
	int has_owner;
	uint8_t owner_key[16];
	vlan_member **members;
	int nmembers, members_cap, members_max;
	uint32_t next_member_id;
	vlan_resv *resv;
	int nresv, resv_cap;
	uint64_t *allow;
	int nallow;
	uint64_t *ban;
	int nban;
	uint64_t empty_since; // 0 while it has members
};

struct hw_vlan {
	pthread_mutex_t lock;
	hw_server *srv;
	const hw_server_config *cfg;
	hw_smap rooms;
	vlan_room *lobby;
	int nrooms;
	uint8_t secret[128];
	size_t secret_len;
	uint32_t net, mask, bcast; // host byte order
	uint32_t hosts;            // addresses in the prefix
	hw_window *joins;
	_Atomic uint64_t members, streams, dropped;
	_Atomic int stopping; // vlan_shutdown: no loop will run a message any more
};

typedef struct vlan_conn {
	uint8_t flags;
	vlan_member *m; // NULL outside a room
	uint32_t next_sid;
} vlan_conn;

typedef struct vlan_fan {
	uint32_t member_id;
	vlan_bridge *b;
} vlan_fan;

typedef struct vlan_end {
	hw_stream *s;
	int udp;
	int bcast;      // a broadcast or multicast sender: one bridge per receiving member (fan)
	vlan_bridge *b; // otherwise its one bridge, and its side of it
	int side;
	vlan_fan *fan;
	int nfan, fan_cap;
	uint32_t dst_vip;
	uint16_t dst_port, src_port;
	hw_buf pending;           // TCP bytes from the peer waiting for this stream's credit
	uint64_t reported;        // s->credit_sent as last reported to the peer (GRANT)
	uint64_t peer_delivered;  // of what this side's client sent, what the peer's client has been given
	uint64_t queued;          // bytes counted with conn_queue_add and not granted yet
	vlan_member *accepted_by; // the listener whose `accepted` this stream holds (a ref)
	int confirm;              // a TCP connector that named 0x05: CONTINUE once the ACCEPT is out
	int peer_closed;          // the peer closed: closing this side sends it nothing
	uint8_t client_reason;    // the reason the client's CLOSE carried, 0 for none
} vlan_end;

struct vlan_bridge {
	_Atomic int refs;
	vlan_end *end[2]; // end[i] is side i's worker's alone; NULL once that side closed
	hw_worker *w[2];
	_Atomic int inflight[2];
	int udp;
	int bcast;     // side 0 is a broadcast sender; what side 1 says goes to it with an address
	uint32_t vip1; // broadcast: side 1's member and the port it listens on, for that address
	uint16_t port1;
	vlan_member *member[2]; // refs held, for the ACCEPT count and the answer address
};

enum msg_kind {
	MSG_OPEN = 1,
	MSG_OPENED,
	MSG_DATA,
	MSG_GRANT,
	MSG_CLOSE,
	MSG_PUSH,
	MSG_LEFT
};

typedef struct vlan_msg {
	int kind;
	hw_server *srv;
	vlan_bridge *b;
	int side; // the side it is for
	vlan_member *m;
	uint8_t proto;
	uint32_t src_vip, dst_vip;
	uint16_t src_port, dst_port;
	uint64_t value;
	uint8_t reason;
	size_t len;
	uint8_t data[];
} vlan_msg;

// ---------------------------------------------------------------------------------- helpers

static const char VLAN_HEX_LOWER[] = "0123456789abcdef";

static void hex16_encode(const uint8_t in[16], char out[33]) {
	for (int i = 0; i < 16; i++) {
		out[2 * i] = VLAN_HEX_LOWER[in[i] >> 4];
		out[2 * i + 1] = VLAN_HEX_LOWER[in[i] & 0x0fu];
	}
	out[32] = '\0';
}

// Strict dotted-quad IPv4 parser returning host byte order without inet_pton overhead.
static int parse_ipv4_host(const char *s, size_t len, uint32_t *out) {
	if (len < 7 || len > 15) return -1;
	uint32_t acc = 0;
	int octets = 0;
	size_t i = 0;
	while (octets < 4) {
		if (i >= len) return -1;
		unsigned dig = (unsigned)(s[i] - '0');
		if (dig > 9u) return -1;
		unsigned val = dig;
		i++;
		if (i < len && (unsigned)(s[i] - '0') <= 9u) {
			if (val == 0) return -1; // reject leading zero (matches inet_pton)
			val = val * 10u + (unsigned)(s[i] - '0');
			i++;
			if (i < len && (unsigned)(s[i] - '0') <= 9u) {
				val = val * 10u + (unsigned)(s[i] - '0');
				i++;
				if (val > 255u) return -1;
			}
		}
		acc = (acc << 8) | val;
		octets++;
		if (octets < 4) {
			if (i >= len || s[i] != '.') return -1;
			i++;
		}
	}
	if (i != len) return -1;
	*out = acc;
	return 0;
}

static void member_ref(vlan_member *m) {
	atomic_fetch_add_explicit(&m->refs, 1, memory_order_relaxed);
}

// The analyzer cannot follow an atomic count, so it takes every unref for the last and every use
// after one for a use after free (clang-analyzer-unix.Malloc). It is shown no free here; the
// sanitizer builds and tests/test_vlan.c are what hold the counts.
static void member_unref(vlan_member *m) {
	if (atomic_fetch_sub_explicit(&m->refs, 1, memory_order_acq_rel) != 1) return;
#ifdef __clang_analyzer__
	return;
#endif
	for (int i = 0; i < m->nsvc; i++) free(m->svc[i]);
	free(m->svc);
	free(m->listen);
	free(m);
}

static void bridge_ref(vlan_bridge *b) {
	atomic_fetch_add_explicit(&b->refs, 1, memory_order_relaxed);
}

static void bridge_unref(vlan_bridge *b) { // see member_unref for the analyzer
	if (atomic_fetch_sub_explicit(&b->refs, 1, memory_order_acq_rel) != 1) return;
#ifdef __clang_analyzer__
	return;
#endif
	for (int i = 0; i < 2; i++) {
		if (b->member[i]) member_unref(b->member[i]);
	}
	free(b);
}

static vlan_msg *msg_new(hw_server *srv, int kind, size_t len) {
	// Only zero the fixed header; callers overwrite data[0..len) when len > 0.
	vlan_msg *m = malloc(sizeof(*m) + len);
	if (!m) return NULL;
	memset(m, 0, sizeof(*m));
	m->kind = kind;
	m->srv = srv;
	m->len = len;
	return m;
}

static void vlan_task(hw_loop *loop, void *ud);

// Hands the message to w's loop; on failure it is dropped and its references with it.
static void post(hw_worker *w, vlan_msg *m) {
	if (m->b && m->kind == MSG_DATA) atomic_fetch_add_explicit(&m->b->inflight[m->side], 1, memory_order_relaxed);
	if (!atomic_load_explicit(&m->srv->vlan->stopping, memory_order_relaxed) &&
	    hw_loop_post(w->loop, vlan_task, m) == 0) {
		return;
	}
	if (m->b) {
		if (m->kind == MSG_DATA) atomic_fetch_sub_explicit(&m->b->inflight[m->side], 1, memory_order_relaxed);
		bridge_unref(m->b);
	}
	if (m->m) member_unref(m->m);
	free(m);
}

// A message about bridge b for its side `side`, holding a reference to b.
static void post_bridge(hw_server *srv, vlan_bridge *b, int side, int kind, const void *data, size_t len,
                        uint64_t value, uint8_t reason) {
	vlan_msg *m = msg_new(srv, kind, len);
	if (!m) return;
	m->b = b;
	m->side = side;
	m->value = value;
	m->reason = reason;
	if (len) memcpy(m->data, data, len);
	bridge_ref(b);
	post(b->w[side], m);
}

static void keyed_hash(const hw_vlan *v, uint8_t tag, const void *a, size_t alen, const void *b2, size_t blen,
                       uint8_t *out, size_t outlen) {
	uint8_t buf[128 + 1 + 64 + 16];
	size_t n = 0;
	memcpy(buf, v->secret, v->secret_len);
	n += v->secret_len;
	buf[n++] = tag;
	memcpy(buf + n, a, alen);
	n += alen;
	if (blen) {
		memcpy(buf + n, b2, blen);
		n += blen;
	}
	hw_blake2b(buf, n, out, outlen);
}

static uint64_t pid64(const uint8_t p[8]) {
	uint64_t v;
	memcpy(&v, p, 8);
	return v;
}

static void put_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

int vlan_prefix_parse(const char *text, uint32_t *net, int *len) {
	const char *slash = strchr(text, '/');
	if (!slash) return -1;
	uint32_t ip = 0;
	if (parse_ipv4_host(text, (size_t)(slash - text), &ip) != 0) return -1;
	const char *p = slash + 1;
	if (!*p) return -1;
	long l = 0;
	for (; *p; p++) {
		unsigned d = (unsigned)(*p - '0');
		if (d > 9u || l > 32) return -1;
		l = l * 10 + (long)d;
	}
	if (l < 8 || l > 24) return -1;
	uint32_t mask = ~UINT32_C(0) << (32 - l);
	*net = ip & mask;
	*len = (int)l;
	return 0;
}

// A reader over an op's body.
typedef struct {
	const uint8_t *p;
	size_t n;
	int bad;
} rd;

static uint8_t rd_u8(rd *r) {
	if (r->n < 1) {
		r->bad = 1;
		return 0;
	}
	r->n--;
	return *r->p++;
}

static uint16_t rd_u16(rd *r) {
	if (r->n < 2) {
		r->bad = 1;
		return 0;
	}
	uint16_t v = hw_le16(r->p);
	r->p += 2;
	r->n -= 2;
	return v;
}

static uint32_t rd_u32(rd *r) {
	if (r->n < 4) {
		r->bad = 1;
		return 0;
	}
	uint32_t v = hw_le32(r->p);
	r->p += 4;
	r->n -= 4;
	return v;
}

static const uint8_t *rd_bytes(rd *r, size_t len) {
	if (r->n < len) {
		r->bad = 1;
		return NULL;
	}
	const uint8_t *p = r->p;
	r->p += len;
	r->n -= len;
	return p;
}

// A string: no byte under 0x20, and lo..hi bytes long.
static const uint8_t *rd_str(rd *r, size_t len, size_t lo, size_t hi) {
	const uint8_t *p = rd_bytes(r, len);
	if (!p || len < lo || len > hi) {
		r->bad = 1;
		return NULL;
	}
	for (size_t i = 0; i < len; i++) {
		if (p[i] < 0x20) {
			r->bad = 1;
			return NULL;
		}
	}
	return p;
}

// ---------------------------------------------------------------------------------- sending

static void send_op(hw_conn *c, uint32_t sid, uint8_t op, const void *body, size_t len) {
	uint8_t stack[HW_WISP_HEADER_LEN + 1 + 64];
	uint8_t *pkt = len <= 64 ? stack : malloc(HW_WISP_HEADER_LEN + 1 + len);
	if (!pkt) return;
	size_t n = hw_wisp_build_vlan(pkt, HW_WISP_HEADER_LEN + 1 + len, sid, op, body, len);
	conn_send_packet(c, pkt, n);
	if (pkt != stack) free(pkt);
}

static void refuse(hw_conn *c, uint8_t op, uint8_t reason) {
	uint8_t body[2] = {op, reason};
	send_op(c, 0, HW_VLAN_REFUSED, body, sizeof(body));
}

// Builders into `out` (big enough: 2048 bytes for a SERVICE). Return the packet length.
static size_t build_peer(uint8_t *out, uint8_t event, const vlan_member *m) {
	uint8_t body[1 + 4 + 4 + 8 + 1 + VLAN_NAME_MAX];
	size_t n = 0;
	body[n++] = event;
	hw_put_le32(body + n, m->member_id);
	n += 4;
	put_be32(body + n, m->vip);
	n += 4;
	memcpy(body + n, m->player_id, 8);
	n += 8;
	body[n++] = m->name_len;
	memcpy(body + n, m->name, m->name_len);
	n += m->name_len;
	return hw_wisp_build_vlan(out, 2048, 0, HW_VLAN_PEER, body, n);
}

static size_t build_service(uint8_t *out, uint8_t event, const vlan_member *m, const vlan_service *sv) {
	uint8_t body[1 + 4 + 2 + 1 + 2 + 1 + VLAN_SVC_NAME + 2 + VLAN_TXT_MAX];
	size_t n = 0;
	body[n++] = event;
	hw_put_le32(body + n, m->member_id);
	n += 4;
	hw_put_le16(body + n, sv->id);
	n += 2;
	body[n++] = sv->proto;
	hw_put_le16(body + n, sv->port);
	n += 2;
	body[n++] = sv->name_len;
	memcpy(body + n, sv->name, sv->name_len);
	n += sv->name_len;
	hw_put_le16(body + n, sv->txt_len);
	n += 2;
	memcpy(body + n, sv->txt, sv->txt_len);
	n += sv->txt_len;
	return hw_wisp_build_vlan(out, 2048, 0, HW_VLAN_SERVICE, body, n);
}

static int is_owner(const vlan_room *r, const vlan_member *m) {
	return !r->lobby && r->has_owner && m->keyed && memcmp(r->owner_key, m->key, 16) == 0;
}

static size_t build_room(uint8_t *out, const vlan_room *r) {
	uint8_t body[5];
	body[0] = r->flags;
	uint32_t owner = 0;
	for (int i = 0; i < r->nmembers; i++) {
		if (is_owner(r, r->members[i])) owner = r->members[i]->member_id;
	}
	hw_put_le32(body + 1, owner);
	return hw_wisp_build_vlan(out, 64, 0, HW_VLAN_ROOM, body, sizeof(body));
}

// The snapshot a joiner is sent: packets as [u16 length][packet], back to back.
typedef struct {
	uint8_t *buf;
	size_t len, cap;
	int failed;
} snapshot;

static void snap_add(snapshot *sn, const uint8_t *pkt, size_t n) {
	if (sn->failed) return;
	if (!sn->buf || sn->len + 2 + n > sn->cap) {
		size_t cap = sn->cap ? sn->cap * 2 : 4096;
		while (cap < sn->len + 2 + n) cap *= 2;
		uint8_t *nb = realloc(sn->buf, cap);
		if (!nb) {
			sn->failed = 1;
			return;
		}
		sn->buf = nb;
		sn->cap = cap;
	}
	hw_put_le16(sn->buf + sn->len, (uint16_t)n);
	memcpy(sn->buf + sn->len + 2, pkt, n);
	sn->len += 2 + n;
}

// A packet for member m, sent on its worker (under the room lock or not).
static void push(hw_server *srv, vlan_member *m, const uint8_t *pkt, size_t len) {
	vlan_msg *msg = msg_new(srv, MSG_PUSH, len);
	if (!msg) return;
	memcpy(msg->data, pkt, len);
	msg->m = m;
	member_ref(m);
	post(m->w, msg);
}

// To every member of r but `except` (under the room lock).
static void push_room(hw_server *srv, vlan_room *r, const vlan_member *except, const uint8_t *pkt, size_t len) {
	for (int i = 0; i < r->nmembers; i++) {
		if (r->members[i] != except) push(srv, r->members[i], pkt, len);
	}
}

// ---------------------------------------------------------------------------------- rooms

static vlan_room *room_new(hw_vlan *v, const uint8_t hash[16], int lobby) {
	vlan_room *r = calloc(1, sizeof(*r));
	if (!r) return NULL;
	memcpy(r->hash, hash, 16);
	hex16_encode(hash, r->hkey);
	r->lobby = lobby;
	r->members_max = lobby ? v->cfg->vlan_lobby_members : v->cfg->vlan_room_members;
	if ((uint32_t)r->members_max > v->hosts - 2) r->members_max = (int)(v->hosts - 2);
	r->next_member_id = 1;
	return r;
}

static void room_free(vlan_room *r) {
	free(r->members);
	free(r->resv);
	free(r->allow);
	free(r->ban);
	free(r);
}

static int vip_taken(const vlan_room *r, uint32_t vip, const uint8_t *key) {
	for (int i = 0; i < r->nmembers; i++) {
		if (r->members[i]->vip == vip) return 1;
	}
	for (int i = 0; i < r->nresv; i++) {
		if (r->resv[i].vip == vip && (!key || memcmp(r->resv[i].key, key, 16) != 0)) return 1;
	}
	return 0;
}

// The vIP for a joining member (under the lock): a keyed one's reservation, else a free address
// from where its hash (or a random number) points. 0 when the prefix is full.
static uint32_t vip_pick(hw_vlan *v, vlan_room *r, const uint8_t *key) {
	if (key) {
		for (int i = 0; i < r->nresv; i++) {
			if (memcmp(r->resv[i].key, key, 16) == 0) {
				r->resv[i].seen_ms = hw_now_ms();
				return r->resv[i].vip;
			}
		}
	}
	uint32_t start;
	if (key) {
		uint8_t h[8];
		keyed_hash(v, 2, r->hash, 16, key, 16, h, sizeof(h));
		memcpy(&start, h, 4);
	} else if (hw_sys_random(&start, sizeof(start)) != 0) {
		start = (uint32_t)hw_now_ms();
	}
	uint32_t span = v->hosts - 2; // never the network or the broadcast address
	for (uint32_t i = 0; i < span; i++) {
		uint32_t vip = v->net + 1 + (start + i) % span;
		if (!vip_taken(r, vip, key)) {
			if (key) {
				if (r->nresv == r->resv_cap) {
					int cap = r->resv_cap ? r->resv_cap * 2 : 8;
					int limit = 4 * r->members_max;
					if (r->nresv >= limit) {
						// Full: the reservation seen longest ago that no member holds goes.
						int old = -1;
						for (int k = 0; k < r->nresv; k++) {
							int held = 0;
							for (int j = 0; j < r->nmembers; j++) held |= r->members[j]->vip == r->resv[k].vip;
							if (!held && (old < 0 || r->resv[k].seen_ms < r->resv[old].seen_ms)) old = k;
						}
						if (old < 0) return vip; // every one held: this member goes unreserved
						r->resv[old] = r->resv[--r->nresv];
					} else {
						vlan_resv *nr = realloc(r->resv, (size_t)cap * sizeof(*nr));
						if (!nr) return vip;
						r->resv = nr;
						r->resv_cap = cap;
					}
				}
				memcpy(r->resv[r->nresv].key, key, 16);
				r->resv[r->nresv].vip = vip;
				r->resv[r->nresv].seen_ms = hw_now_ms();
				r->nresv++;
			}
			return vip;
		}
	}
	return 0;
}

static int list_has(const uint64_t *l, int n, uint64_t id) {
	for (int i = 0; i < n; i++) {
		if (l[i] == id) return 1;
	}
	return 0;
}

// Takes m out of its room (under the lock) and tells the others. m keeps its references; the room
// drops its own.
static void room_remove(hw_vlan *v, vlan_member *m) {
	vlan_room *r = m->room;
	if (!r) return;
	int was_owner = is_owner(r, m);
	for (int i = 0; i < r->nmembers; i++) {
		if (r->members[i] == m) {
			r->members[i] = r->members[--r->nmembers];
			break;
		}
	}
	m->room = NULL;
	uint8_t pkt[2048];
	for (int i = 0; i < m->nsvc; i++) {
		size_t n = build_service(pkt, 0, m, m->svc[i]);
		push_room(v->srv, r, NULL, pkt, n);
		free(m->svc[i]);
	}
	m->nsvc = 0;
	m->nlisten = 0;
	size_t n = build_peer(pkt, 0, m);
	push_room(v->srv, r, NULL, pkt, n);
	if (was_owner) {
		n = build_room(pkt, r);
		push_room(v->srv, r, NULL, pkt, n);
	}
	if (r->nmembers == 0 && !r->lobby) r->empty_since = hw_now_ms();
	atomic_fetch_sub(&v->members, 1);
	member_unref(m); // the room's
}

// Removes m (under the lock) and has its worker tell its client LEFT and close its streams.
static void room_evict(hw_vlan *v, vlan_member *m, uint8_t reason) {
	room_remove(v, m);
	vlan_msg *msg = msg_new(v->srv, MSG_LEFT, 0);
	if (!msg) return;
	msg->m = m;
	msg->reason = reason;
	member_ref(m);
	post(m->w, msg);
}

static void room_drop(hw_vlan *v, vlan_room *r) {
	hw_smap_remove(&v->rooms, r->hkey);
	v->nrooms--;
	room_free(r);
}

// ---------------------------------------------------------------------------------- lifecycle

hw_vlan *vlan_new(hw_server *srv) {
	hw_vlan *v = calloc(1, sizeof(*v));
	if (!v) return NULL;
	v->srv = srv;
	v->cfg = &srv->cfg;
	pthread_mutex_init(&v->lock, NULL);
	hw_smap_init(&v->rooms);
	int len;
	if (vlan_prefix_parse(srv->cfg.vlan_prefix, &v->net, &len) != 0) {
		vlan_free(v);
		return NULL;
	}
	v->mask = ~UINT32_C(0) << (32 - len);
	v->bcast = v->net | ~v->mask;
	v->hosts = ~v->mask + 1;
	if (srv->cfg.vlan_id_secret[0]) {
		v->secret_len = strlen(srv->cfg.vlan_id_secret);
		if (v->secret_len > sizeof(v->secret)) v->secret_len = sizeof(v->secret);
		memcpy(v->secret, srv->cfg.vlan_id_secret, v->secret_len);
	} else {
		v->secret_len = 32;
		if (hw_sys_random(v->secret, v->secret_len) != 0) {
			vlan_free(v);
			return NULL;
		}
		HW_INFO("vlan", "no vlan-id-secret: player ids and vIPs change with every start");
	}
	if (srv->cfg.vlan_joins_per_ip_per_minute > 0) {
		v->joins = hw_window_new(srv->cfg.vlan_joins_per_ip_per_minute, 60000);
	}
	uint8_t zero[16] = {0};
	v->lobby = room_new(v, zero, 1);
	if (!v->lobby) {
		vlan_free(v);
		return NULL;
	}
	return v;
}

static int free_room_visit(const char *key, void *value, void *ud) {
	vlan_room *r = value;
	for (int i = 0; i < r->nmembers; i++) {
		r->members[i]->room = NULL;
		member_unref(r->members[i]);
	}
	room_free(r);
	return 0;
}

void vlan_free(hw_vlan *v) {
	if (!v) return;
	hw_smap_each(&v->rooms, free_room_visit, NULL);
	hw_smap_free(&v->rooms);
	if (v->lobby) free_room_visit(NULL, v->lobby, NULL);
	hw_window_free(v->joins);
	pthread_mutex_destroy(&v->lock);
	free(v);
}

void vlan_shutdown(hw_server *srv) {
	if (srv->vlan) atomic_store_explicit(&srv->vlan->stopping, 1, memory_order_release);
}

void vlan_info_meta(const hw_server *srv, uint8_t meta[7]) {
	const hw_vlan *v = srv->vlan;
	meta[0] = HW_VLAN_VERSION;
	meta[1] = srv->cfg.allow_udp ? HW_VLAN_FLAG_UDP : 0;
	put_be32(meta + 2, v->net);
	int len = 0;
	for (uint32_t m = v->mask; m; m <<= 1) len++;
	meta[6] = (uint8_t)len;
}

void vlan_conn_start(hw_conn *c, uint8_t flags) {
	if (c->vlan || !c->w->server->vlan) return;
	c->vlan = calloc(1, sizeof(*c->vlan));
	if (!c->vlan) return;
	c->vlan->flags = flags & (c->w->server->cfg.allow_udp ? HW_VLAN_FLAG_UDP : 0);
	c->vlan->next_sid = HW_VLAN_SERVER_ID | 1u;
	c->placed = 1; // never re-homed: a member's worker is fixed (see the top of this file)
}

typedef struct {
	hw_stream **list;
	int n, cap;
} stream_list;

static int collect_vlan_visit(uint32_t key, void *value, void *ud) {
	hw_stream *s = value;
	stream_list *l = ud;
	if (!s->vlan) return 0;
	if (l->n == l->cap) {
		int cap = l->cap ? l->cap * 2 : 16;
		hw_stream **nl = realloc(l->list, (size_t)cap * sizeof(*nl));
		if (!nl) return 1;
		l->list = nl;
		l->cap = cap;
	}
	l->list[l->n++] = s;
	return 0;
}

// The member's own worker: it is out of the room (already taken out under the lock), so its vLAN
// streams close and the connection lets go of it.
static void member_local_leave(hw_conn *c, uint8_t left_reason) {
	vlan_member *m = c->vlan ? c->vlan->m : NULL;
	if (!m) return;
	c->vlan->m = NULL;
	m->conn = NULL;
	if (left_reason && !c->closing) send_op(c, 0, HW_VLAN_LEFT, &left_reason, 1);
	stream_list l = {0};
	hw_map_each(&c->streams, collect_vlan_visit, &l);
	for (int i = 0; i < l.n && !c->closing; i++) stream_close(l.list[i], HW_CLOSE_VOLUNTARY, 1);
	free(l.list);
	member_unref(m); // the connection's
}

void vlan_conn_close(hw_conn *c) {
	if (!c->vlan || !c->vlan->m) return;
	hw_vlan *v = c->w->server->vlan;
	vlan_member *m = c->vlan->m;
	pthread_mutex_lock(&v->lock);
	room_remove(v, m);
	pthread_mutex_unlock(&v->lock);
	c->vlan->m = NULL;
	m->conn = NULL;
	member_unref(m);
}

void vlan_conn_free(hw_conn *c) {
	free(c->vlan);
	c->vlan = NULL;
}

// ---------------------------------------------------------------------------------- ops

static int rate_ok(hw_conn *c, vlan_member *m) {
	uint64_t minute = hw_now_ms() / 60000;
	if (minute != m->ann_minute) {
		m->ann_minute = minute;
		m->ann_count = 0;
	}
	if (++m->ann_count > c->w->server->cfg.vlan_announces_per_minute) return 0;
	return 1;
}

static void op_join(hw_conn *c, rd *r) {
	hw_vlan *v = c->w->server->vlan;
	const hw_server_config *cfg = &c->w->server->cfg;
	uint8_t room_len = rd_u8(r);
	const uint8_t *room = room_len ? rd_str(r, room_len, 1, VLAN_ROOM_MAX) : NULL;
	uint8_t name_len = rd_u8(r);
	const uint8_t *name = rd_str(r, name_len, 1, VLAN_NAME_MAX);
	const uint8_t *key = rd_bytes(r, 16);
	if (r->bad) {
		refuse(c, HW_VLAN_JOIN, HW_CLOSE_INVALID_INFO);
		conn_violation(c, "vlan_malformed");
		return;
	}
	if (c->vlan->m) {
		refuse(c, HW_VLAN_JOIN, HW_CLOSE_INVALID_INFO);
		return;
	}
	if (atomic_load_explicit(&c->w->server->draining, memory_order_relaxed)) {
		refuse(c, HW_VLAN_JOIN, HW_CLOSE_BLOCKED);
		return;
	}
	if (v->joins && !hw_window_allow(v->joins, c->ip)) {
		refuse(c, HW_VLAN_JOIN, HW_CLOSE_THROTTLED);
		return;
	}
	static const uint8_t zero[16] = {0};
	int keyed = memcmp(key, zero, 16) != 0;
	uint8_t player_id[8] = {0};
	if (keyed) keyed_hash(v, 1, key, 16, NULL, 0, player_id, sizeof(player_id));

	vlan_member *m = calloc(1, sizeof(*m));
	if (!m) {
		refuse(c, HW_VLAN_JOIN, HW_CLOSE_THROTTLED);
		return;
	}
	atomic_store_explicit(&m->refs, 2, memory_order_relaxed); // the room's and the connection's
	m->keyed = keyed;
	memcpy(m->key, key, 16);
	memcpy(m->player_id, player_id, 8);
	m->name_len = name_len;
	memcpy(m->name, name, name_len);
	m->w = c->w;
	m->conn = c;
	m->next_port = 0;

	uint8_t reason = 0;
	int members_max = 0;
	snapshot sn = {0};
	pthread_mutex_lock(&v->lock);
	vlan_room *rm;
	if (!room) {
		rm = v->lobby;
	} else {
		uint8_t hash[16];
		keyed_hash(v, 0, room, room_len, NULL, 0, hash, sizeof(hash));
		char hkey[33];
		hex16_encode(hash, hkey);
		rm = hw_smap_get(&v->rooms, hkey);
		if (!rm && v->nrooms < cfg->vlan_max_rooms) {
			rm = room_new(v, hash, 0);
			if (rm && hw_smap_put(&v->rooms, rm->hkey, rm) != 0) {
				room_free(rm);
				rm = NULL;
			}
			if (rm) {
				v->nrooms++;
				if (keyed) {
					rm->has_owner = 1;
					memcpy(rm->owner_key, key, 16);
				}
			}
		}
		if (!rm) reason = HW_CLOSE_THROTTLED; // past vlan-max-rooms, or no memory for one more
	}
	vlan_member *older = NULL;
	if (rm && !reason) {
		uint64_t pid = pid64(player_id);
		int owner = !rm->lobby && rm->has_owner && keyed && memcmp(rm->owner_key, key, 16) == 0;
		if (keyed) {
			for (int i = 0; i < rm->nmembers; i++) {
				if (rm->members[i]->keyed && memcmp(rm->members[i]->key, key, 16) == 0) {
					older = rm->members[i];
					break;
				}
			}
		}
		int banned = keyed && list_has(rm->ban, rm->nban, pid);
		int listed = keyed && list_has(rm->allow, rm->nallow, pid);
		if (!owner && (banned || ((rm->flags & HW_VLAN_ROOM_WHITELIST) && !listed))) {
			reason = HW_CLOSE_BLOCKED;
		} else if (!older && rm->nmembers >= rm->members_max) {
			reason = HW_CLOSE_THROTTLED;
		}
	}
	if (rm && !reason) {
		if (older) room_evict(v, older, 0x01); // the same key from another connection: this one takes its place
		uint32_t vip = vip_pick(v, rm, keyed ? key : NULL);
		if (!vip) reason = HW_CLOSE_THROTTLED;
		// The count only moves by one under the lock, so it is never outside 0..cap; said here so
		// the analyzer (clang-analyzer-security.ArrayBound) sees the index is in the array.
		if (rm->nmembers < 0 || rm->nmembers > rm->members_cap) reason = HW_CLOSE_THROTTLED;
		if (!reason && rm->nmembers == rm->members_cap) {
			int cap = rm->members_cap ? rm->members_cap * 2 : 8;
			vlan_member **nm = realloc(rm->members, (size_t)cap * sizeof(*nm));
			if (!nm) {
				reason = HW_CLOSE_THROTTLED;
			} else {
				rm->members = nm;
				rm->members_cap = cap;
			}
		}
		if (!reason) {
			m->vip = vip;
			m->member_id = rm->next_member_id++;
			m->room = rm;
			rm->members[rm->nmembers++] = m;
			rm->empty_since = 0;
			members_max = rm->members_max;
			atomic_fetch_add(&v->members, 1);
			// What the joiner is told: ROOM, every other member, every service, then SYNCED.
			uint8_t pkt[2048];
			snap_add(&sn, pkt, build_room(pkt, rm));
			for (int i = 0; i < rm->nmembers; i++) {
				if (rm->members[i] != m) snap_add(&sn, pkt, build_peer(pkt, 1, rm->members[i]));
			}
			for (int i = 0; i < rm->nmembers; i++) {
				vlan_member *o = rm->members[i];
				for (int k = 0; k < o->nsvc; k++) snap_add(&sn, pkt, build_service(pkt, 1, o, o->svc[k]));
			}
			size_t n = build_peer(pkt, 1, m);
			push_room(v->srv, rm, m, pkt, n);
			if (is_owner(rm, m)) { // the owner is back: everyone hears who it is
				n = build_room(pkt, rm);
				push_room(v->srv, rm, m, pkt, n);
			}
		}
	}
	if (!rm && !reason) reason = HW_CLOSE_THROTTLED;
	// A room made by a JOIN that was then refused has nobody in it: it waits out its idle time.
	if (rm && !rm->lobby && rm->nmembers == 0 && !rm->empty_since) rm->empty_since = hw_now_ms();
	pthread_mutex_unlock(&v->lock);

	if (reason || sn.failed) {
		if (!reason) { // joined, but the snapshot could not be made: leave again
			pthread_mutex_lock(&v->lock);
			room_remove(v, m);
			pthread_mutex_unlock(&v->lock);
			member_unref(m); // the connection's
		} else {
			free(m);
		}
		free(sn.buf);
		refuse(c, HW_VLAN_JOIN, reason ? reason : HW_CLOSE_THROTTLED);
		return;
	}
	c->vlan->m = m;
	uint8_t body[4 + 4 + 8 + 2];
	put_be32(body, m->vip);
	hw_put_le32(body + 4, m->member_id);
	memcpy(body + 8, m->player_id, 8);
	hw_put_le16(body + 16, (uint16_t)members_max);
	send_op(c, 0, HW_VLAN_ASSIGN, body, sizeof(body));
	for (size_t off = 0; off + 2 <= sn.len && !c->closing;) {
		size_t n = hw_le16(sn.buf + off);
		conn_send_packet(c, sn.buf + off + 2, n);
		off += 2 + n;
	}
	free(sn.buf);
	if (!c->closing) send_op(c, 0, HW_VLAN_SYNCED, NULL, 0);
	HW_DEBUG("vlan", "%s: joined %s as member %u", c->peer, room ? "a room" : "the lobby", m->member_id);
}

static void op_leave(hw_conn *c) {
	hw_vlan *v = c->w->server->vlan;
	vlan_member *m = c->vlan->m;
	if (!m) {
		refuse(c, HW_VLAN_LEAVE, HW_CLOSE_INVALID_INFO);
		return;
	}
	pthread_mutex_lock(&v->lock);
	room_remove(v, m);
	pthread_mutex_unlock(&v->lock);
	member_local_leave(c, 0);
}

static void op_listen(hw_conn *c, rd *r, int on) {
	hw_vlan *v = c->w->server->vlan;
	vlan_member *m = c->vlan->m;
	uint8_t op = on ? HW_VLAN_LISTEN : HW_VLAN_UNLISTEN;
	uint8_t proto = rd_u8(r);
	uint16_t port = rd_u16(r);
	if (r->bad || port == 0 || (proto != HW_STREAM_TCP && proto != HW_STREAM_UDP) ||
	    (proto == HW_STREAM_UDP && !(c->vlan->flags & HW_VLAN_FLAG_UDP))) {
		refuse(c, op, HW_CLOSE_INVALID_INFO);
		return;
	}
	uint8_t reason = 0;
	pthread_mutex_lock(&v->lock);
	if (!m || !m->room) {
		reason = HW_CLOSE_INVALID_INFO;
	} else {
		int at = -1;
		for (int i = 0; i < m->nlisten; i++) {
			if (m->listen[i].proto == proto && m->listen[i].port == port) {
				at = i;
				break;
			}
		}
		if (on) {
			if (at >= 0) {
				reason = HW_CLOSE_INVALID_INFO;
			} else if (m->nlisten >= c->w->server->cfg.vlan_listeners) {
				reason = HW_CLOSE_THROTTLED;
			} else {
				vlan_listen *nl = realloc(m->listen, (size_t)(m->nlisten + 1) * sizeof(*nl));
				if (!nl) {
					reason = HW_CLOSE_THROTTLED;
				} else {
					m->listen = nl;
					m->listen[m->nlisten++] = (vlan_listen){.proto = proto, .port = port};
				}
			}
		} else if (at < 0) {
			reason = HW_CLOSE_INVALID_INFO;
		} else {
			m->listen[at] = m->listen[--m->nlisten];
		}
	}
	pthread_mutex_unlock(&v->lock);
	if (reason) refuse(c, op, reason);
}

static void op_announce(hw_conn *c, rd *r) {
	hw_vlan *v = c->w->server->vlan;
	vlan_member *m = c->vlan->m;
	uint16_t id = rd_u16(r);
	uint8_t proto = rd_u8(r);
	uint16_t port = rd_u16(r);
	uint8_t name_len = rd_u8(r);
	const uint8_t *name = rd_str(r, name_len, 1, VLAN_SVC_NAME);
	uint16_t txt_len = rd_u16(r);
	const uint8_t *txt = rd_bytes(r, txt_len);
	if (r->bad || txt_len > VLAN_TXT_MAX || (proto != HW_STREAM_TCP && proto != HW_STREAM_UDP)) {
		refuse(c, HW_VLAN_ANNOUNCE, HW_CLOSE_INVALID_INFO);
		conn_violation(c, "vlan_malformed");
		return;
	}
	if (!m) {
		refuse(c, HW_VLAN_ANNOUNCE, HW_CLOSE_INVALID_INFO);
		return;
	}
	if (!rate_ok(c, m)) {
		refuse(c, HW_VLAN_ANNOUNCE, HW_CLOSE_THROTTLED);
		return;
	}
	uint8_t reason = 0;
	pthread_mutex_lock(&v->lock);
	if (!m->room) {
		reason = HW_CLOSE_INVALID_INFO;
	} else {
		vlan_service *sv = NULL;
		for (int i = 0; i < m->nsvc; i++) {
			if (m->svc[i]->id == id) {
				sv = m->svc[i];
				break;
			}
		}
		if (!sv) {
			if (m->nsvc >= c->w->server->cfg.vlan_services) {
				reason = HW_CLOSE_THROTTLED;
			} else {
				vlan_service **ns = realloc(m->svc, (size_t)(m->nsvc + 1) * sizeof(*ns));
				sv = ns ? calloc(1, sizeof(*sv)) : NULL;
				if (ns) m->svc = ns;
				if (!sv) {
					reason = HW_CLOSE_THROTTLED;
				} else {
					m->svc[m->nsvc++] = sv;
				}
			}
		}
		if (sv) {
			sv->id = id;
			sv->proto = proto;
			sv->port = port;
			sv->name_len = name_len;
			memcpy(sv->name, name, name_len);
			sv->txt_len = txt_len;
			memcpy(sv->txt, txt, txt_len);
			uint8_t pkt[2048];
			size_t n = build_service(pkt, 1, m, sv);
			push_room(v->srv, m->room, NULL, pkt, n);
		}
	}
	pthread_mutex_unlock(&v->lock);
	if (reason) refuse(c, HW_VLAN_ANNOUNCE, reason);
}

static void op_withdraw(hw_conn *c, rd *r) {
	hw_vlan *v = c->w->server->vlan;
	vlan_member *m = c->vlan->m;
	uint16_t id = rd_u16(r);
	if (r->bad || !m) {
		refuse(c, HW_VLAN_WITHDRAW, HW_CLOSE_INVALID_INFO);
		return;
	}
	if (!rate_ok(c, m)) {
		refuse(c, HW_VLAN_WITHDRAW, HW_CLOSE_THROTTLED);
		return;
	}
	uint8_t reason = HW_CLOSE_INVALID_INFO;
	pthread_mutex_lock(&v->lock);
	for (int i = 0; m->room && i < m->nsvc; i++) {
		if (m->svc[i]->id != id) continue;
		uint8_t pkt[2048];
		size_t n = build_service(pkt, 0, m, m->svc[i]);
		push_room(v->srv, m->room, NULL, pkt, n);
		free(m->svc[i]);
		m->svc[i] = m->svc[--m->nsvc];
		reason = 0;
		break;
	}
	pthread_mutex_unlock(&v->lock);
	if (reason) refuse(c, HW_VLAN_WITHDRAW, reason);
}

static void op_rename(hw_conn *c, rd *r) {
	hw_vlan *v = c->w->server->vlan;
	vlan_member *m = c->vlan->m;
	uint8_t name_len = rd_u8(r);
	const uint8_t *name = rd_str(r, name_len, 1, VLAN_NAME_MAX);
	if (r->bad || !m) {
		refuse(c, HW_VLAN_RENAME, HW_CLOSE_INVALID_INFO);
		return;
	}
	if (!rate_ok(c, m)) {
		refuse(c, HW_VLAN_RENAME, HW_CLOSE_THROTTLED);
		return;
	}
	pthread_mutex_lock(&v->lock);
	if (m->room) {
		m->name_len = name_len;
		memcpy(m->name, name, name_len);
		uint8_t pkt[2048];
		size_t n = build_peer(pkt, 1, m);
		push_room(v->srv, m->room, NULL, pkt, n);
	}
	pthread_mutex_unlock(&v->lock);
}

static int list_add(uint64_t **l, int *n, int max, uint64_t id) {
	if (list_has(*l, *n, id)) return 0;
	if (*n >= max) return -1;
	uint64_t *nl = realloc(*l, (size_t)(*n + 1) * sizeof(*nl));
	if (!nl) return -1;
	*l = nl;
	nl[(*n)++] = id;
	return 0;
}

static void list_del(uint64_t *l, int *n, uint64_t id) {
	for (int i = 0; i < *n; i++) {
		if (l[i] == id) {
			l[i] = l[--*n];
			return;
		}
	}
}

static void op_owner(hw_conn *c, uint8_t op, rd *r) {
	hw_vlan *v = c->w->server->vlan;
	vlan_member *m = c->vlan->m;
	uint8_t flags = 0;
	const uint8_t *pid = NULL;
	uint32_t member_id = 0;
	if (op == HW_VLAN_ROOM_SET) {
		flags = rd_u8(r);
	} else if (op == HW_VLAN_KICK) {
		member_id = rd_u32(r);
	} else if (op != HW_VLAN_CLOSE_ROOM) {
		pid = rd_bytes(r, 8);
	}
	if (r->bad || !m) {
		refuse(c, op, HW_CLOSE_INVALID_INFO);
		return;
	}
	if (!rate_ok(c, m)) {
		refuse(c, op, HW_CLOSE_THROTTLED);
		return;
	}
	uint8_t reason = 0;
	int self_left = 0;
	pthread_mutex_lock(&v->lock);
	vlan_room *rm = m->room;
	if (!rm || !is_owner(rm, m)) {
		reason = HW_CLOSE_INVALID_INFO;
	} else {
		uint8_t pkt[64];
		switch (op) {
		case HW_VLAN_ROOM_SET:
			rm->flags = flags & HW_VLAN_ROOM_WHITELIST;
			push_room(v->srv, rm, NULL, pkt, build_room(pkt, rm));
			break;
		case HW_VLAN_ALLOW:
			if (list_add(&rm->allow, &rm->nallow, c->w->server->cfg.vlan_room_list, pid64(pid)) != 0) {
				reason = HW_CLOSE_THROTTLED;
			}
			break;
		case HW_VLAN_DISALLOW:
			list_del(rm->allow, &rm->nallow, pid64(pid));
			break;
		case HW_VLAN_BAN:
			if (list_add(&rm->ban, &rm->nban, c->w->server->cfg.vlan_room_list, pid64(pid)) != 0) {
				reason = HW_CLOSE_THROTTLED;
				break;
			}
			for (int i = rm->nmembers - 1; i >= 0; i--) {
				vlan_member *o = rm->members[i];
				if (o != m && o->keyed && pid64(o->player_id) == pid64(pid)) room_evict(v, o, HW_CLOSE_BLOCKED);
			}
			break;
		case HW_VLAN_UNBAN:
			list_del(rm->ban, &rm->nban, pid64(pid));
			break;
		case HW_VLAN_KICK: {
			vlan_member *o = NULL;
			for (int i = 0; i < rm->nmembers; i++) {
				if (rm->members[i]->member_id == member_id) {
					o = rm->members[i];
					break;
				}
			}
			if (!o || o == m) {
				reason = HW_CLOSE_INVALID_INFO;
			} else {
				room_evict(v, o, HW_CLOSE_BLOCKED);
			}
			break;
		}
		case HW_VLAN_CLOSE_ROOM:
			while (rm->nmembers > 0) {
				vlan_member *o = rm->members[rm->nmembers - 1];
				if (o == m) {
					room_remove(v, o);
					self_left = 1;
				} else {
					room_evict(v, o, HW_CLOSE_VOLUNTARY);
				}
			}
			room_drop(v, rm);
			break;
		default:
			reason = HW_CLOSE_INVALID_INFO;
			break;
		}
	}
	pthread_mutex_unlock(&v->lock);
	if (reason) refuse(c, op, reason);
	if (self_left) member_local_leave(c, HW_CLOSE_VOLUNTARY);
}

void vlan_on_packet(hw_conn *c, const hw_wisp_packet *p) {
	if (!c->vlan) return; // not negotiated: an unknown packet type, ignored like any other
	if (p->payload_len < 1) return;
	uint8_t op = p->payload[0];
	rd r = {.p = p->payload + 1, .n = p->payload_len - 1};
	if (p->stream_id != 0) {
		refuse(c, op, HW_CLOSE_INVALID_INFO);
		return;
	}
	if (op != HW_VLAN_JOIN && !c->vlan->m) {
		refuse(c, op, HW_CLOSE_INVALID_INFO);
		return;
	}
	switch (op) {
	case HW_VLAN_JOIN:
		op_join(c, &r);
		break;
	case HW_VLAN_LEAVE:
		op_leave(c);
		break;
	case HW_VLAN_LISTEN:
		op_listen(c, &r, 1);
		break;
	case HW_VLAN_UNLISTEN:
		op_listen(c, &r, 0);
		break;
	case HW_VLAN_ANNOUNCE:
		op_announce(c, &r);
		break;
	case HW_VLAN_WITHDRAW:
		op_withdraw(c, &r);
		break;
	case HW_VLAN_RENAME:
		op_rename(c, &r);
		break;
	case HW_VLAN_ROOM_SET:
	case HW_VLAN_ALLOW:
	case HW_VLAN_DISALLOW:
	case HW_VLAN_BAN:
	case HW_VLAN_UNBAN:
	case HW_VLAN_KICK:
	case HW_VLAN_CLOSE_ROOM:
		op_owner(c, op, &r);
		break;
	default:
		refuse(c, op, HW_CLOSE_INVALID_INFO);
		break;
	}
}

// ---------------------------------------------------------------------------------- bridges

static vlan_end *end_new(hw_stream *s, int udp) {
	vlan_end *e = calloc(1, sizeof(*e));
	if (!e) return NULL;
	e->s = s;
	e->udp = udp;
	hw_buf_init(&e->pending);
	s->vlan = e;
	return e;
}

static uint16_t pick_port(vlan_member *m) {
	uint32_t span = 65536 - VLAN_PORT_LO;
	uint16_t port = (uint16_t)(VLAN_PORT_LO + m->next_port % span);
	m->next_port++;
	return port;
}

static int in_prefix(const hw_vlan *v, uint32_t a) {
	return (a & v->mask) == v->net;
}

static int is_group(const hw_vlan *v, uint32_t a) {
	return a == v->bcast || a == 0xFFFFFFFFu || (a & 0xF0000000u) == 0xE0000000u;
}

int vlan_connect(hw_conn *c, uint32_t id, uint8_t type, const char *host, size_t host_len, uint16_t port) {
	hw_vlan *v = c->w->server->vlan;
	if (!v || !c->vlan) return 0;
	uint32_t a = 0;
	if (parse_ipv4_host(host, host_len, &a) != 0) return 0;
	int group = is_group(v, a);
	if (!in_prefix(v, a) && !group) return 0;
	// A broadcast or multicast CONNECT without UDP on the session is still the vLAN's to refuse:
	// it never goes out.
	vlan_member *m = c->vlan->m;
	if (!m) {
		if (group && !in_prefix(v, a)) return 0; // outside the prefix and not joined: the egress policy's
		conn_send_close(c, id, HW_CLOSE_BLOCKED);
		return 1;
	}
	if (type != HW_STREAM_TCP && type != HW_STREAM_UDP) {
		conn_send_close(c, id, HW_CLOSE_INVALID_INFO);
		return 1;
	}
	if (type == HW_STREAM_UDP && !(c->vlan->flags & HW_VLAN_FLAG_UDP)) {
		conn_send_close(c, id, HW_CLOSE_INVALID_INFO);
		return 1;
	}
	if (group) {
		if (type != HW_STREAM_UDP || port == 0) {
			conn_send_close(c, id, HW_CLOSE_INVALID_INFO);
			return 1;
		}
		hw_stream *s = stream_new_vlan(c, id, HW_STREAM_UDP, c->rx_lane);
		vlan_end *e = s ? end_new(s, 1) : NULL;
		if (!e) {
			if (s) {
				stream_close(s, HW_CLOSE_UNKNOWN, 1);
			} else {
				conn_send_close(c, id, HW_CLOSE_UNKNOWN);
			}
			return 1;
		}
		e->bcast = 1;
		e->dst_vip = a;
		e->dst_port = port;
		e->src_port = pick_port(m);
		atomic_fetch_add(&v->streams, 1);
		return 1;
	}
	uint8_t reason = 0;
	vlan_member *t = NULL;
	pthread_mutex_lock(&v->lock);
	if (!m->room) {
		reason = HW_CLOSE_BLOCKED;
	} else {
		for (int i = 0; i < m->room->nmembers; i++) {
			if (m->room->members[i]->vip == a) {
				t = m->room->members[i];
				break;
			}
		}
		if (!t) {
			reason = HW_CLOSE_UNREACHABLE;
		} else {
			int listening = 0;
			for (int i = 0; i < t->nlisten; i++) {
				if (t->listen[i].proto == type && t->listen[i].port == port) {
					listening = 1;
					break;
				}
			}
			if (!listening) reason = type == HW_STREAM_TCP ? HW_CLOSE_REFUSED : HW_CLOSE_UNREACHABLE;
		}
	}
	if (!reason) member_ref(t);
	pthread_mutex_unlock(&v->lock);
	if (reason) {
		conn_send_close(c, id, reason);
		return 1;
	}
	vlan_bridge *b = calloc(1, sizeof(*b));
	hw_stream *s = b ? stream_new_vlan(c, id, type, c->rx_lane) : NULL;
	vlan_end *e = s ? end_new(s, type == HW_STREAM_UDP) : NULL;
	if (!e) {
		member_unref(t);
		free(b);
		if (s) {
			stream_close(s, HW_CLOSE_UNKNOWN, 1);
		} else {
			conn_send_close(c, id, HW_CLOSE_UNKNOWN);
		}
		return 1;
	}
	atomic_store_explicit(&b->refs, 2,
	                      memory_order_relaxed); // side 0's end, and side 1 (held by the OPEN until it has an end)
	b->udp = type == HW_STREAM_UDP;
	b->w[0] = c->w;
	b->w[1] = t->w;
	b->member[0] = m;
	member_ref(m);
	b->member[1] = t;
	member_ref(t);
	b->end[0] = e;
	e->b = b;
	e->side = 0;
	e->dst_vip = a;
	e->dst_port = port;
	e->src_port = pick_port(m);
	e->confirm = type == HW_STREAM_TCP && c->stream_confirm;
	atomic_fetch_add_explicit(&v->streams, 1, memory_order_relaxed);
	vlan_msg *msg = msg_new(c->w->server, MSG_OPEN, 0);
	if (!msg) {
		member_unref(t);
		bridge_unref(b); // side 1's
		stream_close(s, HW_CLOSE_UNKNOWN, 1);
		return 1;
	}
	msg->b = b; // carries side 1's reference
	msg->side = 1;
	msg->m = t; // carries the ref taken under the lock
	msg->proto = type;
	msg->src_vip = m->vip;
	msg->src_port = e->src_port;
	msg->dst_vip = a;
	msg->dst_port = port;
	if (hw_loop_post(t->w->loop, vlan_task, msg) != 0) {
		member_unref(t);
		bridge_unref(b);
		free(msg);
		stream_close(s, HW_CLOSE_UNKNOWN, 1);
	}
	return 1;
}

// TCP toward this end's client: as much of `pending` as its credit and its connection allow, and
// a GRANT back for what went out.
static void end_try_send(vlan_end *e) {
	hw_stream *s = e->s;
	hw_conn *c = s->conn;
	while (hw_buf_avail(&e->pending) > 0 && !c->closing && !c->paused) {
		uint64_t left = s->credit_limit - s->credit_sent;
		if (left == 0) break;
		size_t n = hw_buf_avail(&e->pending);
		if (n > left) n = (size_t)left;
		if (n > 256 * 1024) n = 256 * 1024;
		if (conn_send_data(c, s, hw_buf_head(&e->pending), n) != 0) return;
		s->credit_sent += n;
		hw_buf_consume(&e->pending, n);
	}
	if (c->closing || !e->b) return;
	uint64_t sent = s->credit_sent;
	if (sent > e->reported && (sent - e->reported >= VLAN_GRANT_STEP || hw_buf_avail(&e->pending) == 0)) {
		e->reported = sent;
		post_bridge(c->w->server, e->b, !e->side, MSG_GRANT, NULL, 0, sent, 0);
	}
	if (hw_buf_avail(&e->pending) == 0) hw_buf_shrink(&e->pending, 4096);
}

// UDP toward this end's client: one DATA, or dropped when its queue is past the mark.
static void end_send_datagram(vlan_end *e, const uint8_t *data, size_t len, const uint8_t *addr) {
	hw_stream *s = e->s;
	hw_conn *c = s->conn;
	hw_vlan *v = c->w->server->vlan;
	if (conn_queued_bytes(c) > c->w->server->cfg.ws_write_high_water) {
		atomic_fetch_add_explicit(&v->dropped, 1, memory_order_relaxed);
		return;
	}
	if (!addr) {
		conn_send_data(c, s, data, len);
		return;
	}
	uint8_t stack[1600];
	uint8_t *buf = len + 6 <= sizeof(stack) ? stack : malloc(len + 6);
	if (!buf) return;
	memcpy(buf, addr, 6);
	memcpy(buf + 6, data, len);
	conn_send_data(c, s, buf, len + 6);
	if (buf != stack) free(buf);
}

static vlan_bridge *fan_bridge(hw_vlan *v, vlan_end *e, vlan_member *self, vlan_member *t) {
	if (e->nfan < 0 || e->nfan > e->fan_cap) return NULL; // never; for the analyzer, as in op_join
	for (int i = 0; i < e->nfan; i++) {
		if (e->fan[i].member_id == t->member_id) return e->fan[i].b;
	}
	if (e->nfan == e->fan_cap) {
		int cap = e->fan_cap ? e->fan_cap * 2 : 8;
		vlan_fan *nf = realloc(e->fan, (size_t)cap * sizeof(*nf));
		if (!nf) return NULL;
		e->fan = nf;
		e->fan_cap = cap;
	}
	vlan_bridge *b = calloc(1, sizeof(*b));
	if (!b) return NULL;
	atomic_store_explicit(&b->refs, 2, memory_order_relaxed);
	b->udp = 1;
	b->bcast = 1;
	b->w[0] = e->s->conn->w;
	b->w[1] = t->w;
	b->member[0] = self;
	member_ref(self);
	b->member[1] = t;
	member_ref(t);
	b->vip1 = t->vip;
	b->port1 = e->dst_port;
	b->end[0] = e;
	vlan_msg *msg = msg_new(v->srv, MSG_OPEN, 0);
	if (!msg) {
		bridge_unref(b);
		bridge_unref(b);
		return NULL;
	}
	e->fan[e->nfan++] = (vlan_fan){.member_id = t->member_id, .b = b};
	msg->b = b;
	msg->side = 1;
	msg->m = t;
	member_ref(t);
	msg->proto = HW_STREAM_UDP;
	msg->src_vip = self->vip;
	msg->src_port = e->src_port;
	msg->dst_vip = e->dst_vip;
	msg->dst_port = e->dst_port;
	if (hw_loop_post(t->w->loop, vlan_task, msg) != 0) {
		member_unref(t);
		free(msg);
		bridge_unref(b); // side 1's: it never opens; the fan keeps side 0's until the end closes
	}
	return b;
}

void vlan_stream_data(hw_stream *s, const uint8_t *data, size_t len) {
	vlan_end *e = s->vlan;
	hw_conn *c = s->conn;
	hw_vlan *v = c->w->server->vlan;
	if (s->state == STREAM_CLOSED) return;
	if (e->bcast) {
		vlan_member *m = c->vlan ? c->vlan->m : NULL;
		if (!m || len > VLAN_BCAST_MAX) {
			atomic_fetch_add(&v->dropped, 1);
			return;
		}
		uint64_t sec = hw_now_ms() / 1000;
		if (sec != m->bc_second) {
			m->bc_second = sec;
			m->bc_count = 0;
		}
		if (++m->bc_count > c->w->server->cfg.vlan_broadcasts_per_second) {
			atomic_fetch_add(&v->dropped, 1);
			return;
		}
		pthread_mutex_lock(&v->lock);
		vlan_room *rm = m->room;
		for (int i = 0; rm && i < rm->nmembers; i++) {
			vlan_member *t = rm->members[i];
			if (t == m) continue;
			int listening = 0;
			for (int k = 0; k < t->nlisten; k++) {
				if (t->listen[k].proto == HW_STREAM_UDP && t->listen[k].port == e->dst_port) {
					listening = 1;
					break;
				}
			}
			if (!listening) continue;
			vlan_bridge *b = fan_bridge(v, e, m, t);
			if (!b) continue;
			if (atomic_load_explicit(&b->inflight[1], memory_order_relaxed) > VLAN_UDP_INFLIGHT) {
				atomic_fetch_add_explicit(&v->dropped, 1, memory_order_relaxed);
				continue;
			}
			post_bridge(v->srv, b, 1, MSG_DATA, data, len, 0, 0);
		}
		pthread_mutex_unlock(&v->lock);
		return;
	}
	vlan_bridge *b = e->b;
	if (!b) return;
	int peer = !e->side;
	if (e->udp) {
		if (atomic_load_explicit(&b->inflight[peer], memory_order_relaxed) > VLAN_UDP_INFLIGHT) {
			atomic_fetch_add_explicit(&v->dropped, 1, memory_order_relaxed);
			return;
		}
		post_bridge(v->srv, b, peer, MSG_DATA, data, len, 0, 0);
		return;
	}
	s->up_recv += len;
	e->queued += len;
	conn_queue_add(c, len);
	post_bridge(v->srv, b, peer, MSG_DATA, data, len, 0, 0);
}

void vlan_stream_resume(hw_stream *s) {
	vlan_end *e = s->vlan;
	if (!e->udp && s->state == STREAM_OPEN) end_try_send(e);
}

void vlan_stream_client_close(hw_stream *s, uint8_t reason) {
	s->vlan->client_reason = reason;
}

static void end_free(hw_conn *c, vlan_end *e) {
	if (e->queued) conn_queue_sub(c, (size_t)e->queued);
	hw_buf_free(&e->pending);
	if (e->accepted_by) {
		atomic_fetch_sub(&e->accepted_by->accepted, 1);
		member_unref(e->accepted_by);
	}
	free(e->fan);
	free(e);
}

void vlan_stream_gone(hw_stream *s, uint8_t reason, int send_close) {
	vlan_end *e = s->vlan;
	hw_conn *c = s->conn;
	hw_vlan *v = c->w->server->vlan;
	s->vlan = NULL;
	// What the other side is told: the client's own clean close stays clean, anything else (the
	// connection ending, the member leaving, an error) is a network error; the server's limits are
	// passed on as they are.
	uint8_t peer_reason;
	if (!send_close) {
		peer_reason = !c->closing && (e->client_reason == HW_CLOSE_VOLUNTARY || e->client_reason == 0)
		                  ? HW_CLOSE_VOLUNTARY
		                  : HW_CLOSE_NETWORK_ERROR;
	} else {
		peer_reason = reason == HW_CLOSE_THROTTLED ? HW_CLOSE_THROTTLED : HW_CLOSE_NETWORK_ERROR;
	}
	if (e->bcast) {
		for (int i = 0; i < e->nfan; i++) {
			vlan_bridge *b = e->fan[i].b;
			b->end[0] = NULL;
			post_bridge(v->srv, b, 1, MSG_CLOSE, NULL, 0, 0, HW_CLOSE_VOLUNTARY);
			bridge_unref(b);
		}
	} else if (e->b) {
		vlan_bridge *b = e->b;
		b->end[e->side] = NULL;
		if (!e->peer_closed) post_bridge(v->srv, b, !e->side, MSG_CLOSE, NULL, 0, 0, peer_reason);
		bridge_unref(b);
	}
	atomic_fetch_sub(&v->streams, 1);
	end_free(c, e);
}

// ---------------------------------------------------------------------------------- messages

// MSG_OPEN on the listener's worker: a stream toward it with ACCEPT, or the connector is told no.
static void msg_open(vlan_msg *msg) {
	vlan_bridge *b = msg->b;
	vlan_member *t = msg->m;
	hw_server *srv = msg->srv;
	hw_vlan *v = srv->vlan;
	hw_conn *c = t->conn;
	uint8_t reason = 0;
	if (!c || c->closing || !c->vlan || c->vlan->m != t) {
		reason = msg->proto == HW_STREAM_TCP ? HW_CLOSE_REFUSED : HW_CLOSE_UNREACHABLE;
	} else if ((c->stream_cap > 0 && hw_map_count(&c->streams) >= (size_t)c->stream_cap) ||
	           atomic_load_explicit(&t->accepted, memory_order_relaxed) >= srv->cfg.vlan_accepts_per_listener) {
		reason = HW_CLOSE_THROTTLED;
	}
	hw_stream *s = NULL;
	vlan_end *e = NULL;
	if (!reason) {
		uint32_t id;
		do {
			id = c->vlan->next_sid++;
			if (c->vlan->next_sid == 0) c->vlan->next_sid = HW_VLAN_SERVER_ID | 1u;
		} while (hw_map_get(&c->streams, id));
		s = stream_new_vlan(c, id, msg->proto, 0);
		e = s ? end_new(s, msg->proto == HW_STREAM_UDP) : NULL;
		if (!e) {
			if (s) stream_close(s, HW_CLOSE_UNKNOWN, 0);
			reason = HW_CLOSE_THROTTLED;
		}
	}
	if (reason) {
		post_bridge(srv, b, 0, MSG_CLOSE, NULL, 0, 0, reason); // a broadcast sender forgets this receiver
		bridge_unref(b);                                       // side 1's: it never opened
		return;
	}
	e->b = b;
	e->side = 1;
	e->accepted_by = t;
	member_ref(t);
	atomic_fetch_add_explicit(&t->accepted, 1, memory_order_relaxed);
	b->end[1] = e;
	atomic_fetch_add_explicit(&v->streams, 1, memory_order_relaxed);
	uint8_t body[1 + 4 + 2 + 4 + 2];
	body[0] = msg->proto;
	put_be32(body + 1, msg->src_vip);
	hw_put_le16(body + 5, msg->src_port);
	put_be32(body + 7, msg->dst_vip);
	hw_put_le16(body + 11, msg->dst_port);
	send_op(c, s->id, HW_VLAN_ACCEPT, body, sizeof(body));
	if (!b->bcast && !c->closing) post_bridge(srv, b, 0, MSG_OPENED, NULL, 0, 0, 0);
}

static void vlan_task(hw_loop *loop, void *ud) {
	vlan_msg *msg = ud;
	vlan_bridge *b = msg->b;
	hw_server *srv = msg->srv;
	switch (msg->kind) {
	case MSG_OPEN:
		msg_open(msg);
		member_unref(msg->m);
		free(msg); // its bridge reference went to the new end, or was dropped
		return;
	case MSG_PUSH: {
		vlan_member *m = msg->m;
		if (m->conn && !m->conn->closing && m->conn->vlan && m->conn->vlan->m == m) {
			conn_send_packet(m->conn, msg->data, msg->len);
		}
		break;
	}
	case MSG_LEFT: {
		vlan_member *m = msg->m;
		hw_conn *c = m->conn;
		if (c && c->vlan && c->vlan->m == m) member_local_leave(c, msg->reason);
		break;
	}
	case MSG_OPENED: {
		vlan_end *e = b->end[msg->side];
		if (e && e->confirm && !e->s->conn->closing) {
			e->confirm = 0;
			conn_send_continue(e->s->conn, e->s->id, srv->window);
		}
		break;
	}
	case MSG_DATA: {
		atomic_fetch_sub_explicit(&b->inflight[msg->side], 1, memory_order_relaxed);
		vlan_end *e = b->end[msg->side];
		if (!e) break;
		if (b->udp) {
			uint8_t addr[6];
			if (b->bcast && msg->side == 0) { // an answer to a broadcast: with the answerer's address
				put_be32(addr, b->vip1);
				hw_put_le16(addr + 4, b->port1);
				end_send_datagram(e, msg->data, msg->len, addr);
			} else {
				end_send_datagram(e, msg->data, msg->len, NULL);
			}
			break;
		}
		if (hw_buf_append(&e->pending, msg->data, msg->len) != 0) {
			stream_close(e->s, HW_CLOSE_UNKNOWN, 1);
			break;
		}
		end_try_send(e);
		break;
	}
	case MSG_GRANT: {
		vlan_end *e = b->end[msg->side];
		if (!e || msg->value <= e->peer_delivered) break;
		hw_stream *s = e->s;
		hw_conn *c = s->conn;
		uint64_t delta = msg->value - e->peer_delivered;
		e->peer_delivered = msg->value;
		if (delta > e->queued) delta = e->queued;
		e->queued -= delta;
		conn_queue_sub(c, (size_t)delta);
		uint64_t budget = c->up_window ? c->up_window : 65536;
		uint64_t limit = msg->value + budget;
		if (s->up_limit && limit >= s->up_limit + budget / 4) {
			s->up_limit = limit;
			conn_send_upload_credit(c, s->id, limit);
		}
		break;
	}
	case MSG_CLOSE: {
		vlan_end *e = b->end[msg->side];
		if (!e) break;
		if (b->bcast && msg->side == 0) {
			// One receiver of a broadcast went: forget its bridge, the sender stays.
			for (int i = 0; i < e->nfan; i++) {
				if (e->fan[i].b == b) {
					e->fan[i] = e->fan[--e->nfan];
					b->end[0] = NULL;
					bridge_unref(b);
					break;
				}
			}
			break;
		}
		e->peer_closed = 1;
		stream_close(e->s, msg->reason ? msg->reason : HW_CLOSE_VOLUNTARY, 1);
		break;
	}
	default:
		break;
	}
	if (msg->m) member_unref(msg->m);
	if (b) bridge_unref(b);
	free(msg);
}

// ---------------------------------------------------------------------------------- maintenance

typedef struct {
	hw_vlan *v;
	uint64_t now;
	vlan_room **gone;
	int n, cap;
} expire_arg;

static int expire_visit(const char *key, void *value, void *ud) {
	vlan_room *r = value;
	expire_arg *a = ud;
	if (r->nmembers || !r->empty_since) return 0;
	if (a->now - r->empty_since < (uint64_t)a->v->cfg->vlan_room_idle_s * 1000) return 0;
	if (a->n == a->cap) {
		int cap = a->cap ? a->cap * 2 : 16;
		vlan_room **ng = realloc(a->gone, (size_t)cap * sizeof(*ng));
		if (!ng) return 1;
		a->gone = ng;
		a->cap = cap;
	}
	a->gone[a->n++] = r;
	return 0;
}

void vlan_maint_tick(hw_server *srv) {
	hw_vlan *v = srv->vlan;
	if (!v) return;
	expire_arg a = {.v = v, .now = hw_now_ms()};
	pthread_mutex_lock(&v->lock);
	hw_smap_each(&v->rooms, expire_visit, &a);
	for (int i = 0; i < a.n; i++) room_drop(v, a.gone[i]);
	pthread_mutex_unlock(&v->lock);
	free(a.gone);
	static uint64_t last_evict;
	if (v->joins && a.now - last_evict >= 60000) {
		last_evict = a.now;
		hw_window_evict(v->joins, 120000);
	}
}

void vlan_stats(const hw_server *srv, uint64_t *rooms, uint64_t *members, uint64_t *streams, uint64_t *dropped) {
	hw_vlan *v = srv->vlan;
	if (!v) {
		*rooms = *members = *streams = *dropped = 0;
		return;
	}
	pthread_mutex_lock(&v->lock);
	*rooms = (uint64_t)v->nrooms;
	pthread_mutex_unlock(&v->lock);
	*members = atomic_load_explicit(&v->members, memory_order_relaxed);
	*streams = atomic_load_explicit(&v->streams, memory_order_relaxed);
	*dropped = atomic_load_explicit(&v->dropped, memory_order_relaxed);
}
