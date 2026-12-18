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
	char host[HW_BYOD_HOST_MAX];
	char site[HW_BYOD_SITE_MAX];
	uint64_t fresh_until_ms;
	uint64_t stale_until_ms;
	struct byod_entry *hash_next;
	struct byod_entry *lru_prev;
	struct byod_entry *lru_next;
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

static uint32_t byod_hash(const char *s) {
	return (uint32_t)hw_hash_bytes(s, strlen(s));
}

void hw_byod_config_defaults(hw_byod_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	snprintf(cfg->hash_key, sizeof(cfg->hash_key), "%s", "linkroute:v1");
	snprintf(cfg->default_site, sizeof(cfg->default_site), "%s", "fracital");
	snprintf(cfg->unavailable_site, sizeof(cfg->unavailable_site), "%s", "abstract");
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
	if (r->cfg.hash_key[0] == '\0') snprintf(r->cfg.hash_key, sizeof(r->cfg.hash_key), "%s", "linkroute:v1");
	if (r->cfg.default_site[0] == '\0') snprintf(r->cfg.default_site, sizeof(r->cfg.default_site), "%s", "fracital");
	if (r->cfg.unavailable_site[0] == '\0') {
		snprintf(r->cfg.unavailable_site, sizeof(r->cfg.unavailable_site), "%s", "abstract");
	}
	if (r->cfg.fresh_ttl_ms == 0) r->cfg.fresh_ttl_ms = HW_BYOD_FRESH_TTL_MS;
	if (r->cfg.stale_ttl_ms == 0) r->cfg.stale_ttl_ms = HW_BYOD_STALE_TTL_MS;
	if (r->cfg.outage_backoff_ms == 0) r->cfg.outage_backoff_ms = HW_BYOD_OUTAGE_MS;
	if (r->cfg.max_entries == 0) r->cfg.max_entries = HW_BYOD_DEFAULT_CAP;
	pthread_mutex_init(&r->mu, NULL);
	return r;
}

static void lru_detach(hw_byod_router *r, byod_entry *e) {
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

static void lru_push_front(hw_byod_router *r, byod_entry *e) {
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
	uint32_t b = byod_hash(e->host) & (BYOD_BUCKETS - 1);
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

static byod_entry *cache_find(hw_byod_router *r, const char *host) {
	uint32_t b = byod_hash(host) & (BYOD_BUCKETS - 1);
	for (byod_entry *e = r->buckets[b]; e; e = e->hash_next) {
		if (strcmp(e->host, host) == 0) return e;
	}
	return NULL;
}

static void cache_put(hw_byod_router *r, const char *host, const char *site, uint64_t now_ms) {
	byod_entry *e = cache_find(r, host);
	if (e) {
		snprintf(e->site, sizeof(e->site), "%s", site);
		e->fresh_until_ms = now_ms + r->cfg.fresh_ttl_ms;
		e->stale_until_ms = now_ms + r->cfg.stale_ttl_ms;
		lru_detach(r, e);
		lru_push_front(r, e);
		return;
	}

	if (r->count >= r->cfg.max_entries && r->lru_tail) {
		byod_entry *victim = r->lru_tail;
		lru_detach(r, victim);
		hash_remove(r, victim);
		free(victim);
		r->count--;
	}

	e = calloc(1, sizeof(*e));
	if (!e) return;
	snprintf(e->host, sizeof(e->host), "%s", host);
	snprintf(e->site, sizeof(e->site), "%s", site);
	e->fresh_until_ms = now_ms + r->cfg.fresh_ttl_ms;
	e->stale_until_ms = now_ms + r->cfg.stale_ttl_ms;

	uint32_t b = byod_hash(e->host) & (BYOD_BUCKETS - 1);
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

// Normalize a Host header into a lowercase domain name with :port, trailing '.', and leading "www."
// stripped. Returns 1 if a valid multi-label DNS domain was produced, 0 otherwise.
static int normalize_host(const char *host_hdr, char out[HW_BYOD_HOST_MAX]) {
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
			if (port[i] < '0' || port[i] > '9') return 0;
			pval = pval * 10u + (unsigned)(port[i] - '0');
		}
		if (pval == 0 || pval > 65535u) return 0;
		len = (size_t)(colon - host_hdr);
	}

	// Strip trailing dots.
	while (len > 0 && host_hdr[len - 1] == '.') len--;

	if (len == 0 || len >= HW_BYOD_HOST_MAX) return 0;

	char buf[HW_BYOD_HOST_MAX];
	for (size_t i = 0; i < len; i++) buf[i] = (char)tolower((unsigned char)host_hdr[i]);
	buf[len] = '\0';

	// Strip leading "www." if present.
	const char *p = buf;
	if (len > 4 && memcmp(p, "www.", 4) == 0) {
		p += 4;
		len -= 4;
	}

	if (len == 0 || p[0] == '.' || p[0] == '-' || p[len - 1] == '.' || p[len - 1] == '-') return 0;

	int has_dot = 0;
	int all_digits_and_dots = 1;
	for (size_t i = 0; i < len; i++) {
		char c = p[i];
		if (c == '.') {
			has_dot = 1;
			if (i + 1 < len && p[i + 1] == '.') return 0;
		} else if ((c >= 'a' && c <= 'z') || c == '-') {
			all_digits_and_dots = 0;
		} else if (c >= '0' && c <= '9') {
			// valid DNS label char
		} else {
			return 0;
		}
	}

	if (!has_dot || all_digits_and_dots) return 0;
	memcpy(out, p, len + 1);
	return 1;
}

static int is_valid_site(const char *s, size_t len) {
	if (!s || len == 0 || len >= HW_BYOD_SITE_MAX) return 0;
	if (s[0] == '.' || s[0] == '-') return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		      c == '.')) {
			return 0;
		}
		if (c == '.' && i + 1 < len && s[i + 1] == '.') return 0;
	}
	return 1;
}

