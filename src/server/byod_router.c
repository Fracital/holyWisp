/*
 * server/byod_router.h implementation: thread-safe BYOD domain router (`linkroute:v1`) with
 * fresh/stale LRU caching and outage circuit breaker, plus Workbox-inspired SW generator.
 */
#include "byod_router.h"

#include "holywisp/hw.h"
#include "holywisp/smap.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <poll.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#define BYOD_BUCKETS 1024

typedef struct byod_entry {
	uint32_t hash;
	uint16_t host_len;
	uint16_t site_len;
	uint64_t fresh_until_ms;
	uint64_t stale_until_ms;
	struct byod_entry *hash_next;
	struct byod_entry *lru_prev;
	struct byod_entry *lru_next;
	char host[HW_BYOD_HOST_MAX];
	char site[HW_BYOD_SITE_MAX];
} byod_entry;

struct hw_byod_router {
	hw_redis *redis;
	hw_byod_config cfg;
	pthread_mutex_t mu;
	uint64_t outage_until_ms;
	byod_entry *buckets[BYOD_BUCKETS];
	byod_entry *lru_head; // most recently used
	byod_entry *lru_tail; // least recently used
	size_t count;
};

static inline uint32_t byod_hash_len(const char *s, size_t len) {
	return (uint32_t)hw_hash_bytes(s, len);
}

static inline void set_lit(char *dst, size_t cap, const char *lit, size_t len) {
	if (len + 1 <= cap) memcpy(dst, lit, len + 1);
}

#define SET_LIT(dst, lit) set_lit((dst), sizeof(dst), (lit), sizeof(lit) - 1)

// Host character LUT: 0 = invalid, low 7 bits = lowercased char, bit 7 = letter or '-'.
static const uint8_t HOST_CHAR_LUT[256] = {
    ['-'] = '-' | 0x80, ['.'] = '.',
    ['0'] = '0',        ['1'] = '1', ['2'] = '2', ['3'] = '3', ['4'] = '4',
    ['5'] = '5',        ['6'] = '6', ['7'] = '7', ['8'] = '8', ['9'] = '9',
    ['A'] = 'a' | 0x80, ['B'] = 'b' | 0x80, ['C'] = 'c' | 0x80, ['D'] = 'd' | 0x80, ['E'] = 'e' | 0x80,
    ['F'] = 'f' | 0x80, ['G'] = 'g' | 0x80, ['H'] = 'h' | 0x80, ['I'] = 'i' | 0x80, ['J'] = 'j' | 0x80,
    ['K'] = 'k' | 0x80, ['L'] = 'l' | 0x80, ['M'] = 'm' | 0x80, ['N'] = 'n' | 0x80, ['O'] = 'o' | 0x80,
    ['P'] = 'p' | 0x80, ['Q'] = 'q' | 0x80, ['R'] = 'r' | 0x80, ['S'] = 's' | 0x80, ['T'] = 't' | 0x80,
    ['U'] = 'u' | 0x80, ['V'] = 'v' | 0x80, ['W'] = 'w' | 0x80, ['X'] = 'x' | 0x80, ['Y'] = 'y' | 0x80,
    ['Z'] = 'z' | 0x80,
    ['a'] = 'a' | 0x80, ['b'] = 'b' | 0x80, ['c'] = 'c' | 0x80, ['d'] = 'd' | 0x80, ['e'] = 'e' | 0x80,
    ['f'] = 'f' | 0x80, ['g'] = 'g' | 0x80, ['h'] = 'h' | 0x80, ['i'] = 'i' | 0x80, ['j'] = 'j' | 0x80,
    ['k'] = 'k' | 0x80, ['l'] = 'l' | 0x80, ['m'] = 'm' | 0x80, ['n'] = 'n' | 0x80, ['o'] = 'o' | 0x80,
    ['p'] = 'p' | 0x80, ['q'] = 'q' | 0x80, ['r'] = 'r' | 0x80, ['s'] = 's' | 0x80, ['t'] = 't' | 0x80,
    ['u'] = 'u' | 0x80, ['v'] = 'v' | 0x80, ['w'] = 'w' | 0x80, ['x'] = 'x' | 0x80, ['y'] = 'y' | 0x80,
    ['z'] = 'z' | 0x80,
};

