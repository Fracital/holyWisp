/*
 * holywisp/dns.h implementation.
 */
#include "holywisp/dns.h"

#include "holywisp/hw.h"
#include "holywisp/smap.h"
#include "holywisp/sys.h"

#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <netinet/in.h>

#define DNS_MAX_MSG        4096
#define DNS_MAX_NAME       253
#define DNS_TYPE_A         1
#define DNS_TYPE_CNAME     5
#define DNS_TYPE_AAAA      28
#define DNS_CACHE_SHARDS   16
#define DNS_CACHE_MIN_CAP  16

// Locale-independent ASCII lowercase table.
static const uint8_t k_lower[256] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
    0x40, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
    0x60, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x7b, 0x7c, 0x7d, 0x7e, 0x7f,
    0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
    0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f,
    0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
    0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
    0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf,
    0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf,
    0xe0, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};

// Allowed label bytes: [A-Za-z0-9_-].
static const uint8_t k_label_char[256] = {
    ['-'] = 1, ['_'] = 1,
    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1,
    ['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1,
    ['J'] = 1, ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1,
    ['S'] = 1, ['T'] = 1, ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
    ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1,
    ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1,
    ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

// ---------------------------------------------------------------------------------- messages

size_t hw_dns_build_query(uint8_t *out, size_t cap, uint16_t id, const char *host, uint16_t qtype) {
	if (cap < 19 || !host || !host[0]) return 0;
	out[0] = (uint8_t)(id >> 8);
	out[1] = (uint8_t)id;
	out[2] = 0x01; // RD
	out[3] = 0x00;
	out[4] = 0;
	out[5] = 1; // QDCOUNT
	out[6] = 0;
	out[7] = 0;
	out[8] = 0;
	out[9] = 0;
	out[10] = 0;
	out[11] = 0;
	size_t o = 12;
	size_t total = 0;
	const char *p = host;
	while (*p) {
		if (o + 6 >= cap) return 0;
		size_t len_pos = o++;
		size_t label = 0;
		while (*p && *p != '.') {
			unsigned char ch = (unsigned char)*p++;
			if (!k_label_char[ch] || ++label > 63 || o + 5 >= cap) return 0;
			out[o++] = ch;
		}
		if (label == 0) return 0;
		out[len_pos] = (uint8_t)label;
		total += label;
		if (*p == '.') {
			p++;
			total++; // counts separator or trailing dot toward strlen(host) <= DNS_MAX_NAME
		}
		if (total > DNS_MAX_NAME) return 0;
	}
	if (total == 0 || o + 5 > cap) return 0;
	out[o++] = 0;
	out[o++] = (uint8_t)(qtype >> 8);
	out[o++] = (uint8_t)qtype;
	out[o++] = 0;
	out[o++] = 1; // IN
	return o;
}

// Skip a (possibly compressed) name starting at off. Returns the offset after it or 0 on error.
static size_t skip_name(const uint8_t *msg, size_t len, size_t off) {
	int hops = 0;
	for (;;) {
		if (off >= len) return 0;
		uint8_t l = msg[off];
		if (l == 0) return off + 1;
		if ((l & 0xC0) == 0xC0) return off + 2 <= len ? off + 2 : 0;
		if (l > 63) return 0;
		size_t next = off + 1 + l;
		if (next > len) return 0;
		off = next;
		if (++hops > 128) return 0;
	}
}

static int add_addr(hw_dns_result *res, int family, const uint8_t *rdata, uint16_t rdlen) {
	if (res->count >= HW_DNS_MAX_ADDRS) return 0;
	struct sockaddr_storage *ss = &res->addrs[res->count];
	if (family == AF_INET) {
		if (rdlen != 4) return 0;
		struct sockaddr_in *v4 = (struct sockaddr_in *)ss;
		memset(v4, 0, sizeof(*v4));
		v4->sin_family = AF_INET;
		memcpy(&v4->sin_addr, rdata, 4);
		res->lens[res->count] = sizeof(*v4);
	} else {
		if (rdlen != 16) return 0;
		struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)ss;
		memset(v6, 0, sizeof(*v6));
		v6->sin6_family = AF_INET6;
		memcpy(&v6->sin6_addr, rdata, 16);
		res->lens[res->count] = sizeof(*v6);
	}
	res->count++;
	return 1;
}

// A record's TTL bounds how long the whole answer may be kept: the smallest one counts, a
// CNAME's like an address's, and 0 is a TTL like any other (do not keep it at all).
static void note_ttl(hw_dns_result *res, uint32_t ttl) {
	if (!res->ttl_known || ttl < res->ttl_s) res->ttl_s = ttl;
	res->ttl_known = 1;
}

// Whether the question section of a response is the one question that was asked: this name
// (letters compared without case), this type, class IN. Returns the offset after it, or 0.
static size_t match_question(const uint8_t *msg, size_t len, const char *host, uint16_t qtype) {
	if (len < 17 || msg[4] != 0 || msg[5] != 1 || !host || !host[0]) return 0; // QDCOUNT is 1
	size_t o = 12;
	size_t total = 0;
	const char *p = host;
	while (*p) {
		if (o >= len) return 0;
		uint8_t mlen = msg[o++];
		if (mlen == 0 || mlen > 63 || o + mlen >= len) return 0;
		size_t label = 0;
		while (*p && *p != '.') {
			unsigned char hc = (unsigned char)*p++;
			if (!k_label_char[hc] || ++label > mlen) return 0;
			if (k_lower[msg[o++]] != k_lower[hc]) return 0;
		}
		if (label != mlen) return 0;
		total += label;
		if (*p == '.') {
			p++;
			total++;
		}
		if (total > DNS_MAX_NAME) return 0;
	}
	if (total == 0 || o + 5 > len) return 0;
	if (msg[o] != 0) return 0;
	if ((uint16_t)((uint16_t)msg[o + 1] << 8 | msg[o + 2]) != qtype) return 0;
	if (msg[o + 3] != 0 || msg[o + 4] != 1) return 0; // IN
	return o + 5;
}

int hw_dns_parse_response(const uint8_t *msg, size_t len, uint16_t id, const char *host, uint16_t qtype,
                          hw_dns_result *res, int *rcode_out) {
	if (len < 12) return HW_ERR_INVALID;
	if ((uint16_t)((uint16_t)msg[0] << 8 | msg[1]) != id) return HW_ERR_INVALID;
	if (!(msg[2] & 0x80)) return HW_ERR_INVALID; // not a response
	// The id is 16 bits, and whoever can send to our port can try all of them. The echoed
	// question is what ties an answer to what was asked: without it, an answer for any name,
	// from anyone who guessed the id, would be cached under this one.
	size_t off = match_question(msg, len, host, qtype);
	if (!off) return HW_ERR_INVALID;
	if (msg[2] & 0x02) return HW_ERR_AGAIN; // truncated: caller may retry over another server
	*rcode_out = msg[3] & 0x0F;
	uint16_t an = (uint16_t)((uint16_t)msg[6] << 8 | msg[7]);
	for (uint16_t i = 0; i < an; i++) {
		off = skip_name(msg, len, off);
		if (!off || off + 10 > len) return HW_ERR_INVALID;
		uint16_t type = (uint16_t)((uint16_t)msg[off] << 8 | msg[off + 1]);
		uint32_t ttl = (uint32_t)msg[off + 4] << 24 | (uint32_t)msg[off + 5] << 16 | (uint32_t)msg[off + 6] << 8 |
		               msg[off + 7];
		uint16_t rdlen = (uint16_t)((uint16_t)msg[off + 8] << 8 | msg[off + 9]);
		off += 10;
		if (off + rdlen > len) return HW_ERR_INVALID;
		// CNAMEs in the answer section are followed by the target's records, which we take as
		// they come; no name matching is needed for a client that asked one question.
		int used = type == DNS_TYPE_CNAME;
		if (type == DNS_TYPE_A) used = add_addr(res, AF_INET, msg + off, rdlen);
		else if (type == DNS_TYPE_AAAA) used = add_addr(res, AF_INET6, msg + off, rdlen);
		if (used) note_ttl(res, ttl);
		off += rdlen;
	}
	return HW_OK;
}

static void copy_result(hw_dns_result *dst, const hw_dns_result *src) {
	int n = src->count;
	if (n < 0) n = 0;
	if (n > HW_DNS_MAX_ADDRS) n = HW_DNS_MAX_ADDRS;
	dst->count = n;
	dst->ttl_s = src->ttl_s;
	dst->ttl_known = src->ttl_known;
	for (int i = 0; i < n; i++) {
		socklen_t l = src->lens[i];
		if (l > sizeof(dst->addrs[i])) l = sizeof(dst->addrs[i]);
		memcpy(&dst->addrs[i], &src->addrs[i], l);
		dst->lens[i] = l;
	}
}

void hw_dns_order(hw_dns_result *res, enum hw_dns_order order) {
	if (order == HW_DNS_VERBATIM || res->count <= 1) return;
	hw_dns_result tmp;
	copy_result(&tmp, res);
	int first = order == HW_DNS_IPV4_FIRST ? AF_INET : AF_INET6;
	int n = 0;
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < tmp.count; i++) {
			int fam = tmp.addrs[i].ss_family;
			if ((pass == 0) == (fam == first)) {
				socklen_t l = tmp.lens[i];
				memcpy(&res->addrs[n], &tmp.addrs[i], l);
				res->lens[n] = l;
				n++;
			}
		}
	}
}

