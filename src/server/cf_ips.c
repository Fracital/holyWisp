/*
 * server/cf_ips.c - Cloudflare edge IP ranges and generalized reverse proxy real-IP resolution.
 */
#include "cf_ips.h"

#include "holywisp/hw.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <arpa/inet.h>
#include <netinet/in.h>

static inline uint32_t cf_load_be32(const void *p) {
	uint32_t v;
	memcpy(&v, p, sizeof(v));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	return __builtin_bswap32(v);
#else
	return v;
#endif
}

static inline uint64_t cf_load_be64(const void *p) {
	uint64_t v;
	memcpy(&v, p, sizeof(v));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	return __builtin_bswap64(v);
#else
	return v;
#endif
}

// Cloudflare IPv4 (15) and IPv6 (7) ranges from ergin/nginx-cloudflare-real-ip.
static const hw_cidr CF_DEFAULT_CIDRS[HW_CF_DEFAULT_COUNT] = {
    // IPv4
    {AF_INET, {173, 245, 48, 0}, 20},
    {AF_INET, {103, 21, 244, 0}, 22},
    {AF_INET, {103, 22, 200, 0}, 22},
    {AF_INET, {103, 31, 4, 0}, 22},
    {AF_INET, {141, 101, 64, 0}, 18},
    {AF_INET, {108, 162, 192, 0}, 18},
    {AF_INET, {190, 93, 240, 0}, 20},
    {AF_INET, {188, 114, 96, 0}, 20},
    {AF_INET, {197, 234, 240, 0}, 22},
    {AF_INET, {198, 41, 128, 0}, 17},
    {AF_INET, {162, 158, 0, 0}, 15},
    {AF_INET, {104, 16, 0, 0}, 13},
    {AF_INET, {104, 24, 0, 0}, 14},
    {AF_INET, {172, 64, 0, 0}, 13},
    {AF_INET, {131, 0, 72, 0}, 22},
    // IPv6
    {AF_INET6, {0x24, 0x00, 0xcb, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
    {AF_INET6, {0x26, 0x06, 0x47, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
    {AF_INET6, {0x28, 0x03, 0xf8, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
    {AF_INET6, {0x24, 0x05, 0xb5, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
    {AF_INET6, {0x24, 0x05, 0x81, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
    {AF_INET6, {0x2a, 0x06, 0x98, 0xc0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 29},
    {AF_INET6, {0x2c, 0x0f, 0xf2, 0x48, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 32},
};

typedef struct cf_v4_rule {
	uint32_t net;
	uint32_t mask;
} cf_v4_rule;

typedef struct cf_v6_rule {
	uint64_t hi_net;
	uint64_t hi_mask;
	uint64_t lo_net;
	uint64_t lo_mask;
} cf_v6_rule;

// Default IPv4 rules grouped by first octet for O(1) LUT dispatch.
static const cf_v4_rule CF_DEFAULT_V4_RULES[HW_CF_DEFAULT_V4_COUNT] = {
    {0x6715f400u, 0xfffffc00u}, // 103.21.244.0/22
    {0x6716c800u, 0xfffffc00u}, // 103.22.200.0/22
    {0x671f0400u, 0xfffffc00u}, // 103.31.4.0/22
    {0x68100000u, 0xfff80000u}, // 104.16.0.0/13
    {0x68180000u, 0xfffc0000u}, // 104.24.0.0/14
    {0x6ca2c000u, 0xffffc000u}, // 108.162.192.0/18
    {0x83004800u, 0xfffffc00u}, // 131.0.72.0/22
    {0x8d654000u, 0xffffc000u}, // 141.101.64.0/18
    {0xa29e0000u, 0xfffe0000u}, // 162.158.0.0/15
    {0xac400000u, 0xfff80000u}, // 172.64.0.0/13
    {0xadf53000u, 0xfffff000u}, // 173.245.48.0/20
    {0xbc726000u, 0xfffff000u}, // 188.114.96.0/20
    {0xbe5df000u, 0xfffff000u}, // 190.93.240.0/20
    {0xc5eaf000u, 0xfffffc00u}, // 197.234.240.0/22
    {0xc6298000u, 0xffff8000u}, // 198.41.128.0/17
};

// Entry = (offset << 2) | count; 0 means no Cloudflare IPv4 prefix starts with that octet.
static const uint8_t CF_DEFAULT_V4_LUT[256] = {
    [103] = (0u << 2) | 3u,  [104] = (3u << 2) | 2u,  [108] = (5u << 2) | 1u,  [131] = (6u << 2) | 1u,
    [141] = (7u << 2) | 1u,  [162] = (8u << 2) | 1u,  [172] = (9u << 2) | 1u,  [173] = (10u << 2) | 1u,
    [188] = (11u << 2) | 1u, [190] = (12u << 2) | 1u, [197] = (13u << 2) | 1u, [198] = (14u << 2) | 1u,
};

static inline int cf_default_match_v4(uint32_t v4) {
	uint8_t entry = CF_DEFAULT_V4_LUT[v4 >> 24];
	if (HW_LIKELY(entry == 0)) return 0;
	const cf_v4_rule *r = &CF_DEFAULT_V4_RULES[entry >> 2];
	uint8_t cnt = entry & 3u;
	for (uint8_t i = 0; i < cnt; i++) {
		if ((v4 & r[i].mask) == r[i].net) return 1;
	}
	return 0;
}

static inline int cf_default_match_v6(uint64_t hi) {
	uint32_t hi32 = (uint32_t)(hi >> 32);
	switch (hi32 >> 24) {
	case 0x24:
		return hi32 == 0x2400cb00u || hi32 == 0x2405b500u || hi32 == 0x24058100u;
	case 0x26:
		return hi32 == 0x26064700u;
	case 0x28:
		return hi32 == 0x2803f800u;
	case 0x2a:
		return (hi32 & 0xfffffff8u) == 0x2a0698c0u;
	case 0x2c:
		return hi32 == 0x2c0ff248u;
	default:
		return 0;
	}
}

static inline int cf_default_match_sa(const struct sockaddr *peer) {
	if (HW_LIKELY(peer->sa_family == AF_INET)) {
		return cf_default_match_v4(cf_load_be32(&((const struct sockaddr_in *)peer)->sin_addr));
	}
	if (peer->sa_family != AF_INET6) return 0;
	const uint8_t *a = ((const struct sockaddr_in6 *)peer)->sin6_addr.s6_addr;
	uint64_t hi = cf_load_be64(a);
	uint64_t lo = cf_load_be64(a + 8);
	if ((hi | ((lo >> 32) ^ 0xffffu)) == 0) return cf_default_match_v4((uint32_t)lo);
	return cf_default_match_v6(hi);
}

// Extended immutable snapshot with precomputed O(1) first-octet IPv4 LUT and host-order IPv6 rules.
// `pub` is the first member so hw_cf_cidr_snapshot_release() frees the single allocation cleanly.
typedef struct cf_cidr_snap_ext {
	hw_cf_cidr_snapshot pub;
	uint16_t v4_off[256];
	uint16_t v4_cnt[256];
	cf_v4_rule *v4_rules;
	cf_v4_rule *v4_short; // IPv4 CIDRs with prefix < 8 (empty for standard CF lists)
	cf_v6_rule *v6_rules;
	int v4_count;
	int v4_short_count;
	int v6_count;
} cf_cidr_snap_ext;

static inline int snap_match_v4(const cf_cidr_snap_ext *ext, uint32_t v4) {
	uint8_t b0 = (uint8_t)(v4 >> 24);
	uint16_t cnt = ext->v4_cnt[b0];
	if (cnt > 0) {
		const cf_v4_rule *r = &ext->v4_rules[ext->v4_off[b0]];
		for (uint16_t i = 0; i < cnt; i++) {
			if ((v4 & r[i].mask) == r[i].net) return 1;
		}
	}
	if (HW_UNLIKELY(ext->v4_short_count > 0)) {
		for (int i = 0; i < ext->v4_short_count; i++) {
			if ((v4 & ext->v4_short[i].mask) == ext->v4_short[i].net) return 1;
		}
	}
	return 0;
}

static inline int snap_match_v6(const cf_cidr_snap_ext *ext, uint64_t hi, uint64_t lo) {
	for (int i = 0; i < ext->v6_count; i++) {
		const cf_v6_rule *r = &ext->v6_rules[i];
		if ((((hi ^ r->hi_net) & r->hi_mask) | ((lo ^ r->lo_net) & r->lo_mask)) == 0) return 1;
	}
	return 0;
}

static inline int snap_match_sa(const cf_cidr_snap_ext *ext, const struct sockaddr *peer) {
	if (HW_LIKELY(peer->sa_family == AF_INET)) {
		return snap_match_v4(ext, cf_load_be32(&((const struct sockaddr_in *)peer)->sin_addr));
	}
	if (peer->sa_family != AF_INET6) return 0;
	const uint8_t *a = ((const struct sockaddr_in6 *)peer)->sin6_addr.s6_addr;
	uint64_t hi = cf_load_be64(a);
	uint64_t lo = cf_load_be64(a + 8);
	if ((hi | ((lo >> 32) ^ 0xffffu)) == 0) return snap_match_v4(ext, (uint32_t)lo);
	return snap_match_v6(ext, hi, lo);
}

#define CF_MAX_FILE_BYTES (256u * 1024u)
#define CF_MAX_CIDRS      4096

int hw_cf_is_cloudflare_ip(const struct sockaddr *peer) {
	if (HW_UNLIKELY(!peer)) return 0;
	return cf_default_match_sa(peer);
}

static size_t align8(size_t n) {
	return (n + 7u) & ~(size_t)7u;
}

static hw_cf_cidr_snapshot *snapshot_new(const hw_cidr *cidrs, int count) {
	if (count <= 0) return NULL;
	int v4_cnt = 0, v4_short_cnt = 0, v6_cnt = 0;
	for (int i = 0; i < count; i++) {
		if (cidrs[i].family == AF_INET) {
			if (cidrs[i].bits < 8) {
				v4_short_cnt++;
			} else {
				v4_cnt++;
			}
		} else if (cidrs[i].family == AF_INET6) {
			v6_cnt++;
		}
	}

	size_t off_cidrs = align8(sizeof(cf_cidr_snap_ext));
	size_t off_v4 = align8(off_cidrs + (size_t)count * sizeof(hw_cidr));
	size_t off_v4s = align8(off_v4 + (size_t)v4_cnt * sizeof(cf_v4_rule));
	size_t off_v6 = align8(off_v4s + (size_t)v4_short_cnt * sizeof(cf_v4_rule));
	size_t total = off_v6 + (size_t)v6_cnt * sizeof(cf_v6_rule);

	uint8_t *mem = malloc(total);
	if (!mem) return NULL;
	cf_cidr_snap_ext *ext = (cf_cidr_snap_ext *)mem;
	memset(ext->v4_off, 0, sizeof(ext->v4_off));
	memset(ext->v4_cnt, 0, sizeof(ext->v4_cnt));

	ext->pub.cidrs = (hw_cidr *)(mem + off_cidrs);
	ext->pub.count = count;
	atomic_init(&ext->pub.refcount, 1);
	memcpy(ext->pub.cidrs, cidrs, (size_t)count * sizeof(hw_cidr));

	ext->v4_rules = v4_cnt > 0 ? (cf_v4_rule *)(mem + off_v4) : NULL;
	ext->v4_short = v4_short_cnt > 0 ? (cf_v4_rule *)(mem + off_v4s) : NULL;
	ext->v6_rules = v6_cnt > 0 ? (cf_v6_rule *)(mem + off_v6) : NULL;
	ext->v4_count = v4_cnt;
	ext->v4_short_count = v4_short_cnt;
	ext->v6_count = v6_cnt;

	// Count IPv4 rules per first octet for compact bucket layout.
	for (int i = 0; i < count; i++) {
		if (cidrs[i].family == AF_INET && cidrs[i].bits >= 8) ext->v4_cnt[cidrs[i].addr[0]]++;
	}
	uint16_t cur_off = 0;
	uint16_t cursor[256];
	for (int b = 0; b < 256; b++) {
		ext->v4_off[b] = cur_off;
		cursor[b] = cur_off;
		cur_off = (uint16_t)(cur_off + ext->v4_cnt[b]);
	}

	int s_idx = 0, v6_idx = 0;
	for (int i = 0; i < count; i++) {
		const hw_cidr *c = &cidrs[i];
		if (c->family == AF_INET) {
			uint32_t mask = c->bits <= 0 ? 0u : (c->bits >= 32 ? ~0u : (~0u << (32 - c->bits)));
			uint32_t net = cf_load_be32(c->addr) & mask;
			cf_v4_rule rule = {net, mask};
			if (c->bits < 8) {
				ext->v4_short[s_idx++] = rule;
			} else {
				ext->v4_rules[cursor[c->addr[0]]++] = rule;
			}
		} else if (c->family == AF_INET6) {
			uint64_t hi_mask, lo_mask;
			if (c->bits <= 0) {
				hi_mask = 0;
				lo_mask = 0;
			} else if (c->bits < 64) {
				hi_mask = ~0ULL << (64 - c->bits);
				lo_mask = 0;
			} else if (c->bits == 64) {
				hi_mask = ~0ULL;
				lo_mask = 0;
			} else if (c->bits < 128) {
				hi_mask = ~0ULL;
				lo_mask = ~0ULL << (128 - c->bits);
			} else {
				hi_mask = ~0ULL;
				lo_mask = ~0ULL;
			}
			ext->v6_rules[v6_idx].hi_mask = hi_mask;
			ext->v6_rules[v6_idx].hi_net = cf_load_be64(c->addr) & hi_mask;
			ext->v6_rules[v6_idx].lo_mask = lo_mask;
			ext->v6_rules[v6_idx].lo_net = cf_load_be64(c->addr + 8) & lo_mask;
			v6_idx++;
		}
	}
	return &ext->pub;
}

void hw_cf_cidr_snapshot_release(hw_cf_cidr_snapshot *snap) {
	if (!snap) return;
	if (atomic_fetch_sub_explicit(&snap->refcount, 1, memory_order_acq_rel) == 1) {
		free(snap);
	}
}

int hw_cf_cidr_set_init(hw_cf_cidr_set *set) {
	if (!set) {
		errno = EINVAL;
		return -1;
	}
	memset(set, 0, sizeof(*set));
	if (pthread_mutex_init(&set->lock, NULL) != 0) return -1;
	set->active = snapshot_new(CF_DEFAULT_CIDRS, HW_CF_DEFAULT_COUNT);
	if (!set->active) {
		pthread_mutex_destroy(&set->lock);
		errno = ENOMEM;
		return -1;
	}
	return 0;
}

void hw_cf_cidr_set_free(hw_cf_cidr_set *set) {
	if (!set) return;
	pthread_mutex_lock(&set->lock);
	hw_cf_cidr_snapshot *old = set->active;
	set->active = NULL;
	pthread_mutex_unlock(&set->lock);
	hw_cf_cidr_snapshot_release(old);
	pthread_mutex_destroy(&set->lock);
}

hw_cf_cidr_snapshot *hw_cf_cidr_set_acquire(hw_cf_cidr_set *set) {
	if (!set) return NULL;
	pthread_mutex_lock(&set->lock);
	hw_cf_cidr_snapshot *snap = set->active;
	if (snap) atomic_fetch_add_explicit(&snap->refcount, 1, memory_order_relaxed);
	pthread_mutex_unlock(&set->lock);
	return snap;
}

int hw_cf_cidr_set_contains(hw_cf_cidr_set *set, const struct sockaddr *peer) {
	if (HW_UNLIKELY(!peer)) return 0;
	if (!set) return cf_default_match_sa(peer);
	// Match under the lock directly to avoid two extra atomic refcount RMWs per lookup.
	pthread_mutex_lock(&set->lock);
	const cf_cidr_snap_ext *ext = (const cf_cidr_snap_ext *)set->active;
	int hit = ext ? snap_match_sa(ext, peer) : 0;
	pthread_mutex_unlock(&set->lock);
	return hit;
}

static int parse_cidr_lines(const char *text, int expected_family, hw_cidr **list, int *count, int *cap) {
	const char *p = text;
	while (*p) {
		const char *line_end = p + strcspn(p, "\r\n");
		const char *s = p;
		const char *e = line_end;
		while (s < e && (*s == ' ' || *s == '\t')) s++;
		while (e > s && (e[-1] == ' ' || e[-1] == '\t')) e--;
		if (s < e && *s != '#') {
			size_t len = (size_t)(e - s);
			char buf[64];
			if (len >= sizeof(buf)) {
				errno = EINVAL;
				return -1;
			}
			memcpy(buf, s, len);
			buf[len] = '\0';
			hw_cidr c;
			if (hw_cidr_parse(buf, &c) != 0) {
				errno = EINVAL;
				return -1;
			}
			if (expected_family != 0 && c.family != expected_family) {
				errno = EINVAL;
				return -1;
			}
			if (*count >= CF_MAX_CIDRS) {
				errno = E2BIG;
				return -1;
			}
			if (*count == *cap) {
				int new_cap = *cap == 0 ? 64 : *cap * 2;
				hw_cidr *grown = realloc(*list, (size_t)new_cap * sizeof(*grown));
				if (!grown) {
					errno = ENOMEM;
					return -1;
				}
				*list = grown;
				*cap = new_cap;
			}
			(*list)[(*count)++] = c;
		}
		p = line_end;
		while (*p == '\r' || *p == '\n') p++;
	}
	return 0;
}

int hw_cf_load_cidrs_text(hw_cf_cidr_set *set, const char *v4_text, const char *v6_text) {
	if (!set || (!v4_text && !v6_text)) {
		errno = EINVAL;
		return -1;
	}
	hw_cidr *list = NULL;
	int count = 0;
	int cap = 0;
	if (v4_text && parse_cidr_lines(v4_text, AF_INET, &list, &count, &cap) != 0) goto fail;
	if (v6_text && parse_cidr_lines(v6_text, AF_INET6, &list, &count, &cap) != 0) goto fail;
	if (count == 0) {
		errno = EINVAL;
		goto fail;
	}
	hw_cf_cidr_snapshot *next = snapshot_new(list, count);
	free(list);
	list = NULL;
	if (!next) {
		errno = ENOMEM;
		return -1;
	}
	pthread_mutex_lock(&set->lock);
	hw_cf_cidr_snapshot *old = set->active;
	set->active = next;
	pthread_mutex_unlock(&set->lock);
	hw_cf_cidr_snapshot_release(old);
	return 0;

fail:
	free(list);
	return -1;
}

static char *read_text_file(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	long sz = ftell(f);
	if (sz < 0 || (size_t)sz > CF_MAX_FILE_BYTES) {
		fclose(f);
		errno = EFBIG;
		return NULL;
	}
	if (fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return NULL;
	}
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		errno = ENOMEM;
		return NULL;
	}
	size_t nread = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
	int err = ferror(f);
	fclose(f);
	if (err || nread != (size_t)sz) {
		free(buf);
		errno = EIO;
		return NULL;
	}
	buf[sz] = '\0';
	return buf;
}

int hw_cf_load_cidrs_file(hw_cf_cidr_set *set, const char *v4_path, const char *v6_path) {
	if (!set || (!v4_path && !v6_path)) {
		errno = EINVAL;
		return -1;
	}
	char *v4_text = NULL;
	char *v6_text = NULL;
	int rc = -1;
	if (v4_path) {
		v4_text = read_text_file(v4_path);
		if (!v4_text) goto fail;
	}
	if (v6_path) {
		v6_text = read_text_file(v6_path);
		if (!v6_text) goto fail;
	}
	rc = hw_cf_load_cidrs_text(set, v4_text, v6_text);

fail:
	free(v4_text);
	free(v6_text);
	return rc;
}

// Fast strict IPv4 parser matching inet_pton(AF_INET) plus optional ":port" when allow_port is set.
// Rejects leading zeros, values > 255, and non-digit characters. Returns 0 on match, -1 otherwise.
static int parse_ipv4_fast(const char *s, size_t len, int allow_port, uint32_t *out_host) {
	uint32_t addr = 0;
	size_t i = 0;
	for (int oct = 0; oct < 4; oct++) {
		if (i >= len) return -1;
		unsigned c = (unsigned)(unsigned char)s[i++];
		unsigned d = c - '0';
		if (d > 9u) return -1;
		unsigned val = d;
		if (d != 0u) {
			if (i < len) {
				unsigned d2 = (unsigned)(unsigned char)s[i] - '0';
				if (d2 <= 9u) {
					val = val * 10u + d2;
					i++;
					if (i < len) {
						unsigned d3 = (unsigned)(unsigned char)s[i] - '0';
						if (d3 <= 9u) {
							val = val * 10u + d3;
							if (val > 255u) return -1;
							i++;
						}
					}
				}
			}
		}
		addr = (addr << 8) | val;
		if (oct < 3) {
			if (i >= len || s[i] != '.') return -1;
			i++;
		}
	}
	if (i < len) {
		if (!allow_port || s[i] != ':') return -1;
		i++;
		size_t digits = 0;
		unsigned long port = 0;
		while (i < len) {
			unsigned d = (unsigned)(unsigned char)s[i++] - '0';
			if (d > 9u || digits >= 5u) return -1;
			port = port * 10u + d;
			digits++;
		}
		if (digits == 0u || port > 65535u) return -1;
	}
	*out_host = addr;
	return 0;
}

// Fast IPv4 formatter (host-order uint32_t -> NUL-terminated dotted quad in out[HW_IP_STR_LEN]).
static inline void format_v4_fast(uint32_t v4, char out[HW_IP_STR_LEN]) {
	char *p = out;
	for (int oct = 0; oct < 4; oct++) {
		unsigned v = (v4 >> (24 - oct * 8)) & 0xffu;
		if (v >= 100u) {
			*p++ = (char)('0' + v / 100u);
			v %= 100u;
			*p++ = (char)('0' + v / 10u);
			*p++ = (char)('0' + v % 10u);
		} else if (v >= 10u) {
			*p++ = (char)('0' + v / 10u);
			*p++ = (char)('0' + v % 10u);
		} else {
			*p++ = (char)('0' + v);
		}
		if (oct < 3) *p++ = '.';
	}
	*p = '\0';
}

typedef struct parsed_ip {
	int is_v4;
	uint32_t v4;
	struct sockaddr_in6 s6;
} parsed_ip;

// Parse a single IP token strictly, rejecting control chars and CRLF injection.
// When allow_port is non-zero, also accepts "ipv4:port", "[ipv6]", and "[ipv6]:port".
static int parse_ip_token(const char *tok, size_t len, int allow_port, parsed_ip *out) {
	while (len > 0 && (tok[0] == ' ' || tok[0] == '\t')) {
		tok++;
		len--;
	}
	while (len > 0 && (tok[len - 1] == ' ' || tok[len - 1] == '\t')) len--;
	if (HW_UNLIKELY(len == 0 || len >= HW_IP_STR_LEN + 8)) return -1;

	// Fast IPv4 path: handles digits, dots, and optional :port with zero memset/inet_pton.
	if (HW_LIKELY(tok[0] != '[' && parse_ipv4_fast(tok, len, allow_port, &out->v4) == 0)) {
		out->is_v4 = 1;
		return 0;
	}

	char buf[HW_IP_STR_LEN + 8];
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)tok[i];
		if (HW_UNLIKELY(ch < 0x21 || ch >= 0x7f)) return -1;
		buf[i] = (char)ch;
	}
	buf[len] = '\0';

	if (allow_port && buf[0] == '[') {
		char *close = strchr(buf, ']');
		if (!close) return -1;
		char *port = NULL;
		if (close[1] == ':') {
			port = close + 2;
		} else if (close[1] != '\0') {
			return -1;
		}
		*close = '\0';
		memmove(buf, buf + 1, (size_t)(close - buf));
		if (port) {
			size_t digits = 0;
			unsigned long pv = 0;
			for (const char *q = port; *q; q++) {
				unsigned d = (unsigned)(unsigned char)*q - '0';
				if (d > 9u || digits >= 5u) return -1;
				pv = pv * 10u + d;
				digits++;
			}
			if (digits == 0u || pv > 65535u) return -1;
		}
	}

	memset(&out->s6, 0, sizeof(out->s6));
	if (inet_pton(AF_INET6, buf, &out->s6.sin6_addr) == 1) {
		const uint8_t *a = out->s6.sin6_addr.s6_addr;
		uint64_t hi = cf_load_be64(a);
		uint64_t lo = cf_load_be64(a + 8);
		if ((hi | ((lo >> 32) ^ 0xffffu)) == 0) {
			out->is_v4 = 1;
			out->v4 = (uint32_t)lo;
		} else {
			out->is_v4 = 0;
			out->s6.sin6_family = AF_INET6;
		}
		return 0;
	}
	return -1;
}

static inline int is_local_proxy_sa(const struct sockaddr *sa) {
	if (sa->sa_family == AF_INET) {
		return cf_load_be32(&((const struct sockaddr_in *)sa)->sin_addr) == 0x7f000001u;
	}
	if (sa->sa_family != AF_INET6) return 0;
	const uint8_t *a = ((const struct sockaddr_in6 *)sa)->sin6_addr.s6_addr;
	uint64_t hi = cf_load_be64(a);
	uint64_t lo = cf_load_be64(a + 8);
	return (hi == 0 && lo == 1u) || (hi == 0 && lo == 0x0000ffff7f000001ULL);
}

static inline int is_peer_cloudflare_snap(const hw_real_ip_cfg *cfg, const cf_cidr_snap_ext *ext,
                                          const struct sockaddr *sa) {
	if (!cfg || !cfg->trust_cloudflare) return 0;
	return ext ? snap_match_sa(ext, sa) : cf_default_match_sa(sa);
}

static inline int is_peer_trusted_proxy(const hw_real_ip_cfg *cfg, const struct sockaddr *sa) {
	if (!cfg) return 0;
	if (cfg->trusted_proxies && cfg->trusted_proxy_count > 0 &&
	    hw_cidr_any_contains(cfg->trusted_proxies, cfg->trusted_proxy_count, sa)) {
		return 1;
	}
	if (cfg->trust_local && is_local_proxy_sa(sa)) return 1;
	return 0;
}

static inline int is_any_trusted_hop_parsed(const hw_real_ip_cfg *cfg, const cf_cidr_snap_ext *ext,
                                            const parsed_ip *ip) {
	if (ip->is_v4) {
		if (cfg->trust_cloudflare) {
			if (ext ? snap_match_v4(ext, ip->v4) : cf_default_match_v4(ip->v4)) return 1;
		}
		if (cfg->trust_local && ip->v4 == 0x7f000001u) return 1;
		if (HW_UNLIKELY(cfg->trusted_proxies && cfg->trusted_proxy_count > 0)) {
			struct sockaddr_in s4;
			memset(&s4, 0, sizeof(s4));
			s4.sin_family = AF_INET;
			uint32_t be =
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
			    __builtin_bswap32(ip->v4);
#else
			    ip->v4;
#endif
			memcpy(&s4.sin_addr, &be, 4);
			if (hw_cidr_any_contains(cfg->trusted_proxies, cfg->trusted_proxy_count, (const struct sockaddr *)&s4)) {
				return 1;
			}
		}
		return 0;
	}
	const struct sockaddr *sa = (const struct sockaddr *)&ip->s6;
	if (is_peer_cloudflare_snap(cfg, ext, sa)) return 1;
	return is_peer_trusted_proxy(cfg, sa);
}

static inline void format_parsed_ip(const parsed_ip *ip, char out[HW_IP_STR_LEN]) {
	if (HW_LIKELY(ip->is_v4)) {
		format_v4_fast(ip->v4, out);
	} else {
		inet_ntop(AF_INET6, &ip->s6.sin6_addr, out, HW_IP_STR_LEN);
	}
}

// Extract a single-IP header (CF-Connecting-IP, True-Client-IP, X-Real-IP).
// Returns 1 if found and valid (formatted into out), 0 if absent, -1 if present but invalid/cut.
static int extract_single_ip_header(const hw_http_request *req, const char *name, char out[HW_IP_STR_LEN]) {
	const char *values[HW_HTTP_MAX_HEADERS];
	int cut = 0;
	int n = hw_http_header_all(req, name, values, HW_HTTP_MAX_HEADERS, &cut);
	if (n <= 0) return 0;
	if (cut || n > HW_HTTP_MAX_HEADERS) return -1;
	const char *val = values[n - 1];
	parsed_ip ip;
	if (parse_ip_token(val, strlen(val), 0, &ip) != 0) return -1;
	format_parsed_ip(&ip, out);
	return 1;
}

// Walk X-Forwarded-For right-to-left across all header instances, skipping trusted proxies.
// Returns 1 if a valid client IP was found, 0 if absent or only trusted proxies, -1 if invalid/cut.
static int extract_xff_right_to_left(const hw_real_ip_cfg *cfg, const cf_cidr_snap_ext *ext, const hw_http_request *req,
                                     char out[HW_IP_STR_LEN]) {
	const char *values[HW_HTTP_MAX_HEADERS];
	int cut = 0;
	int n = hw_http_header_all(req, "X-Forwarded-For", values, HW_HTTP_MAX_HEADERS, &cut);
	if (n <= 0) return 0;
	if (cut || n > HW_HTTP_MAX_HEADERS) return -1;

	for (int i = n - 1; i >= 0; i--) {
		const char *v = values[i];
		const char *end = v + strlen(v);
		for (;;) {
			const char *start = end;
			while (start > v && start[-1] != ',') start--;
			parsed_ip ip;
			if (parse_ip_token(start, (size_t)(end - start), 1, &ip) != 0) return -1;
			if (!is_any_trusted_hop_parsed(cfg, ext, &ip)) {
				format_parsed_ip(&ip, out);
				return 1;
			}
			if (start == v) break;
			end = start - 1;
		}
	}
	return 0;
}

static int copy_ip_out(const char *src, char *out_ip, size_t out_cap) {
	size_t n = strlen(src);
	if (n + 1 > out_cap) {
		errno = ENOSPC;
		return -1;
	}
	memcpy(out_ip, src, n + 1);
	return 0;
}

static int format_peer_out(const struct sockaddr *peer, char *out_ip, size_t out_cap) {
	char peer_ip[HW_IP_STR_LEN];
	hw_addr_ip_str(peer, peer_ip, sizeof(peer_ip));
	return copy_ip_out(peer_ip, out_ip, out_cap);
}

int hw_real_ip_resolve(const hw_real_ip_cfg *cfg, const struct sockaddr *peer, const hw_http_request *req, char *out_ip,
                       size_t out_cap) {
	if (HW_UNLIKELY(!peer || !out_ip || out_cap == 0)) {
		errno = EINVAL;
		return -1;
	}
	if (!cfg || !req) {
		return format_peer_out(peer, out_ip, out_cap) == 0 ? 0 : -1;
	}

	// Acquire dynamic CF CIDR snapshot once for the entire resolution (peer + XFF hops).
	hw_cf_cidr_snapshot *held = NULL;
	const cf_cidr_snap_ext *ext = NULL;
	if (cfg->trust_cloudflare && cfg->cf_cidrs) {
		held = hw_cf_cidr_set_acquire(cfg->cf_cidrs);
		ext = (const cf_cidr_snap_ext *)held;
	}

	char resolved[HW_IP_STR_LEN];
	char *dst = out_cap >= HW_IP_STR_LEN ? out_ip : resolved;
	int ret = 0;

	if (is_peer_cloudflare_snap(cfg, ext, peer)) {
		int r = extract_single_ip_header(req, "CF-Connecting-IP", dst);
		if (r == 1) {
			ret = 1;
			goto out_resolved;
		}
		if (r == -1) goto out_peer;

		r = extract_single_ip_header(req, "True-Client-IP", dst);
		if (r == 1) {
			ret = 1;
			goto out_resolved;
		}
		if (r == -1) goto out_peer;

		r = extract_xff_right_to_left(cfg, ext, req, dst);
		if (r == 1) {
			ret = 1;
			goto out_resolved;
		}
		goto out_peer;
	}

	if (is_peer_trusted_proxy(cfg, peer)) {
		const char *hdr = (cfg->real_ip_header && cfg->real_ip_header[0]) ? cfg->real_ip_header : "X-Real-IP";
		int r = 0;
		if (strcasecmp(hdr, "X-Forwarded-For") != 0) {
			r = extract_single_ip_header(req, hdr, dst);
			if (r == 1) {
				ret = 1;
				goto out_resolved;
			}
			if (r == -1) goto out_peer;
		}
		r = extract_xff_right_to_left(cfg, ext, req, dst);
		if (r == 1) {
			ret = 1;
			goto out_resolved;
		}
		goto out_peer;
	}

out_peer:
	if (held) hw_cf_cidr_snapshot_release(held);
	return format_peer_out(peer, out_ip, out_cap) == 0 ? 0 : -1;

out_resolved:
	if (held) hw_cf_cidr_snapshot_release(held);
	if (dst == out_ip) return ret;
	return copy_ip_out(resolved, out_ip, out_cap) == 0 ? ret : -1;
}