static const uint8_t SITE_CHAR_LUT[256] = {
    ['-'] = 1, ['.'] = 1, ['_'] = 1,
    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
    ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
    ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
    ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1,
    ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1,
    ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

void hw_byod_config_defaults(hw_byod_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	SET_LIT(cfg->hash_key, "linkroute:v1");
	SET_LIT(cfg->default_site, "fracital");
	SET_LIT(cfg->unavailable_site, "abstract");
	cfg->fresh_ttl_ms = HW_BYOD_FRESH_TTL_MS;
	cfg->stale_ttl_ms = HW_BYOD_STALE_TTL_MS;
	cfg->outage_backoff_ms = HW_BYOD_OUTAGE_MS;
	cfg->max_entries = HW_BYOD_DEFAULT_CAP;
	cfg->cname_auto_resolve = 1;
}

hw_byod_router *hw_byod_router_new(hw_redis *redis, const hw_byod_config *cfg) {
	hw_byod_router *r = calloc(1, sizeof(*r));
	if (!r) return NULL;
	r->redis = redis;
	if (cfg) {
		r->cfg = *cfg;
	} else {
		hw_byod_config_defaults(&r->cfg);
	}
	if (r->cfg.hash_key[0] == '\0') SET_LIT(r->cfg.hash_key, "linkroute:v1");
	if (r->cfg.default_site[0] == '\0') SET_LIT(r->cfg.default_site, "fracital");
	if (r->cfg.unavailable_site[0] == '\0') SET_LIT(r->cfg.unavailable_site, "abstract");
	if (r->cfg.fresh_ttl_ms == 0) r->cfg.fresh_ttl_ms = HW_BYOD_FRESH_TTL_MS;
	if (r->cfg.stale_ttl_ms == 0) r->cfg.stale_ttl_ms = HW_BYOD_STALE_TTL_MS;
	if (r->cfg.outage_backoff_ms == 0) r->cfg.outage_backoff_ms = HW_BYOD_OUTAGE_MS;
	if (r->cfg.max_entries == 0) r->cfg.max_entries = HW_BYOD_DEFAULT_CAP;
	pthread_mutex_init(&r->mu, NULL);
	return r;
}

static inline void lru_detach(hw_byod_router *r, byod_entry *e) {
	if (e->lru_prev) {
		e->lru_prev->lru_next = e->lru_next;
	} else {
		r->lru_head = e->lru_next;
	}

	if (e->lru_next) {
		e->lru_next->lru_prev = e->lru_prev;
	} else {
		r->lru_tail = e->lru_prev;
	}

	e->lru_prev = NULL;
	e->lru_next = NULL;
}

static inline void lru_push_front(hw_byod_router *r, byod_entry *e) {
	e->lru_prev = NULL;
	e->lru_next = r->lru_head;
	if (r->lru_head) {
		r->lru_head->lru_prev = e;
	} else {
		r->lru_tail = e;
	}
	r->lru_head = e;
}

static void hash_remove(hw_byod_router *r, byod_entry *e) {
	uint32_t b = e->hash & (BYOD_BUCKETS - 1);
	byod_entry **pp = &r->buckets[b];
	while (*pp) {
		if (*pp == e) {
			*pp = e->hash_next;
			e->hash_next = NULL;
			return;
		}
		pp = &(*pp)->hash_next;
	}
}

static inline byod_entry *cache_find_h(hw_byod_router *r, const char *host, size_t host_len, uint32_t hash) {
	uint32_t b = hash & (BYOD_BUCKETS - 1);
	for (byod_entry *e = r->buckets[b]; e; e = e->hash_next) {
		if (e->hash == hash && e->host_len == host_len && memcmp(e->host, host, host_len) == 0) return e;
	}
	return NULL;
}

static void cache_put(hw_byod_router *r, const char *host, size_t host_len, uint32_t hash, const char *site,
                      size_t site_len, uint64_t now_ms) {
	if (host_len >= HW_BYOD_HOST_MAX) host_len = HW_BYOD_HOST_MAX - 1;
	if (site_len >= HW_BYOD_SITE_MAX) site_len = HW_BYOD_SITE_MAX - 1;

	byod_entry *e = cache_find_h(r, host, host_len, hash);
	if (e) {
		memcpy(e->site, site, site_len);
		e->site[site_len] = '\0';
		e->site_len = (uint16_t)site_len;
		e->fresh_until_ms = now_ms + r->cfg.fresh_ttl_ms;
		e->stale_until_ms = now_ms + r->cfg.stale_ttl_ms;
		if (r->lru_head != e) {
			lru_detach(r, e);
			lru_push_front(r, e);
		}
		return;
	}

	if (r->count >= r->cfg.max_entries && r->lru_tail) {
		// Reuse evicted LRU node instead of free()+calloc().
		e = r->lru_tail;
		lru_detach(r, e);
		hash_remove(r, e);
		r->count--;
	} else {
		e = malloc(sizeof(*e));
		if (!e) return;
		e->lru_prev = NULL;
		e->lru_next = NULL;
	}

	e->hash = hash;
	e->host_len = (uint16_t)host_len;
	e->site_len = (uint16_t)site_len;
	memcpy(e->host, host, host_len);
	e->host[host_len] = '\0';
	memcpy(e->site, site, site_len);
	e->site[site_len] = '\0';
	e->fresh_until_ms = now_ms + r->cfg.fresh_ttl_ms;
	e->stale_until_ms = now_ms + r->cfg.stale_ttl_ms;

	uint32_t b = hash & (BYOD_BUCKETS - 1);
	e->hash_next = r->buckets[b];
	r->buckets[b] = e;
	lru_push_front(r, e);
	r->count++;
}

static void cache_clear_all(hw_byod_router *r) {
	byod_entry *e = r->lru_head;
	while (e) {
		byod_entry *next = e->lru_next;
		free(e);
		e = next;
	}
	memset(r->buckets, 0, sizeof(r->buckets));
	r->lru_head = NULL;
	r->lru_tail = NULL;
	r->count = 0;
}

void hw_byod_router_free(hw_byod_router *r) {
	if (!r) return;
	pthread_mutex_lock(&r->mu);
	cache_clear_all(r);
	pthread_mutex_unlock(&r->mu);
	pthread_mutex_destroy(&r->mu);
	free(r);
}

// Single-pass Host header normalization into a lowercase domain name with :port, trailing '.',
// and leading "www." stripped. Returns 1 if a valid multi-label DNS domain was produced.
static int normalize_host(const char *host_hdr, char out[HW_BYOD_HOST_MAX], size_t *out_len) {
	if (!host_hdr) return 0;
	while (*host_hdr == ' ' || *host_hdr == '\t') host_hdr++;
	if (*host_hdr == '\0' || *host_hdr == '[') return 0; // empty or bracketed IPv6 literal

	size_t len = strlen(host_hdr);
	while (len > 0 && (host_hdr[len - 1] == ' ' || host_hdr[len - 1] == '\t')) len--;
	while (len > 0 && host_hdr[len - 1] == '.') len--;

	// Strip :port if present, rejecting invalid port suffixes.
	const char *colon = memchr(host_hdr, ':', len);
	if (colon) {
		const char *port = colon + 1;
		size_t plen = len - (size_t)(port - host_hdr);
		if (plen == 0 || plen > 5) return 0;
		unsigned pval = 0;
		for (size_t i = 0; i < plen; i++) {
			unsigned d = (unsigned)(unsigned char)port[i] - '0';
			if (d > 9u) return 0;
			pval = pval * 10u + d;
		}
		if (pval == 0 || pval > 65535u) return 0;
		len = (size_t)(colon - host_hdr);
		while (len > 0 && host_hdr[len - 1] == '.') len--;
	}

	if (len == 0 || len >= HW_BYOD_HOST_MAX) return 0;

	// Strip leading "www." (case-insensitive) directly before single-pass copy+validate.
	if (len > 4 && (host_hdr[0] | 0x20) == 'w' && (host_hdr[1] | 0x20) == 'w' && (host_hdr[2] | 0x20) == 'w' &&
	    host_hdr[3] == '.') {
		host_hdr += 4;
		len -= 4;
	}

	if (len == 0 || host_hdr[0] == '.' || host_hdr[0] == '-' || host_hdr[len - 1] == '.' || host_hdr[len - 1] == '-') {
		return 0;
	}

	int has_dot = 0;
	int seen_alpha = 0;
	char prev = 0;
	for (size_t i = 0; i < len; i++) {
		uint8_t v = HOST_CHAR_LUT[(unsigned char)host_hdr[i]];
		if (!v) return 0;
		char c = (char)(v & 0x7fu);
		if (c == '.') {
			if (prev == '.') return 0;
			has_dot = 1;
		} else {
			seen_alpha |= (v >> 7);
		}
		prev = c;
		out[i] = c;
	}

	if (!has_dot || !seen_alpha) return 0;
	out[len] = '\0';
	*out_len = len;
	return 1;
}

static int is_valid_site(const char *s, size_t len) {
	if (!s || len == 0 || len >= HW_BYOD_SITE_MAX) return 0;
	if (s[0] == '.' || s[0] == '-') return 0;
	unsigned char prev = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!SITE_CHAR_LUT[c]) return 0;
		if (c == '.' && prev == '.') return 0;
		prev = c;
	}
	return 1;
}