void hw_dns_set_port(hw_dns_result *res, uint16_t port) {
	uint16_t nport = htons(port);
	for (int i = 0; i < res->count; i++) {
		if (res->addrs[i].ss_family == AF_INET) {
			((struct sockaddr_in *)&res->addrs[i])->sin_port = nport;
		} else {
			((struct sockaddr_in6 *)&res->addrs[i])->sin6_port = nport;
		}
	}
}

// ---------------------------------------------------------------------------------- transport

// The transaction id is the one secret in a query besides its source port, so it comes from the
// kernel's random source: an id that follows from a counter, the pid and the clock is an id an
// off-path sender can predict.
static uint16_t next_id(void) {
	uint16_t id;
	if (hw_sys_random(&id, sizeof(id)) == 0) return id;
	// No random source. Better a guessable id than no lookups at all; the question match and the
	// connected socket still stand.
	static _Atomic uint32_t counter;
	uint32_t c = atomic_fetch_add_explicit(&counter, 0x9E37u, memory_order_relaxed);
	return (uint16_t)(c ^ (uint32_t)getpid() ^ (uint32_t)hw_now_ms());
}

// One question in flight to one server: its own socket (so its own source port, as a resolver
// that sends A and AAAA from two sockets does) and its own answer, merged once both are in.
typedef struct dns_question {
	uint16_t qtype;
	uint16_t id;
	int fd;
	int err; // -1 while it waits for its answer, then 0 or a getaddrinfo error
	hw_dns_result res;
} dns_question;