static int copy_site(const char *site, char *out, size_t cap) {
	size_t n = strlen(site);
	if (n + 1 > cap) return -1;
	memcpy(out, site, n + 1);
	return 0;
}

void hw_byod_router_invalidate(hw_byod_router *r, const char *host) {
	if (!r) return;
	pthread_mutex_lock(&r->mu);
	if (!host || strcmp(host, "*") == 0) {
		cache_clear_all(r);
	} else {
		char norm[HW_BYOD_HOST_MAX];
		const char *key = normalize_host(host, norm) ? norm : host;
		byod_entry *e = cache_find(r, key);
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
	if (!normalize_host(host_hdr, norm)) return copy_site(r->cfg.default_site, site_out, cap);

	// Generate up to HW_BYOD_MAX_CANDS rightmost suffix candidates, never including a bare TLD.
	int total_cands = 0;
	for (const char *p = norm; p && *p;) {
		const char *dot = strchr(p, '.');
		if (!dot) break;
		total_cands++;
		p = dot + 1;
	}
	const char *cands[HW_BYOD_MAX_CANDS];
	int ncands = 0;
	const char *cur = norm;
	int skip = total_cands > HW_BYOD_MAX_CANDS ? (total_cands - HW_BYOD_MAX_CANDS) : 0;
	while (skip > 0 && cur) {
		const char *dot = strchr(cur, '.');
		if (!dot) break;
		cur = dot + 1;
		skip--;
	}
	while (cur && *cur && ncands < HW_BYOD_MAX_CANDS) {
		const char *dot = strchr(cur, '.');
		if (!dot) break; // stop before bare TLD
		cands[ncands++] = cur;
		cur = dot + 1;
	}
	if (ncands == 0) return copy_site(r->cfg.default_site, site_out, cap);

	uint64_t now = hw_now_ms();
	int has_stale = 0;
	char stale_site[HW_BYOD_SITE_MAX];

	pthread_mutex_lock(&r->mu);
	byod_entry *e = cache_find(r, norm);
	if (e) {
		if (now < e->fresh_until_ms) {
			char hit[HW_BYOD_SITE_MAX];
			snprintf(hit, sizeof(hit), "%s", e->site);
			lru_detach(r, e);
			lru_push_front(r, e);
			pthread_mutex_unlock(&r->mu);
			return copy_site(hit, site_out, cap);
		}
		if (now < e->stale_until_ms) {
			has_stale = 1;
			snprintf(stale_site, sizeof(stale_site), "%s", e->site);
		}
	}

	if (!r->redis || now < r->outage_until_ms) {
		pthread_mutex_unlock(&r->mu);
		return copy_site(has_stale ? stale_site : r->cfg.unavailable_site, site_out, cap);
	}
	pthread_mutex_unlock(&r->mu);

	// HMGET <hash_key> __ready <cand_0> ... <cand_{n-1}>
	const char *argv[3 + HW_BYOD_MAX_CANDS];
	argv[0] = "HMGET";
	argv[1] = r->cfg.hash_key;
	argv[2] = "__ready";
	for (int i = 0; i < ncands; i++) argv[3 + i] = cands[i];

	hw_resp_value resp;
	memset(&resp, 0, sizeof(resp));
	int rc = hw_redis_cmd(r->redis, 3 + ncands, argv, NULL, &resp);
	if (rc != 0 || resp.type != HW_RESP_ARRAY || resp.count != 1u + (size_t)ncands) {
		hw_resp_value_free(&resp);
		pthread_mutex_lock(&r->mu);
		r->outage_until_ms = hw_now_ms() + r->cfg.outage_backoff_ms;
		pthread_mutex_unlock(&r->mu);
		return copy_site(has_stale ? stale_site : r->cfg.unavailable_site, site_out, cap);
	}

	// Check __ready sentinel.
	const hw_resp_value *ready = &resp.elems[0];
	if (ready->type != HW_RESP_BULK_STRING || !ready->str || ready->len == 0) {
		hw_resp_value_free(&resp);
		return copy_site(has_stale ? stale_site : r->cfg.unavailable_site, site_out, cap);
	}

	char resolved[HW_BYOD_SITE_MAX];
	int found = 0;
	for (int i = 0; i < ncands; i++) {
		const hw_resp_value *v = &resp.elems[1 + i];
		if (v->type == HW_RESP_BULK_STRING && v->str && is_valid_site(v->str, v->len)) {
			memcpy(resolved, v->str, v->len);
			resolved[v->len] = '\0';
			found = 1;
			break;
		}
	}
	hw_resp_value_free(&resp);

	if (!found && r->cfg.cname_auto_resolve) {
		if (hw_byod_resolve_cname(norm, resolved, sizeof(resolved)) == 1) found = 1;
	}
	if (!found) snprintf(resolved, sizeof(resolved), "%s", r->cfg.default_site);

	pthread_mutex_lock(&r->mu);
	cache_put(r, norm, resolved, hw_now_ms());
	pthread_mutex_unlock(&r->mu);

	return copy_site(resolved, site_out, cap);
}

int hw_byod_match_cname_target(const char *cname, char *site_out, size_t cap) {
	if (!cname || !cname[0] || !site_out || cap == 0) return 0;
	char norm[HW_BYOD_HOST_MAX];
	if (!normalize_host(cname, norm)) return 0;

	const char *site = NULL;
	if (strcmp(norm, "byod.fracit.al") == 0 || strcmp(norm, "fracit.al") == 0) {
		site = "fracital";
	} else if (strcmp(norm, "byod.abstracteducation.loan") == 0 || strcmp(norm, "abstracteducation.loan") == 0) {
		site = "abstract";
	} else if (strcmp(norm, "byod.splash.best") == 0 || strcmp(norm, "splash.best") == 0) {
		site = "splash";
	} else if (strcmp(norm, "byod.achromaon.top") == 0 || strcmp(norm, "achromaon.top") == 0) {
		site = "achroma";
	} else if (strcmp(norm, "byod.holyunb.locker") == 0 || strcmp(norm, "holyunb.locker") == 0) {
		site = "holy";
	} else if (strcmp(norm, "byod.stomp.fracit.al") == 0 || strcmp(norm, "stomp.fracit.al") == 0 ||
	           strcmp(norm, "byod.powermouse.fracit.al") == 0 || strcmp(norm, "powermouse.fracit.al") == 0) {
		site = "stomp";
	}
	if (!site) return 0;
	return copy_site(site, site_out, cap) == 0 ? 1 : 0;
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

	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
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
	if (!normalize_host(host, cur)) return 0;
	if (!strchr(cur, '.')) return 0;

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
		if (strcmp(cur, next_cname) == 0) break;
		snprintf(cur, sizeof(cur), "%s", next_cname);
	}
#endif
	return 0;
}