static inline int copy_site(const char *site, char *out, size_t cap) {
	size_t n = strlen(site);
	if (n + 1 > cap) return -1;
	memcpy(out, site, n + 1);
	return 0;
}

static inline int copy_site_len(const char *site, size_t n, char *out, size_t cap) {
	if (n + 1 > cap) return -1;
	memcpy(out, site, n);
	out[n] = '\0';
	return 0;
}

void hw_byod_router_invalidate(hw_byod_router *r, const char *host) {
	if (!r) return;
	pthread_mutex_lock(&r->mu);
	if (!host || (host[0] == '*' && host[1] == '\0')) {
		cache_clear_all(r);
	} else {
		char norm[HW_BYOD_HOST_MAX];
		size_t klen = 0;
		const char *key;
		if (normalize_host(host, norm, &klen)) {
			key = norm;
		} else {
			key = host;
			klen = strlen(host);
		}
		uint32_t h = byod_hash_len(key, klen);
		byod_entry *e = cache_find_h(r, key, klen, h);
		if (e) {
			lru_detach(r, e);
			hash_remove(r, e);
			free(e);
			r->count--;
		}
	}
	pthread_mutex_unlock(&r->mu);
}

int hw_byod_resolve(hw_byod_router *r, const char *host_hdr, char *site_out, size_t cap) {
	if (!r || !site_out || cap == 0) return -1;

	char norm[HW_BYOD_HOST_MAX];
	size_t norm_len = 0;
	if (!normalize_host(host_hdr, norm, &norm_len)) return copy_site(r->cfg.default_site, site_out, cap);

	uint32_t hash = byod_hash_len(norm, norm_len);
	uint64_t now = hw_now_ms();
	int has_stale = 0;
	size_t stale_len = 0;
	char stale_site[HW_BYOD_SITE_MAX];

	pthread_mutex_lock(&r->mu);
	byod_entry *e = cache_find_h(r, norm, norm_len, hash);
	if (e) {
		if (now < e->fresh_until_ms) {
			size_t slen = e->site_len;
			int rc = copy_site_len(e->site, slen, site_out, cap);
			if (r->lru_head != e) {
				lru_detach(r, e);
				lru_push_front(r, e);
			}
			pthread_mutex_unlock(&r->mu);
			return rc;
		}
		if (now < e->stale_until_ms) {
			has_stale = 1;
			stale_len = e->site_len;
			memcpy(stale_site, e->site, stale_len + 1);
		}
	}

	if (!r->redis || now < r->outage_until_ms) {
		pthread_mutex_unlock(&r->mu);
		return has_stale ? copy_site_len(stale_site, stale_len, site_out, cap)
		                 : copy_site(r->cfg.unavailable_site, site_out, cap);
	}
	pthread_mutex_unlock(&r->mu);

	// Single-pass extraction of up to HW_BYOD_MAX_CANDS rightmost suffix candidates (no bare TLD).
	const char *ring[HW_BYOD_MAX_CANDS];
	int total = 0;
	const char *cur = norm;
	for (;;) {
		const char *dot = memchr(cur, '.', norm_len - (size_t)(cur - norm));
		if (!dot) break;
		ring[total % HW_BYOD_MAX_CANDS] = cur;
		total++;
		cur = dot + 1;
	}
	if (total == 0) return copy_site(r->cfg.default_site, site_out, cap);

	int ncands = total < HW_BYOD_MAX_CANDS ? total : HW_BYOD_MAX_CANDS;
	int start = total > HW_BYOD_MAX_CANDS ? (total % HW_BYOD_MAX_CANDS) : 0;

	// HMGET <hash_key> __ready <cand_0> ... <cand_{n-1}>
	const char *argv[3 + HW_BYOD_MAX_CANDS];
	argv[0] = "HMGET";
	argv[1] = r->cfg.hash_key;
	argv[2] = "__ready";
	for (int i = 0; i < ncands; i++) argv[3 + i] = ring[(start + i) % HW_BYOD_MAX_CANDS];

	hw_resp_value resp;
	memset(&resp, 0, sizeof(resp));
	int rc = hw_redis_cmd(r->redis, 3 + ncands, argv, NULL, &resp);
	if (rc != 0 || resp.type != HW_RESP_ARRAY || resp.count != 1u + (size_t)ncands) {
		hw_resp_value_free(&resp);
		pthread_mutex_lock(&r->mu);
		r->outage_until_ms = hw_now_ms() + r->cfg.outage_backoff_ms;
		pthread_mutex_unlock(&r->mu);
		return has_stale ? copy_site_len(stale_site, stale_len, site_out, cap)
		                 : copy_site(r->cfg.unavailable_site, site_out, cap);
	}

	// Check __ready sentinel.
	const hw_resp_value *ready = &resp.elems[0];
	if (ready->type != HW_RESP_BULK_STRING || !ready->str || ready->len == 0) {
		hw_resp_value_free(&resp);
		return has_stale ? copy_site_len(stale_site, stale_len, site_out, cap)
		                 : copy_site(r->cfg.unavailable_site, site_out, cap);
	}

	char resolved[HW_BYOD_SITE_MAX];
	size_t resolved_len = 0;
	int found = 0;
	for (int i = 0; i < ncands; i++) {
		const hw_resp_value *v = &resp.elems[1 + i];
		if (v->type == HW_RESP_BULK_STRING && v->str && is_valid_site(v->str, v->len)) {
			memcpy(resolved, v->str, v->len);
			resolved[v->len] = '\0';
			resolved_len = v->len;
			found = 1;
			break;
		}
	}
	hw_resp_value_free(&resp);

	if (!found && r->cfg.cname_auto_resolve) {
		if (hw_byod_resolve_cname(norm, resolved, sizeof(resolved)) == 1) {
			resolved_len = strlen(resolved);
			found = 1;
		}
	}
	if (!found) {
		resolved_len = strlen(r->cfg.default_site);
		if (resolved_len >= sizeof(resolved)) resolved_len = sizeof(resolved) - 1;
		memcpy(resolved, r->cfg.default_site, resolved_len);
		resolved[resolved_len] = '\0';
	}

	pthread_mutex_lock(&r->mu);
	cache_put(r, norm, norm_len, hash, resolved, resolved_len, hw_now_ms());
	pthread_mutex_unlock(&r->mu);

	return copy_site_len(resolved, resolved_len, site_out, cap);
}