static void question_send(dns_question *q, const struct sockaddr *server, socklen_t slen, const char *host) {
	uint8_t msg[512];
	q->fd = -1;
	q->id = next_id();
	q->res.count = 0;
	q->res.ttl_s = 0;
	q->res.ttl_known = 0;
	size_t qlen = hw_dns_build_query(msg, sizeof(msg), q->id, host, q->qtype);
	if (!qlen) {
		q->err = EAI_NONAME;
		return;
	}
	q->fd = hw_sys_socket(server->sa_family, SOCK_DGRAM, 0, 0);
	if (q->fd < 0) {
		q->err = EAI_SYSTEM;
		return;
	}
	if (connect(q->fd, server, slen) != 0 || send(q->fd, msg, qlen, 0) != (ssize_t)qlen) {
		q->err = EAI_AGAIN;
		return;
	}
	q->err = -1;
}

// The socket is readable: take the datagram, and settle the question if it is the answer.
static void question_read(dns_question *q, const char *host) {
	uint8_t buf[DNS_MAX_MSG];
	ssize_t n = recv(q->fd, buf, sizeof(buf), 0);
	if (n < 0) {
		q->err = EAI_AGAIN;
		return;
	}
	// Parsed apart from the answer kept, so that a message that turns out not to be ours, or to
	// be malformed past its first records, leaves nothing behind.
	hw_dns_result res;
	res.count = 0;
	res.ttl_s = 0;
	res.ttl_known = 0;
	int rcode = 0;
	int pr = hw_dns_parse_response(buf, (size_t)n, q->id, host, q->qtype, &res, &rcode);
	if (pr == HW_ERR_INVALID) return; // not ours; keep waiting
	if (pr == HW_ERR_AGAIN) {
		q->err = EAI_AGAIN;
	} else if (rcode == 3) {
		q->err = EAI_NONAME;
	} else if (rcode != 0) {
		q->err = EAI_FAIL;
	} else {
		copy_result(&q->res, &res);
		q->err = 0;
	}
}

