/*
 * holywisp/filter.h implementation.
 */
#include "holywisp/filter.h"

#include "holywisp/net.h"

#include <stdlib.h>
#include <string.h>

#include <arpa/inet.h>
#include <netinet/in.h>

// ---------------------------------------------------------------------------------- ASCII helpers

static inline int ascii_isspace(unsigned char c) {
	return c == ' ' || (unsigned char)(c - '\t') < 5u;
}

static inline unsigned char ascii_tolower(unsigned char c) {
	return (unsigned char)((unsigned)(c - 'A') < 26u ? (c | 0x20u) : c);
}

static inline uint32_t load_be32(const uint8_t *p) {
	uint32_t v;
	memcpy(&v, p, 4);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	return __builtin_bswap32(v);
#else
	return v;
#endif
}

static inline uint64_t load_be64(const uint8_t *p) {
	uint64_t v;
	memcpy(&v, p, 8);
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	return __builtin_bswap64(v);
#else
	return v;
#endif
}

// ---------------------------------------------------------------------------------- hostnames

#define MAX_FAST_DOTS 16

static int host_trim_lower(char *dst, size_t cap, const char *src, size_t src_len, size_t *out_len) {
	while (src_len > 0 && ascii_isspace((unsigned char)src[0])) {
		src++;
		src_len--;
	}
	while (src_len > 0 && (ascii_isspace((unsigned char)src[src_len - 1]) || src[src_len - 1] == '.')) src_len--;
	int fits = src_len < cap;
	size_t n = fits ? src_len : cap - 1;
	for (size_t i = 0; i < n; i++) dst[i] = (char)ascii_tolower((unsigned char)src[i]);
	dst[n] = '\0';
	*out_len = n;
	return fits ? 0 : -1;
}

// Trim, lowercase, and record interior dot positions in one pass so hostlist matching does not
// call strlen() or rescan the normalized host for label boundaries.
static int host_norm_with_dots(char dst[HW_FILTER_HOST_LEN], const char *src, size_t src_len, size_t *out_len,
                               uint8_t dots[MAX_FAST_DOTS], int *out_ndots) {
	while (src_len > 0 && ascii_isspace((unsigned char)src[0])) {
		src++;
		src_len--;
	}
	while (src_len > 0 && (ascii_isspace((unsigned char)src[src_len - 1]) || src[src_len - 1] == '.')) src_len--;
	if (src_len >= HW_FILTER_HOST_LEN) return -1;
	int ndots = 0;
	for (size_t i = 0; i < src_len; i++) {
		unsigned char c = ascii_tolower((unsigned char)src[i]);
		dst[i] = (char)c;
		// Suffix rules always have len >= 2 and require n > el, so only 1 <= i <= n - 2 matter.
		if (c == '.' && i > 0 && i + 1 < src_len) {
			if (ndots < MAX_FAST_DOTS) {
				dots[ndots++] = (uint8_t)i;
			} else {
				ndots = MAX_FAST_DOTS + 1;
			}
		}
	}
	dst[src_len] = '\0';
	*out_len = src_len;
	*out_ndots = ndots;
	return 0;
}

int hw_hostname_normalize(char *dst, size_t cap, const char *src, size_t src_len) {
	size_t n;
	return host_trim_lower(dst, cap, src, src_len, &n);
}