int hw_byod_match_cname_target(const char *cname, char *site_out, size_t cap) {
	if (!cname || !cname[0] || !site_out || cap == 0) return 0;
	char norm[HW_BYOD_HOST_MAX];
	size_t len = 0;
	if (!normalize_host(cname, norm, &len)) return 0;

	const char *p = norm;
	if (len > 5 && memcmp(p, "byod.", 5) == 0) {
		p += 5;
		len -= 5;
	}

	const char *site = NULL;
	size_t slen = 0;
	switch (len) {
	case 9:
		if (memcmp(p, "fracit.al", 9) == 0) {
			site = "fracital";
			slen = 8;
		}
		break;
	case 11:
		if (memcmp(p, "splash.best", 11) == 0) {
			site = "splash";
			slen = 6;
		}
		break;
	case 13:
		if (memcmp(p, "achromaon.top", 13) == 0) {
			site = "achroma";
			slen = 7;
		}
		break;
	case 14:
		if (memcmp(p, "holyunb.locker", 14) == 0) {
			site = "holy";
			slen = 4;
		}
		break;
	case 15:
		if (memcmp(p, "stomp.fracit.al", 15) == 0) {
			site = "stomp";
			slen = 5;
		}
		break;
	case 20:
		if (memcmp(p, "powermouse.fracit.al", 20) == 0) {
			site = "stomp";
			slen = 5;
		}
		break;
	case 22:
		if (memcmp(p, "abstracteducation.loan", 22) == 0) {
			site = "abstract";
			slen = 8;
		}
		break;
	default:
		break;
	}
	if (!site) return 0;
	return copy_site_len(site, slen, site_out, cap) == 0 ? 1 : 0;
}