// A and AAAA to one server at once, both within one timeout: a lookup holds its resolver thread
// for the slower of the two, not for their sum. The answers are merged in the order they were
// once asked in, A first, so dns-order verbatim sees what it always saw.
static void query_server(const struct sockaddr *server, socklen_t slen, const char *host, int timeout_ms,
                         hw_dns_result *res, int *ra, int *raaaa) {
	dns_question qs[2];
	qs[0].qtype = DNS_TYPE_A;
	qs[1].qtype = DNS_TYPE_AAAA;
	for (int i = 0; i < 2; i++) question_send(&qs[i], server, slen, host);
	uint64_t deadline = hw_now_ms() + (uint64_t)timeout_ms;
	for (;;) {
		struct pollfd pfd[2];
		dns_question *of[2];
		int n = 0;
		for (int i = 0; i < 2; i++) {
			if (qs[i].err != -1) continue;
			pfd[n] = (struct pollfd){.fd = qs[i].fd, .events = POLLIN};
			of[n++] = &qs[i];
		}
		if (n == 0) break;
		uint64_t now = hw_now_ms();
		int r = now >= deadline ? 0 : poll(pfd, (nfds_t)n, (int)(deadline - now));
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) {
			for (int i = 0; i < n; i++) of[i]->err = EAI_AGAIN;
			break;
		}
		for (int i = 0; i < n; i++) {
			if (pfd[i].revents) question_read(of[i], host);
		}
	}
	for (int i = 0; i < 2; i++) {
		if (qs[i].fd >= 0) close(qs[i].fd);
		for (int k = 0; k < qs[i].res.count && res->count < HW_DNS_MAX_ADDRS; k++) {
			socklen_t l = qs[i].res.lens[k];
			memcpy(&res->addrs[res->count], &qs[i].res.addrs[k], l);
			res->lens[res->count] = l;
			res->count++;
		}
		if (qs[i].res.ttl_known) note_ttl(res, qs[i].res.ttl_s);
	}
	*ra = qs[0].err;
	*raaaa = qs[1].err;
}

int hw_dns_query(const struct sockaddr_storage *servers, const socklen_t *server_lens, int nservers, const char *host,
                 int timeout_ms, hw_dns_result *out) {
	out->count = 0;
	out->ttl_s = 0;
	out->ttl_known = 0;
	if (nservers <= 0) return EAI_FAIL;
	int last = EAI_AGAIN;
	for (int s = 0; s < nservers; s++) {
		hw_dns_result res;
		res.count = 0;
		res.ttl_s = 0;
		res.ttl_known = 0;
		int ra = 0, raaaa = 0;
		query_server((const struct sockaddr *)&servers[s], server_lens[s], host, timeout_ms, &res, &ra, &raaaa);
		if (res.count > 0) {
			copy_result(out, &res);
			return 0;
		}
		if (ra == EAI_NONAME && raaaa == EAI_NONAME) return EAI_NONAME;
		if (ra == 0 && raaaa == 0) return EAI_NODATA;
		last = ra != 0 ? ra : raaaa;
	}
	return last;
}

// ---------------------------------------------------------------------------------- cache

// Compact address representation inside the cache (32 B vs 132 B sockaddr_storage + socklen_t).
typedef struct cache_addr {
	union {
		struct sockaddr_in v4;
		struct sockaddr_in6 v6;
	} u;
	uint8_t len;
} cache_addr;

// Variable-size cache allocation: header + cache_addr[count] + char key[key_len + 1].
// A 1-address entry uses ~80 B instead of ~2144 B + strdup, eliminating large copies on hits.
typedef struct cache_entry {
	uint64_t expires_ms;
	uint32_t ttl_s;
	int err;
	uint16_t key_len;
	uint8_t count;
	uint8_t ttl_known;
} cache_entry;