int hw_hostlist_add(hw_hostlist *l, const char *pattern) {
	if (l->count >= HW_MAX_FILTER_HOSTS) return -1;
	char norm[HW_FILTER_HOST_LEN];
	size_t n;
	if (host_trim_lower(norm, sizeof(norm), pattern, strlen(pattern), &n) != 0) return -1;
	if (n == 0) return -1;
	// "*.x" and ".x" are the same wildcard; store as ".x".
	const char *store = norm;
	if (norm[0] == '*' && norm[1] == '.') {
		store = norm + 1;
		n--;
	}
	if (store[0] == '.' && n == 1) return -1;
	if (l->used + n + 1 > sizeof(l->pool)) return -1;
	memcpy(l->pool + l->used, store, n + 1);
	// Keep (off, len) sorted by (len, bytes) so lookups binary-search the exact candidate
	// string even when hundreds of entries share the same length. Pool bytes never move.
	uint8_t len_u8 = (uint8_t)n;
	int lo = 0;
	int hi = l->count;
	while (lo < hi) {
		int mid = lo + ((hi - lo) >> 1);
		uint8_t ml = l->len[mid];
		int cmp = (ml < len_u8) ? -1 : (ml > len_u8) ? 1 : memcmp(l->pool + l->off[mid], store, n);
		if (cmp < 0) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	int pos = lo;
	if (pos < l->count) {
		size_t tail = (size_t)(l->count - pos);
		memmove(&l->off[pos + 1], &l->off[pos], tail * sizeof(l->off[0]));
		memmove(&l->len[pos + 1], &l->len[pos], tail * sizeof(l->len[0]));
	}
	l->off[pos] = (uint16_t)l->used;
	l->len[pos] = len_u8;
	l->count++;
	l->used += n + 1;
	return 0;
}

// Binary search for (target, key) in (off, len) sorted by (len, bytes).
// Sets *out_hi to the upper bound index for entries strictly less than (target, key) when
// returning 0, so descending suffix probes shrink their search range on every step.
static inline int hostlist_bsearch(const hw_hostlist *l, int hi, uint8_t target, const char *key, int want_dot,
                                   int *out_hi) {
	const uint8_t *lens = l->len;
	const uint16_t *offs = l->off;
	const char *pool = l->pool;
	int lo = 0;
	while (lo < hi) {
		int mid = lo + ((hi - lo) >> 1);
		uint8_t ml = lens[mid];
		if (ml < target) {
			lo = mid + 1;
		} else if (ml > target) {
			hi = mid;
		} else {
			const char *e = pool + offs[mid];
			int cmp = memcmp(e, key, (size_t)target);
			if (cmp < 0) {
				lo = mid + 1;
			} else if (cmp > 0) {
				hi = mid;
			} else {
				int is_dot = (e[0] == '.');
				*out_hi = mid;
				return is_dot == want_dot;
			}
		}
	}
	*out_hi = lo;
	return 0;
}

static int hostlist_match_norm(const hw_hostlist *l, const char *norm, size_t n, const uint8_t dots[MAX_FAST_DOTS],
                               int ndots) {
	int count = l->count;
	const uint8_t *lens = l->len;
	const uint16_t *offs = l->off;
	const char *pool = l->pool;

	if (count <= 16 || ndots > MAX_FAST_DOTS) {
		// Small list (or unusually many dots): linear scan over compact len[] skips pool reads
		// unless length matches exactly or norm has a dot at the suffix boundary.
		for (int i = 0; i < count; i++) {
			size_t el = lens[i];
			if (el > n) break; // lens[] is sorted ascending
			if (el == n) {
				const char *e = pool + offs[i];
				if (e[0] != '.' && memcmp(e, norm, el) == 0) return 1;
			} else if (norm[n - el] == '.') {
				const char *e = pool + offs[i];
				if (e[0] == '.' && memcmp(e + 1, norm + n - el + 1, el - 1) == 0) return 1;
			}
		}
		return 0;
	}

	// Exact match: binary-search (n, norm).
	int hi = count;
	if (hostlist_bsearch(l, hi, (uint8_t)n, norm, 0, &hi)) return 1;
	// Suffix matches: dots[] is ascending, so target = n - dots[d] strictly decreases and
	// shrinks the binary-search upper bound on each step.
	for (int d = 0; d < ndots && hi > 0; d++) {
		size_t p = dots[d];
		uint8_t target = (uint8_t)(n - p);
		if (hostlist_bsearch(l, hi, target, norm + p, 1, &hi)) return 1;
	}
	return 0;
}

int hw_hostlist_match(const hw_hostlist *l, const char *host, size_t host_len) {
	if (l->count == 0) return 0;
	char norm[HW_FILTER_HOST_LEN];
	size_t n;
	uint8_t dots[MAX_FAST_DOTS];
	int ndots;
	// Never compare the part of a name that fits: its end is what a suffix rule is about.
	if (host_norm_with_dots(norm, host, host_len, &n, dots, &ndots) != 0) return -1;
	if (n == 0) return 0;
	return hostlist_match_norm(l, norm, n, dots, ndots);
}

int hw_hostlist_allows_wildcard(const hw_hostlist *l, const char *host, size_t host_len) {
	if (!l || l->count == 0) return 0;
	char norm[HW_FILTER_HOST_LEN];
	size_t n;
	uint8_t dots[MAX_FAST_DOTS];
	int ndots;
	if (host_norm_with_dots(norm, host, host_len, &n, dots, &ndots) != 0) return 0;
	if (n == 0) return 0;
	// Entries are sorted by length ascending, so any bare "*" entry lives at the front (len == 1).
	for (int i = 0; i < l->count && l->len[i] == 1; i++) {
		if (l->pool[l->off[i]] == '*') return 1;
	}
	return hostlist_match_norm(l, norm, n, dots, ndots);
}

// ---------------------------------------------------------------------------------- ports

static int parse_port(const char *s, char **end, long *out) {
	long v = strtol(s, end, 10);
	if (*end == s || v < 1 || v > 65535) return -1;
	*out = v;
	return 0;
}

int hw_portset_add(hw_portset *s, const char *spec) {
	char *end;
	long lo, hi;
	if (parse_port(spec, &end, &lo) != 0) return -1;
	hi = lo;
	if (*end == '-') {
		if (parse_port(end + 1, &end, &hi) != 0) return -1;
	}
	while (*end == ' ') end++;
	if (*end) return -1;
	if (hi < lo) {
		long t = lo;
		lo = hi;
		hi = t;
	}
	for (long p = lo; p <= hi; p++) {
		if (!hw_portset_has(s, (uint16_t)p)) {
			s->bits[p >> 3] |= (uint8_t)(1u << (p & 7));
			s->count++;
		}
	}
	return 0;
}

// ---------------------------------------------------------------------------------- CIDR

typedef struct parsed_addr {
	int family; // AF_INET or AF_INET6
	uint32_t v4;
	uint64_t v6_hi;
	uint64_t v6_lo;
} parsed_addr;

int hw_cidr_parse(const char *text, hw_cidr *out) {
	char buf[64];
	size_t n = strlen(text);
	if (n >= sizeof(buf)) return -1;
	memcpy(buf, text, n + 1);
	char *slash = strchr(buf, '/');
	int bits = -1;
	if (slash) {
		*slash = '\0';
		char *end;
		long b = strtol(slash + 1, &end, 10);
		if (end == slash + 1 || *end || b < 0) return -1;
		bits = (int)b;
	}
	struct in_addr v4;
	struct in6_addr v6;
	if (inet_pton(AF_INET, buf, &v4) == 1) {
		if (bits > 32) return -1;
		out->family = AF_INET;
		memcpy(out->addr, &v4, 4);
		out->bits = bits < 0 ? 32 : bits;
		return 0;
	}
	if (inet_pton(AF_INET6, buf, &v6) == 1) {
		if (bits > 128) return -1;
		out->family = AF_INET6;
		memcpy(out->addr, &v6, 16);
		out->bits = bits < 0 ? 128 : bits;
		return 0;
	}
	return -1;
}

// Extract the address of sa as host-order integers, unwrapping ::ffff:a.b.c.d.
static inline int addr_extract(const struct sockaddr *sa, parsed_addr *out) {
	if (sa->sa_family == AF_INET) {
		out->family = AF_INET;
		out->v4 = load_be32((const uint8_t *)&((const struct sockaddr_in *)sa)->sin_addr);
		return 0;
	}
	if (sa->sa_family != AF_INET6) return -1;
	const uint8_t *a = ((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr;
	uint64_t hi = load_be64(a);
	uint64_t lo = load_be64(a + 8);
	if ((hi | ((lo >> 32) ^ 0xffffu)) == 0) {
		out->family = AF_INET;
		out->v4 = (uint32_t)lo;
		return 0;
	}
	out->family = AF_INET6;
	out->v6_hi = hi;
	out->v6_lo = lo;
	return 0;
}

static inline int cidr_match_parsed(const hw_cidr *c, const parsed_addr *a) {
	if (a->family != c->family) return 0;
	if (a->family == AF_INET) {
		if (c->bits <= 0) return 1;
		uint32_t mask = c->bits >= 32 ? ~0u : (~0u << (32 - c->bits));
		return ((a->v4 ^ load_be32(c->addr)) & mask) == 0;
	}
	if (c->bits <= 0) return 1;
	if (c->bits <= 64) {
		uint64_t mask = c->bits == 64 ? ~0ULL : (~0ULL << (64 - c->bits));
		return ((a->v6_hi ^ load_be64(c->addr)) & mask) == 0;
	}
	if (a->v6_hi != load_be64(c->addr)) return 0;
	uint64_t mask = c->bits >= 128 ? ~0ULL : (~0ULL << (128 - c->bits));
	return ((a->v6_lo ^ load_be64(c->addr + 8)) & mask) == 0;
}

int hw_cidr_contains(const hw_cidr *c, const struct sockaddr *sa) {
	parsed_addr a;
	if (addr_extract(sa, &a) != 0) return 0;
	return cidr_match_parsed(c, &a);
}

int hw_cidr_any_contains(const hw_cidr *list, int n, const struct sockaddr *sa) {
	if (n <= 0 || !list) return 0;
	parsed_addr a;
	if (addr_extract(sa, &a) != 0) return 0;
	for (int i = 0; i < n; i++) {
		if (cidr_match_parsed(&list[i], &a)) return 1;
	}
	return 0;
}

// ---------------------------------------------------------------------------------- real IP

const char *hw_addr_ip_str(const struct sockaddr *sa, char *buf, size_t cap) {
	if (sa->sa_family == AF_INET) {
		inet_ntop(AF_INET, &((const struct sockaddr_in *)sa)->sin_addr, buf, (socklen_t)cap);
		return buf;
	}
	if (sa->sa_family != AF_INET6) {
		if (cap > 0) {
			if (cap > 1) {
				buf[0] = '?';
				buf[1] = '\0';
			} else {
				buf[0] = '\0';
			}
		}
		return buf;
	}
	const uint8_t *a = ((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr;
	uint64_t hi = load_be64(a);
	uint64_t lo = load_be64(a + 8);
	if ((hi | ((lo >> 32) ^ 0xffffu)) == 0) {
		inet_ntop(AF_INET, a + 12, buf, (socklen_t)cap);
	} else {
		inet_ntop(AF_INET6, a, buf, (socklen_t)cap);
	}
	return buf;
}

// One entry of a forwarded-for list into an address: "ip", "ip:port", "[v6]" or "[v6]:port".
// 0, or -1 for anything else.
static int parse_forwarded(const char *tok, size_t n, struct sockaddr_storage *out) {
	char buf[HW_ADDR_STR_LEN];
	if (n == 0 || n >= sizeof(buf)) return -1;
	memcpy(buf, tok, n);
	buf[n] = '\0';
	char *port = NULL;
	if (buf[0] == '[') {
		char *close = strchr(buf, ']');
		if (!close) return -1;
		if (close[1] == ':') {
			port = close + 2;
		} else if (close[1] != '\0') {
			return -1;
		}
		close[1] = '\0';
	} else {
		// One colon is an IPv4 address and its port; more than one is an IPv6 address.
		char *colon = strchr(buf, ':');
		if (colon && !strchr(colon + 1, ':')) {
			*colon = '\0';
			port = colon + 1;
		}
	}
	if (port) {
		unsigned long val = 0;
		size_t digits = 0;
		for (const char *p = port; *p; p++) {
			unsigned d = (unsigned)(unsigned char)(*p - '0');
			if (d > 9u || digits >= 5) return -1;
			val = val * 10u + d;
			digits++;
		}
		if (digits == 0 || val > 65535u) return -1;
	}
	socklen_t len;
	if (hw_addr_parse(buf, 0, out, &len) != 1) return -1;
	// Brackets are for IPv6.
	if (buf[0] == '[' && out->ss_family != AF_INET6) return -1;
	return 0;
}

// Walk one header's list from the right. 1: the client is in out. 0: the list held nothing but
// trusted proxies. -1: an entry is not an address.
static int walk_forwarded(const hw_real_ip_header *h, const hw_cidr *trusted, int ntrusted, char out[HW_IP_STR_LEN]) {
	for (int i = h->count - 1; i >= 0; i--) {
		const char *v = h->values[i];
		const char *end = v + strlen(v);
		for (;;) {
			const char *start = end;
			while (start > v && start[-1] != ',') start--;
			const char *tok = start;
			const char *tok_end = end;
			while (tok < tok_end && ascii_isspace((unsigned char)*tok)) tok++;
			while (tok_end > tok && ascii_isspace((unsigned char)tok_end[-1])) tok_end--;
			struct sockaddr_storage ss;
			if (parse_forwarded(tok, (size_t)(tok_end - tok), &ss) != 0) return -1;
			if (!hw_cidr_any_contains(trusted, ntrusted, (struct sockaddr *)&ss)) {
				hw_addr_ip_str((struct sockaddr *)&ss, out, HW_IP_STR_LEN);
				return 1;
			}
			if (start == v) break;
			end = start - 1;
		}
	}
	return 0;
}

int hw_real_ip(const struct sockaddr *peer, const hw_cidr *trusted, int ntrusted, const hw_real_ip_header *headers,
               int nheaders, char out[HW_IP_STR_LEN]) {
	if (ntrusted == 0 || !hw_cidr_any_contains(trusted, ntrusted, peer)) {
		hw_addr_ip_str(peer, out, HW_IP_STR_LEN);
		return 0;
	}
	for (int h = 0; h < nheaders; h++) {
		if (headers[h].count <= 0) continue;
		// The walk writes out only when it has found the client: until then defer formatting peer.
		int r = walk_forwarded(&headers[h], trusted, ntrusted, out);
		if (r != 0) {
			if (r < 0) hw_addr_ip_str(peer, out, HW_IP_STR_LEN);
			return r;
		}
	}
	hw_addr_ip_str(peer, out, HW_IP_STR_LEN);
	return 0;
}