#ifndef _WIN32
// Decode a compressed RFC 1035 DNS name at `pos` into `out[0..out_cap)`.
// Returns the offset immediately after the encoded name in the packet, or -1 on malformed input.
static int dns_read_name(const uint8_t *pkt, size_t pkt_len, size_t pos, char *out, size_t out_cap) {
	size_t cur = pos;
	size_t end_pos = 0;
	int jumped = 0;
	int jumps = 0;
	size_t olen = 0;

	while (cur < pkt_len) {
		uint8_t len = pkt[cur];
		if (len == 0) {
			if (!jumped) end_pos = cur + 1;
			break;
		}
		if ((len & 0xC0u) == 0xC0u) {
			if (cur + 1 >= pkt_len) return -1;
			if (++jumps > 16) return -1;
			if (!jumped) end_pos = cur + 2;
			jumped = 1;
			cur = ((size_t)(len & 0x3Fu) << 8) | pkt[cur + 1];
			continue;
		}
		if ((len & 0xC0u) != 0) return -1;
		cur++;
		if (cur + len > pkt_len) return -1;
		if (olen > 0) {
			if (olen + 1 >= out_cap) return -1;
			out[olen++] = '.';
		}
		if (olen + len >= out_cap) return -1;
		for (uint8_t i = 0; i < len; i++) {
			out[olen++] = (char)tolower(pkt[cur + i]);
		}
		cur += len;
	}
	if (end_pos == 0 || olen >= out_cap) return -1;
	out[olen] = '\0';
	return (int)end_pos;
}