static cache_entry g_cache_tomb;
#define CACHE_TOMB (&g_cache_tomb)

static inline const cache_addr *entry_addrs_c(const cache_entry *e) {
	return (const cache_addr *)(e + 1);
}

static inline cache_addr *entry_addrs(cache_entry *e) {
	return (cache_addr *)(e + 1);
}

static inline const char *entry_key_c(const cache_entry *e) {
	return (const char *)(entry_addrs_c(e) + e->count);
}

static inline char *entry_key(cache_entry *e) {
	return (char *)(entry_addrs(e) + e->count);
}

typedef struct cache_slot {
	uint32_t hash;
	uint16_t key_len;
	uint16_t pad;
	cache_entry *entry; // NULL = empty, CACHE_TOMB = deleted
} cache_slot;

typedef struct dns_cache_shard {
	_Alignas(64) pthread_rwlock_t lock;
	cache_slot *slots;
	size_t cap;
	size_t count;
	size_t used;
} dns_cache_shard;

struct hw_dns_cache {
	uint32_t ttl_s;
	uint32_t negative_ttl_s;
	size_t max_entries;
	_Atomic size_t total_count;
	dns_cache_shard shards[DNS_CACHE_SHARDS];
};

static size_t lower_key(char dst[256], const char *src) {
	size_t i = 0;
	for (; src[i] && i < 255; i++) dst[i] = (char)k_lower[(unsigned char)src[i]];
	dst[i] = '\0';
	if (i > 1 && dst[i - 1] == '.') {
		i--;
		dst[i] = '\0';
	}
	return i;
}

static inline size_t shard_for(uint64_t h64) {
	return (size_t)((h64 >> 56) & (DNS_CACHE_SHARDS - 1));
}

static inline uint32_t hash32_for(uint64_t h64) {
	uint32_t h = (uint32_t)(h64 ^ (h64 >> 32));
	return h ? h : 1;
}

static int shard_rehash(dns_cache_shard *sh, size_t new_cap) {
	cache_slot *slots = calloc(new_cap, sizeof(*slots));
	if (!slots) return -1;
	cache_slot *old = sh->slots;
	size_t old_cap = sh->cap;
	sh->slots = slots;
	sh->cap = new_cap;
	sh->count = 0;
	sh->used = 0;
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < old_cap; i++) {
		cache_entry *e = old[i].entry;
		if (!e || e == CACHE_TOMB) continue;
		size_t idx = old[i].hash & mask;
		while (slots[idx].entry) idx = (idx + 1) & mask;
		slots[idx] = old[i];
		sh->count++;
		sh->used++;
	}
	free(old);
	return 0;
}

static cache_slot *shard_find(const dns_cache_shard *sh, const char *key, size_t klen, uint32_t hash) {
	if (sh->cap == 0) return NULL;
	size_t mask = sh->cap - 1;
	size_t idx = hash & mask;
	for (;;) {
		cache_slot *s = &sh->slots[idx];
		cache_entry *e = s->entry;
		if (!e) return NULL;
		if (e != CACHE_TOMB && s->hash == hash && s->key_len == klen && memcmp(entry_key_c(e), key, klen) == 0) {
			return s;
		}
		idx = (idx + 1) & mask;
	}
}

static void unpack_entry(const cache_entry *e, hw_dns_result *res, int *err) {
	if (err) *err = e->err;
	if (!res) return;
	res->ttl_s = e->ttl_s;
	res->ttl_known = e->ttl_known;
	uint8_t n = e->count;
	res->count = n;
	if (e->err != 0 || n == 0) return;
	const cache_addr *addrs = entry_addrs_c(e);
	for (uint8_t i = 0; i < n; i++) {
		uint8_t l = addrs[i].len;
		memcpy(&res->addrs[i], &addrs[i].u, l);
		res->lens[i] = l;
	}
}