// ---- Workbox-inspired Service Worker Toolkit -------------------------------------------------

static int append_str(hw_buf *out, const char *s) {
	return hw_buf_append(out, s, strlen(s));
}

static int append_js_string(hw_buf *out, const char *s) {
	if (hw_buf_append_u8(out, '"') != 0) return -1;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned char c = *p;
		if (c == '\\') {
			if (hw_buf_append(out, "\\\\", 2) != 0) return -1;
		} else if (c == '"') {
			if (hw_buf_append(out, "\\\"", 2) != 0) return -1;
		} else if (c == '\n') {
			if (hw_buf_append(out, "\\n", 2) != 0) return -1;
		} else if (c == '\r') {
			if (hw_buf_append(out, "\\r", 2) != 0) return -1;
		} else if (c == '<') {
			if (hw_buf_append(out, "\\u003c", 6) != 0) return -1;
		} else if (c < 0x20 || c >= 0x7f) {
			char esc[8];
			int n = snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
			if (n <= 0 || hw_buf_append(out, esc, (size_t)n) != 0) return -1;
		} else {
			if (hw_buf_append_u8(out, c) != 0) return -1;
		}
	}
	return hw_buf_append_u8(out, '"');
}

int hw_sw_generate(const hw_sw_config *cfg, hw_buf *out) {
	if (!cfg || !out || !cfg->build_id || !cfg->build_id[0]) return -1;
	if (cfg->precache_count > 0 && !cfg->precache) return -1;

	const char *prefix = (cfg->cache_prefix && cfg->cache_prefix[0]) ? cfg->cache_prefix : "app-precache-";

	if (append_str(out, "const CACHE_PREFIX=") != 0) return -1;
	if (append_js_string(out, prefix) != 0) return -1;
	if (append_str(out, ";\nconst CACHE_NAME=") != 0) return -1;
	// Emit prefix + build_id as one literal string so the full versioned name appears verbatim.
	hw_buf tmp_name;
	hw_buf_init(&tmp_name);
	if (append_str(&tmp_name, prefix) != 0 || append_str(&tmp_name, cfg->build_id) != 0 ||
	    hw_buf_append_u8(&tmp_name, '\0') != 0) {
		hw_buf_free(&tmp_name);
		return -1;
	}
	int name_rc = append_js_string(out, (const char *)tmp_name.data);
	hw_buf_free(&tmp_name);
	if (name_rc != 0) return -1;
	if (append_str(out, ";\nconst PRECACHE_URLS=[") != 0) return -1;

	for (size_t i = 0; i < cfg->precache_count; i++) {
		if (!cfg->precache[i]) return -1;
		if (i > 0 && hw_buf_append_u8(out, ',') != 0) return -1;
		if (append_js_string(out, cfg->precache[i]) != 0) return -1;
	}

	if (append_str(out, "];\nconst OFFLINE_FALLBACK=") != 0) return -1;
	if (cfg->offline_fallback && cfg->offline_fallback[0]) {
		if (append_js_string(out, cfg->offline_fallback) != 0) return -1;
	} else {
		if (append_str(out, "null") != 0) return -1;
	}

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

	return append_str(out, sw_body);
}