// Single-hop UDP DNS CNAME lookup against `resolver_ip:53`. Returns 1 if a CNAME RR was found.
static int dns_query_cname_once(const char *resolver_ip, const char *qname, char *cname_out, size_t cap) {
	uint8_t req[512];
	memset(req, 0, 12);
	uint16_t txid = 0;
	if (hw_sys_random(&txid, sizeof(txid)) != 0) return 0;
	req[0] = (uint8_t)(txid >> 8);
	req[1] = (uint8_t)(txid & 0xFFu);
	req[2] = 0x01; // RD=1
	req[5] = 0x01; // QDCOUNT=1

	size_t off = 12;
	const char *p = qname;
	while (*p) {
		const char *dot = strchr(p, '.');
		size_t llen = dot ? (size_t)(dot - p) : strlen(p);
		if (llen == 0 || llen > 63 || off + 1 + llen + 5 >= sizeof(req)) return 0;
		req[off++] = (uint8_t)llen;
		memcpy(req + off, p, llen);
		off += llen;
		p = dot ? dot + 1 : p + llen;
	}
	req[off++] = 0x00;
	req[off++] = 0x00;
	req[off++] = 0x05; // QTYPE = CNAME (5)
	req[off++] = 0x00;
	req[off++] = 0x01; // QCLASS = IN (1)

	int fd = hw_sys_socket(AF_INET, SOCK_DGRAM, 0, 0);
	if (fd < 0) return 0;

	struct sockaddr_in dst;
	memset(&dst, 0, sizeof(dst));
	dst.sin_family = AF_INET;
	dst.sin_port = htons(53);
	if (inet_pton(AF_INET, resolver_ip, &dst.sin_addr) != 1) {
		close(fd);
		return 0;
	}

	if (connect(fd, (struct sockaddr *)&dst, sizeof(dst)) != 0) {
		close(fd);
		return 0;
	}

	ssize_t sent = send(fd, req, off, 0);
	if (sent != (ssize_t)off) {
		close(fd);
		return 0;
	}

	struct pollfd pfd;
	pfd.fd = fd;
	pfd.events = POLLIN;
	pfd.revents = 0;
	if (poll(&pfd, 1, 1200) <= 0 || !(pfd.revents & POLLIN)) {
		close(fd);
		return 0;
	}

	uint8_t resp[1500];
	ssize_t rlen = recv(fd, resp, sizeof(resp), 0);
	close(fd);
	if (rlen < 12) return 0;
	if (resp[0] != req[0] || resp[1] != req[1]) return 0;
	if ((resp[2] & 0x80u) == 0) return 0; // QR must be 1 (response)
	if ((resp[3] & 0x0Fu) != 0) return 0; // RCODE != NOERROR

	uint16_t qdcount = (uint16_t)((resp[4] << 8) | resp[5]);
	uint16_t ancount = (uint16_t)((resp[6] << 8) | resp[7]);
	size_t pos = 12;
	char tmp[HW_BYOD_HOST_MAX];

	for (uint16_t i = 0; i < qdcount; i++) {
		int next = dns_read_name(resp, (size_t)rlen, pos, tmp, sizeof(tmp));
		if (next < 0 || (size_t)next + 4 > (size_t)rlen) return 0;
		pos = (size_t)next + 4;
	}
	for (uint16_t i = 0; i < ancount; i++) {
		int next = dns_read_name(resp, (size_t)rlen, pos, tmp, sizeof(tmp));
		if (next < 0 || (size_t)next + 10 > (size_t)rlen) return 0;
		pos = (size_t)next;
		uint16_t rtype = (uint16_t)((resp[pos] << 8) | resp[pos + 1]);
		uint16_t rdlen = (uint16_t)((resp[pos + 8] << 8) | resp[pos + 9]);
		pos += 10;
		if (pos + rdlen > (size_t)rlen) return 0;
		if (rtype == 5) { // CNAME
			if (dns_read_name(resp, (size_t)rlen, pos, cname_out, cap) > 0 && cname_out[0] != '\0') {
				return 1;
			}
		}
		pos += rdlen;
	}
	return 0;
}
#endif