static cache_entry *entry_alloc(const char *key, size_t klen, const hw_dns_result *res, int err, uint64_t expires_ms) {
	uint8_t count = 0;
	if (!err && res && res->count > 0) {
		int rc = res->count > HW_DNS_MAX_ADDRS ? HW_DNS_MAX_ADDRS : res->count;
		for (int i = 0; i < rc; i++) {
			if (res->lens[i] > 0 && res->lens[i] <= sizeof(((cache_addr *)0)->u)) count++;
		}
	}
	size_t sz = sizeof(cache_entry) + (size_t)count * sizeof(cache_addr) + klen + 1;
	cache_entry *e = malloc(sz);
	if (!e) return NULL;
	e->expires_ms = expires_ms;
	e->ttl_s = (!err && res) ? res->ttl_s : 0;
	e->err = err;
	e->key_len = (uint16_t)klen;
	e->count = count;
	e->ttl_known = (!err && res) ? (uint8_t)res->ttl_known : 0;
	if (count > 0) {
		cache_addr *addrs = entry_addrs(e);
		int rc = res->count > HW_DNS_MAX_ADDRS ? HW_DNS_MAX_ADDRS : res->count;
		uint8_t w = 0;
		for (int i = 0; i < rc; i++) {
			socklen_t l = res->lens[i];
			if (l == 0 || l > sizeof(addrs[w].u)) continue;
			memcpy(&addrs[w].u, &res->addrs[i], l);
			addrs[w].len = (uint8_t)l;
			w++;
		}
	}
	char *kdst = entry_key(e);
	memcpy(kdst, key, klen);
	kdst[klen] = '\0';
	return e;
}

hw_dns_cache *hw_dns_cache_new(uint32_t ttl_s, uint32_t negative_ttl_s, size_t max_entries) {
	hw_dns_cache *c = calloc(1, sizeof(*c));
	if (!c) return NULL;
	c->ttl_s = ttl_s;
	c->negative_ttl_s = negative_ttl_s;
	c->max_entries = max_entries ? max_entries : 65536;
	atomic_init(&c->total_count, 0);
	for (size_t i = 0; i < DNS_CACHE_SHARDS; i++) {
		if (pthread_rwlock_init(&c->shards[i].lock, NULL) != 0) {
			while (i > 0) pthread_rwlock_destroy(&c->shards[--i].lock);
			free(c);
			return NULL;
		}
	}
	return c;
}

void hw_dns_cache_free(hw_dns_cache *c) {
	if (!c) return;
	for (size_t s = 0; s < DNS_CACHE_SHARDS; s++) {
		dns_cache_shard *sh = &c->shards[s];
		for (size_t i = 0; i < sh->cap; i++) {
			cache_entry *e = sh->slots[i].entry;
			if (e && e != CACHE_TOMB) free(e);
		}
		free(sh->slots);
		pthread_rwlock_destroy(&sh->lock);
	}
	free(c);
}

int hw_dns_cache_get(hw_dns_cache *c, const char *host, hw_dns_result *res, int *err) {
	if (!c || !host) return 0;
	char key[256];
	size_t klen = lower_key(key, host);
	uint64_t h64 = hw_hash_bytes(key, klen);
	dns_cache_shard *sh = &c->shards[shard_for(h64)];
	uint32_t hash = hash32_for(h64);

	int hit = 0;
	int expired = 0;
	uint64_t now = 0;
	pthread_rwlock_rdlock(&sh->lock);
	cache_slot *s = shard_find(sh, key, klen, hash);
	if (s) {
		cache_entry *e = s->entry;
		now = hw_now_ms();
		if (now < e->expires_ms) {
			unpack_entry(e, res, err);
			hit = 1;
		} else {
			expired = 1;
		}
	}
	pthread_rwlock_unlock(&sh->lock);

	if (expired) {
		pthread_rwlock_wrlock(&sh->lock);
		s = shard_find(sh, key, klen, hash);
		if (s && now >= s->entry->expires_ms) {
			cache_entry *old = s->entry;
			s->entry = CACHE_TOMB;
			s->hash = 0;
			s->key_len = 0;
			sh->count--;
			atomic_fetch_sub_explicit(&c->total_count, 1, memory_order_relaxed);
			free(old);
		}
		pthread_rwlock_unlock(&sh->lock);
	}
	return hit;
}