int hw_byod_resolve_cname(const char *host, char *site_out, size_t cap) {
	if (!host || !host[0] || !site_out || cap == 0) return 0;
	char cur[HW_BYOD_HOST_MAX];
	size_t cur_len = 0;
	if (!normalize_host(host, cur, &cur_len)) return 0;
	if (!memchr(cur, '.', cur_len)) return 0;

	// Fast path: host itself is already one of our BYOD targets.
	if (hw_byod_match_cname_target(cur, site_out, cap)) return 1;

#ifndef _WIN32
	static const char *const resolvers[] = {"1.1.1.1", "8.8.8.8"};
	for (int hop = 0; hop < 4; hop++) {
		char next_cname[HW_BYOD_HOST_MAX];
		int got = 0;
		for (size_t ri = 0; ri < 2; ri++) {
			if (dns_query_cname_once(resolvers[ri], cur, next_cname, sizeof(next_cname))) {
				got = 1;
				break;
			}
		}
		if (!got) break;
		if (hw_byod_match_cname_target(next_cname, site_out, cap)) return 1;
		size_t nlen = strlen(next_cname);
		if (nlen == cur_len && memcmp(cur, next_cname, cur_len) == 0) break;
		memcpy(cur, next_cname, nlen + 1);
		cur_len = nlen;
	}
#endif
	return 0;
}

// ---- Workbox-inspired Service Worker Toolkit -------------------------------------------------

static inline int append_lit(hw_buf *out, const char *s, size_t n) {
	return hw_buf_append(out, s, n);
}

#define APPEND_LIT(out, s) append_lit((out), (s), sizeof(s) - 1)

static const uint8_t JS_ESC_LUT[256] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, // 0x00..0x0f
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, // 0x10..0x1f
    ['"'] = 1, ['<'] = 1, ['\\'] = 1,
    [0x7f] = 1,
    [0x80] = 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
};

static int append_js_string_body(hw_buf *out, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	const unsigned char *p = (const unsigned char *)s;
	const unsigned char *run = p;
	while (*p) {
		unsigned char c = *p;
		if (!JS_ESC_LUT[c]) {
			p++;
			continue;
		}
		if (p > run && hw_buf_append(out, run, (size_t)(p - run)) != 0) return -1;
		if (c == '\\') {
			if (APPEND_LIT(out, "\\\\") != 0) return -1;
		} else if (c == '"') {
			if (APPEND_LIT(out, "\\\"") != 0) return -1;
		} else if (c == '\n') {
			if (APPEND_LIT(out, "\\n") != 0) return -1;
		} else if (c == '\r') {
			if (APPEND_LIT(out, "\\r") != 0) return -1;
		} else if (c == '<') {
			if (APPEND_LIT(out, "\\u003c") != 0) return -1;
		} else {
			char esc[6] = {'\\', 'u', '0', '0', HEX[c >> 4], HEX[c & 0x0fu]};
			if (hw_buf_append(out, esc, sizeof(esc)) != 0) return -1;
		}
		p++;
		run = p;
	}
	if (p > run && hw_buf_append(out, run, (size_t)(p - run)) != 0) return -1;
	return 0;
}

static inline int append_js_string(hw_buf *out, const char *s) {
	if (hw_buf_append_u8(out, '"') != 0) return -1;
	if (append_js_string_body(out, s) != 0) return -1;
	return hw_buf_append_u8(out, '"');
}

int hw_sw_generate(const hw_sw_config *cfg, hw_buf *out) {
	if (!cfg || !out || !cfg->build_id || !cfg->build_id[0]) return -1;
	if (cfg->precache_count > 0 && !cfg->precache) return -1;

	static const char sw_body[] =
	    ";\n"
	    "const IMMUTABLE_PREFIXES=[\"/_astro/\",\"/assets/\",\"/vendor/\"];\n"
	    "const isImmutable=(p)=>IMMUTABLE_PREFIXES.some((x)=>p.startsWith(x));\n"
	    "self.addEventListener(\"install\",(e)=>{\n"
	    "  e.waitUntil(\n"
	    "    caches.open(CACHE_NAME)\n"
	    "      .then((c)=>PRECACHE_URLS.length?c.addAll(PRECACHE_URLS):undefined)\n"
	    "      .then(()=>self.skipWaiting())\n"
	    "  );\n"
	    "});\n"
	    "self.addEventListener(\"activate\",(e)=>{\n"
	    "  e.waitUntil(\n"
	    "    caches.keys()\n"
	    "      .then((ks)=>Promise.all(ks.filter((k)=>k.startsWith(CACHE_PREFIX)&&k!==CACHE_NAME).map((k)=>caches.delete(k))))\n"
	    "      .then(()=>self.clients.claim())\n"
	    "  );\n"
	    "});\n"
	    "self.addEventListener(\"fetch\",(e)=>{\n"
	    "  const req=e.request;\n"
	    "  if(req.method!==\"GET\")return;\n"
	    "  const url=new URL(req.url);\n"
	    "  if(url.origin!==self.location.origin)return;\n"
	    "  if(req.mode===\"navigate\"){\n"
	    "    e.respondWith(\n"
	    "      fetch(req).then((res)=>{\n"
	    "        if(res&&res.status===200){\n"
	    "          const cp=res.clone();\n"
	    "          caches.open(CACHE_NAME).then((c)=>c.put(req,cp));\n"
	    "        }\n"
	    "        return res;\n"
	    "      }).catch(()=>caches.match(req).then((m)=>m||(OFFLINE_FALLBACK?caches.match(OFFLINE_FALLBACK):Response.error())))\n"
	    "    );\n"
	    "    return;\n"
	    "  }\n"
	    "  if(isImmutable(url.pathname)){\n"
	    "    e.respondWith(\n"
	    "      caches.open(CACHE_NAME).then((c)=>c.match(req).then((m)=>{\n"
	    "        if(m)return m;\n"
	    "        return fetch(req).then((res)=>{\n"
	    "          if(res&&res.status===200)c.put(req,res.clone());\n"
	    "          return res;\n"
	    "        });\n"
	    "      }))\n"
	    "    );\n"
	    "  }\n"
	    "});\n";

	const char *prefix = (cfg->cache_prefix && cfg->cache_prefix[0]) ? cfg->cache_prefix : "app-precache-";
	if (hw_buf_reserve(out, sizeof(sw_body) + 256 + cfg->precache_count * 48) != 0) return -1;

	if (APPEND_LIT(out, "const CACHE_PREFIX=") != 0) return -1;
	if (append_js_string(out, prefix) != 0) return -1;
	if (APPEND_LIT(out, ";\nconst CACHE_NAME=\"") != 0) return -1;
	// Stream prefix + build_id directly into out with zero heap temp buffer.
	if (append_js_string_body(out, prefix) != 0 || append_js_string_body(out, cfg->build_id) != 0 ||
	    hw_buf_append_u8(out, '"') != 0) {
		return -1;
	}
	if (APPEND_LIT(out, ";\nconst PRECACHE_URLS=[") != 0) return -1;

	for (size_t i = 0; i < cfg->precache_count; i++) {
		if (!cfg->precache[i]) return -1;
		if (i > 0 && hw_buf_append_u8(out, ',') != 0) return -1;
		if (append_js_string(out, cfg->precache[i]) != 0) return -1;
	}

	if (APPEND_LIT(out, "];\nconst OFFLINE_FALLBACK=") != 0) return -1;
	if (cfg->offline_fallback && cfg->offline_fallback[0]) {
		if (append_js_string(out, cfg->offline_fallback) != 0) return -1;
	} else {
		if (APPEND_LIT(out, "null") != 0) return -1;
	}

	return APPEND_LIT(out, sw_body);
}