void hw_dns_cache_put(hw_dns_cache *c, const char *host, const hw_dns_result *res, int err) {
	if (!c || !host) return;
	uint32_t ttl = err ? c->negative_ttl_s : c->ttl_s;
	// The configured lifetime is a cap. An answer that came with a TTL is kept no longer than
	// that, and one that came with a TTL of 0 is not kept at all: its owner said so, typically
	// because the address is about to change.
	if (!err && res && res->ttl_known && res->ttl_s < ttl) ttl = res->ttl_s;
	if (ttl == 0) return;

	char key[256];
	size_t klen = lower_key(key, host);
	uint64_t h64 = hw_hash_bytes(key, klen);
	dns_cache_shard *sh = &c->shards[shard_for(h64)];
	uint32_t hash = hash32_for(h64);
	uint64_t expires_ms = hw_now_ms() + (uint64_t)ttl * 1000ULL;

	cache_entry *e = entry_alloc(key, klen, res, err, expires_ms);
	if (!e) return;

	pthread_rwlock_wrlock(&sh->lock);
	cache_slot *existing = shard_find(sh, key, klen, hash);
	if (existing) {
		cache_entry *old = existing->entry;
		existing->entry = e;
		pthread_rwlock_unlock(&sh->lock);
		free(old);
		return;
	}
	if (atomic_load_explicit(&c->total_count, memory_order_relaxed) >= c->max_entries) {
		pthread_rwlock_unlock(&sh->lock);
		hw_dns_cache_expire(c);
		pthread_rwlock_wrlock(&sh->lock);
		existing = shard_find(sh, key, klen, hash);
		if (existing) {
			cache_entry *old = existing->entry;
			existing->entry = e;
			pthread_rwlock_unlock(&sh->lock);
			free(old);
			return;
		}
		if (atomic_load_explicit(&c->total_count, memory_order_relaxed) >= c->max_entries) {
			pthread_rwlock_unlock(&sh->lock);
			free(e);
			return;
		}
	}
	if (sh->cap == 0 && shard_rehash(sh, DNS_CACHE_MIN_CAP) != 0) {
		pthread_rwlock_unlock(&sh->lock);
		free(e);
		return;
	}
	if ((sh->used + 1) * 10 > sh->cap * 7) {
		size_t new_cap = sh->count * 2 > sh->cap ? sh->cap * 2 : sh->cap;
		if (shard_rehash(sh, new_cap) != 0) {
			pthread_rwlock_unlock(&sh->lock);
			free(e);
			return;
		}
	}
	size_t mask = sh->cap - 1;
	size_t idx = hash & mask;
	cache_slot *tomb = NULL;
	for (;;) {
		cache_slot *s = &sh->slots[idx];
		if (!s->entry) {
			cache_slot *dst = tomb ? tomb : s;
			if (!tomb) sh->used++;
			dst->hash = hash;
			dst->key_len = (uint16_t)klen;
			dst->entry = e;
			sh->count++;
			atomic_fetch_add_explicit(&c->total_count, 1, memory_order_relaxed);
			break;
		}
		if (s->entry == CACHE_TOMB && !tomb) tomb = s;
		idx = (idx + 1) & mask;
	}
	pthread_rwlock_unlock(&sh->lock);
}

void hw_dns_cache_expire(hw_dns_cache *c) {
	if (!c) return;
	uint64_t now = hw_now_ms();
	for (size_t s = 0; s < DNS_CACHE_SHARDS; s++) {
		dns_cache_shard *sh = &c->shards[s];
		size_t dropped = 0;
		pthread_rwlock_wrlock(&sh->lock);
		for (size_t i = 0; i < sh->cap; i++) {
			cache_entry *e = sh->slots[i].entry;
			if (!e || e == CACHE_TOMB) continue;
			if (e->expires_ms <= now) {
				sh->slots[i].entry = CACHE_TOMB;
				sh->slots[i].hash = 0;
				sh->slots[i].key_len = 0;
				sh->count--;
				dropped++;
				free(e);
			}
		}
		pthread_rwlock_unlock(&sh->lock);
		if (dropped) atomic_fetch_sub_explicit(&c->total_count, dropped, memory_order_relaxed);
	}
}

size_t hw_dns_cache_count(hw_dns_cache *c) {
	if (!c) return 0;
	return atomic_load_explicit(&c->total_count, memory_order_relaxed);
}
