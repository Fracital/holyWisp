/*
 * server/dos_shield.h implementation.
 */
#include "dos_shield.h"

#include "holywisp/smap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <arpa/inet.h>

#define HW_DOS_MAX_BANS 65536

static const uint8_t V4_MAP_PREFIX[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
static const char HEX_DIGITS[] = "0123456789abcdef";

static inline uint32_t ban_hash(const char *s, size_t len) {
	return (uint32_t)hw_hash_bytes(s, len);
}

static inline char *append_u8_dec(char *p, unsigned v) {
	if (v >= 100u) {
		unsigned d = v / 100u;
		*p++ = (char)('0' + d);
		v -= d * 100u;
		d = v / 10u;
		*p++ = (char)('0' + d);
		*p++ = (char)('0' + (v - d * 10u));
	} else if (v >= 10u) {
		unsigned d = v / 10u;
		*p++ = (char)('0' + d);
		*p++ = (char)('0' + (v - d * 10u));
	} else {
		*p++ = (char)('0' + v);
	}
	return p;
}

static inline size_t format_ipv4_str(const uint8_t b[4], char out[64]) {
	char *p = out;
	p = append_u8_dec(p, b[0]);
	*p++ = '.';
	p = append_u8_dec(p, b[1]);
	*p++ = '.';
	p = append_u8_dec(p, b[2]);
	*p++ = '.';
	p = append_u8_dec(p, b[3]);
	*p = '\0';
	return (size_t)(p - out);
}

static inline size_t format_ipv4_subnet(const uint8_t b[4], char out[64]) {
	char *p = out;
	p = append_u8_dec(p, b[0]);
	*p++ = '.';
	p = append_u8_dec(p, b[1]);
	*p++ = '.';
	p = append_u8_dec(p, b[2]);
	memcpy(p, ".0/24", 6);
	return (size_t)(p - out) + 5u;
}

static inline size_t format_ipv6_subnet(const uint8_t b[16], char out[64]) {
	out[0] = HEX_DIGITS[b[0] >> 4];
	out[1] = HEX_DIGITS[b[0] & 0x0fu];
	out[2] = HEX_DIGITS[b[1] >> 4];
	out[3] = HEX_DIGITS[b[1] & 0x0fu];
	out[4] = ':';
	out[5] = HEX_DIGITS[b[2] >> 4];
	out[6] = HEX_DIGITS[b[2] & 0x0fu];
	out[7] = HEX_DIGITS[b[3] >> 4];
	out[8] = HEX_DIGITS[b[3] & 0x0fu];
	out[9] = ':';
	out[10] = HEX_DIGITS[b[4] >> 4];
	out[11] = HEX_DIGITS[b[4] & 0x0fu];
	out[12] = HEX_DIGITS[b[5] >> 4];
	out[13] = HEX_DIGITS[b[5] & 0x0fu];
	memcpy(out + 14, "::/48", 6);
	return 19u;
}

// Strict canonical dotted-quad IPv4 parser (matches inet_pton(AF_INET) without leading zeros).
// Returns 1 and writes 4 octets + total length on success; 0 otherwise.
static int parse_ipv4_strict(const char *s, uint8_t out[4], size_t *len_out) {
	const char *p = s;
	for (int i = 0; i < 4; i++) {
		unsigned char c0 = (unsigned char)*p;
		if (c0 < '0' || c0 > '9') return 0;
		unsigned v = (unsigned)(c0 - '0');
		p++;
		if (c0 == '0') {
			// Leading zero disallowed before another digit.
			if ((unsigned char)*p >= '0' && (unsigned char)*p <= '9') return 0;
		} else {
			if ((unsigned char)*p >= '0' && (unsigned char)*p <= '9') {
				v = v * 10u + (unsigned)(*p - '0');
				p++;
				if ((unsigned char)*p >= '0' && (unsigned char)*p <= '9') {
					v = v * 10u + (unsigned)(*p - '0');
					p++;
					if (v > 255u) return 0;
					if ((unsigned char)*p >= '0' && (unsigned char)*p <= '9') return 0;
				}
			}
		}
		out[i] = (uint8_t)v;
		if (i < 3) {
			if (*p != '.') return 0;
			p++;
		} else if (*p != '\0') {
			return 0;
		}
	}
	if (len_out) *len_out = (size_t)(p - s);
	return 1;
}

// Parse an IP literal once into canonical string and optional subnet key.
// Returns pointer to canonical key (may alias `ip` or `canon_buf`), sets *canon_len and *has_sub.
static const char *parse_ip_keys(const char *ip, char canon_buf[64], size_t *canon_len, char sub_buf[64],
                                 size_t *sub_len, int want_sub, int *has_sub) {
	uint8_t v4[4];
	size_t len = 0;
	if (parse_ipv4_strict(ip, v4, &len)) {
		*canon_len = len;
		if (want_sub) {
			*sub_len = format_ipv4_subnet(v4, sub_buf);
			*has_sub = 1;
		} else {
			*has_sub = 0;
		}
		return ip;
	}
	struct in6_addr v6;
	if (inet_pton(AF_INET6, ip, &v6) == 1) {
		const uint8_t *b = v6.s6_addr;
		// Collapse IPv4-mapped IPv6 (::ffff:a.b.c.d) to canonical IPv4 so attackers cannot evade bans.
		if (memcmp(b, V4_MAP_PREFIX, 12) == 0) {
			*canon_len = format_ipv4_str(b + 12, canon_buf);
			if (want_sub) {
				*sub_len = format_ipv4_subnet(b + 12, sub_buf);
				*has_sub = 1;
			} else {
				*has_sub = 0;
			}
			return canon_buf;
		}
		if (inet_ntop(AF_INET6, &v6, canon_buf, 64)) {
			*canon_len = strlen(canon_buf);
		} else {
			*canon_len = strlen(ip);
			*has_sub = 0;
			return ip;
		}
		if (want_sub) {
			*sub_len = format_ipv6_subnet(b, sub_buf);
			*has_sub = 1;
		} else {
			*has_sub = 0;
		}
		return canon_buf;
	}
	*canon_len = strlen(ip);
	*has_sub = 0;
	return ip;
}

void hw_dos_config_defaults(hw_dos_config *cfg) {
	memset(cfg, 0, sizeof(*cfg));
	cfg->enabled = 1;
	cfg->req_per_ip_per_sec = 200;
	cfg->req_per_subnet_per_sec = 2000;
	cfg->quic_initial_per_ip_per_sec = 40;
	cfg->quic_initial_per_subnet_per_sec = 400;
	cfg->h2_max_rst_per_sec = 50;
	cfg->h2_max_ctrl_frames_per_sec = 200;
	cfg->max_uri_len = 4096;
	cfg->min_body_bytes_per_sec = 1024;
}

hw_dos_shield *hw_dos_shield_new(const hw_dos_config *cfg) {
	hw_dos_shield *d = calloc(1, sizeof(*d));
	if (!d) return NULL;
	d->cfg = *cfg;
	pthread_mutex_init(&d->ban_lock, NULL);
	if (cfg->req_per_ip_per_sec > 0) d->req_ip = hw_window_new(cfg->req_per_ip_per_sec, 1000);
	if (cfg->req_per_subnet_per_sec > 0) d->req_subnet = hw_window_new(cfg->req_per_subnet_per_sec, 1000);
	if (cfg->quic_initial_per_ip_per_sec > 0) d->quic_ip = hw_window_new(cfg->quic_initial_per_ip_per_sec, 1000);
	if (cfg->quic_initial_per_subnet_per_sec > 0) {
		d->quic_subnet = hw_window_new(cfg->quic_initial_per_subnet_per_sec, 1000);
	}
	return d;
}

void hw_dos_shield_free(hw_dos_shield *d) {
	if (!d) return;
	hw_window_free(d->req_ip);
	hw_window_free(d->req_subnet);
	hw_window_free(d->quic_ip);
	hw_window_free(d->quic_subnet);
	for (size_t i = 0; i < 256; i++) {
		hw_ban_entry *e = d->bans[i];
		while (e) {
			hw_ban_entry *next = e->next;
			free(e);
			e = next;
		}
	}
	pthread_mutex_destroy(&d->ban_lock);
	free(d);
}

int hw_subnet_key(const char *ip, char out[64]) {
	if (!ip || !*ip) return -1;
	uint8_t v4[4];
	if (parse_ipv4_strict(ip, v4, NULL)) {
		(void)format_ipv4_subnet(v4, out);
		return 0;
	}
	struct in6_addr v6;
	if (inet_pton(AF_INET6, ip, &v6) == 1) {
		const uint8_t *b = v6.s6_addr;
		// Check IPv4-mapped IPv6 (::ffff:a.b.c.d) so attackers cannot evade /24 bans via v6 mapping.
		if (memcmp(b, V4_MAP_PREFIX, 12) == 0) {
			(void)format_ipv4_subnet(b + 12, out);
			return 0;
		}
		(void)format_ipv6_subnet(b, out);
		return 0;
	}
	return -1;
}

void hw_dos_ban_add(hw_dos_shield *d, const char *ip_or_subnet, uint64_t ttl_ms, uint64_t now_ms) {
	if (!d || !ip_or_subnet || !*ip_or_subnet) return;
	char canon[64];
	const char *key = ip_or_subnet;
	size_t klen = 0;
	if (strchr(ip_or_subnet, '/') == NULL) {
		size_t slen = 0;
		int has_sub = 0;
		key = parse_ip_keys(ip_or_subnet, canon, &klen, NULL, &slen, 0, &has_sub);
	} else {
		klen = strlen(key);
	}
	uint64_t add = ttl_ms ? ttl_ms : 60000;
	uint64_t until = now_ms > UINT64_MAX - add ? UINT64_MAX : now_ms + add;
	size_t idx = ban_hash(key, klen) & 255u;
	pthread_mutex_lock(&d->ban_lock);
	for (hw_ban_entry *e = d->bans[idx]; e; e = e->next) {
		if (strcmp(e->key, key) == 0) {
			if (until > e->until_ms) e->until_ms = until;
			pthread_mutex_unlock(&d->ban_lock);
			return;
		}
	}
	if (d->ban_count < HW_DOS_MAX_BANS) {
		hw_ban_entry *e = malloc(sizeof(*e));
		if (e) {
			size_t cpy = klen < sizeof(e->key) - 1u ? klen : sizeof(e->key) - 1u;
			memcpy(e->key, key, cpy);
			e->key[cpy] = '\0';
			e->until_ms = until;
			e->next = d->bans[idx];
			__atomic_store_n(&d->bans[idx], e, __ATOMIC_RELEASE);
			__atomic_store_n(&d->ban_count, d->ban_count + 1u, __ATOMIC_RELEASE);
		}
	}
	pthread_mutex_unlock(&d->ban_lock);
}

static int ban_lookup_bucket_locked(hw_dos_shield *d, size_t idx, const char *key, uint64_t now_ms) {
	for (hw_ban_entry *e = d->bans[idx]; e; e = e->next) {
		if (strcmp(e->key, key) == 0) return now_ms < e->until_ms;
	}
	return 0;
}

static int is_banned_parsed(hw_dos_shield *d, const char *key, size_t klen, const char *sub, size_t slen, int has_sub,
                            uint64_t now_ms) {
	if (__atomic_load_n(&d->ban_count, __ATOMIC_ACQUIRE) == 0) return 0;
	size_t k_idx = ban_hash(key, klen) & 255u;
	int check_k = (__atomic_load_n(&d->bans[k_idx], __ATOMIC_ACQUIRE) != NULL);
	size_t s_idx = 0;
	int check_s = 0;
	if (has_sub) {
		s_idx = ban_hash(sub, slen) & 255u;
		check_s = (__atomic_load_n(&d->bans[s_idx], __ATOMIC_ACQUIRE) != NULL);
	}
	if (!check_k && !check_s) return 0;

	pthread_mutex_lock(&d->ban_lock);
	int banned = (check_k && ban_lookup_bucket_locked(d, k_idx, key, now_ms)) ||
	             (check_s && ban_lookup_bucket_locked(d, s_idx, sub, now_ms));
	pthread_mutex_unlock(&d->ban_lock);
	if (banned) atomic_fetch_add_explicit(&d->dropped_banned, 1, memory_order_relaxed);
	return banned;
}

int hw_dos_is_banned(hw_dos_shield *d, const char *ip, uint64_t now_ms) {
	if (!d || !ip || !*ip) return 0;
	if (__atomic_load_n(&d->ban_count, __ATOMIC_ACQUIRE) == 0) return 0;
	char canon[64], sub[64];
	size_t klen = 0, slen = 0;
	int has_sub = 0;
	const char *key = parse_ip_keys(ip, canon, &klen, sub, &slen, 1, &has_sub);
	return is_banned_parsed(d, key, klen, sub, slen, has_sub, now_ms);
}

void hw_dos_ban_sweep(hw_dos_shield *d, uint64_t now_ms) {
	if (!d) return;
	if (__atomic_load_n(&d->ban_count, __ATOMIC_ACQUIRE) > 0) {
		pthread_mutex_lock(&d->ban_lock);
		size_t count = d->ban_count;
		for (size_t i = 0; i < 256; i++) {
			hw_ban_entry **pp = &d->bans[i];
			while (*pp) {
				if (now_ms >= (*pp)->until_ms) {
					hw_ban_entry *dead = *pp;
					if (pp == &d->bans[i]) {
						__atomic_store_n(&d->bans[i], dead->next, __ATOMIC_RELEASE);
					} else {
						*pp = dead->next;
					}
					free(dead);
					if (count > 0) count--;
				} else {
					pp = &(*pp)->next;
				}
			}
		}
		__atomic_store_n(&d->ban_count, count, __ATOMIC_RELEASE);
		pthread_mutex_unlock(&d->ban_lock);
	}
	// Evict stale rate-limit window entries so spoofed-IP floods cannot grow smap unboundedly.
	if (d->req_ip) hw_window_evict(d->req_ip, 10000);
	if (d->req_subnet) hw_window_evict(d->req_subnet, 10000);
	if (d->quic_ip) hw_window_evict(d->quic_ip, 10000);
	if (d->quic_subnet) hw_window_evict(d->quic_subnet, 10000);
}

int hw_dos_allow_request(hw_dos_shield *d, const char *ip, uint64_t now_ms) {
	if (!d || !d->cfg.enabled || !ip) return 1;
	int have_bans = (__atomic_load_n(&d->ban_count, __ATOMIC_ACQUIRE) != 0);
	int want_sub = have_bans || (d->req_subnet != NULL);
	char canon[64], sub[64];
	size_t klen = 0, slen = 0;
	int has_sub = 0;
	const char *key = parse_ip_keys(ip, canon, &klen, sub, &slen, want_sub, &has_sub);
	if (have_bans && is_banned_parsed(d, key, klen, sub, slen, has_sub, now_ms)) return 0;
	if (d->req_ip && !hw_window_allow(d->req_ip, key)) {
		atomic_fetch_add_explicit(&d->dropped_rate, 1, memory_order_relaxed);
		return 0;
	}
	if (d->req_subnet && has_sub && !hw_window_allow(d->req_subnet, sub)) {
		atomic_fetch_add_explicit(&d->dropped_rate, 1, memory_order_relaxed);
		return 0;
	}
	return 1;
}

int hw_dos_allow_quic_initial(hw_dos_shield *d, const char *ip, uint64_t now_ms) {
	if (!d || !d->cfg.enabled || !ip) return 1;
	int have_bans = (__atomic_load_n(&d->ban_count, __ATOMIC_ACQUIRE) != 0);
	int want_sub = have_bans || (d->quic_subnet != NULL);
	char canon[64], sub[64];
	size_t klen = 0, slen = 0;
	int has_sub = 0;
	const char *key = parse_ip_keys(ip, canon, &klen, sub, &slen, want_sub, &has_sub);
	if (have_bans && is_banned_parsed(d, key, klen, sub, slen, has_sub, now_ms)) return 0;
	if (d->quic_ip && !hw_window_allow(d->quic_ip, key)) {
		atomic_fetch_add_explicit(&d->dropped_rate, 1, memory_order_relaxed);
		return 0;
	}
	if (d->quic_subnet && has_sub && !hw_window_allow(d->quic_subnet, sub)) {
		atomic_fetch_add_explicit(&d->dropped_rate, 1, memory_order_relaxed);
		return 0;
	}
	return 1;
}

enum hw_h2_flood_kind hw_dos_h2_on_rst(hw_dos_shield *d, hw_h2_guard *g, uint64_t now_ms) {
	if (!d || !g || !d->cfg.enabled || d->cfg.h2_max_rst_per_sec <= 0) return HW_H2_OK;
	if (now_ms >= g->window_ms + 1000) {
		g->window_ms = now_ms;
		g->rst_count = 0;
		g->ctrl_count = 0;
	}
	if (++g->rst_count > d->cfg.h2_max_rst_per_sec) {
		atomic_fetch_add_explicit(&d->dropped_h2_flood, 1, memory_order_relaxed);
		return HW_H2_FLOOD_RST;
	}
	return HW_H2_OK;
}

enum hw_h2_flood_kind hw_dos_h2_on_ctrl(hw_dos_shield *d, hw_h2_guard *g, uint64_t now_ms) {
	if (!d || !g || !d->cfg.enabled || d->cfg.h2_max_ctrl_frames_per_sec <= 0) return HW_H2_OK;
	if (now_ms >= g->window_ms + 1000) {
		g->window_ms = now_ms;
		g->rst_count = 0;
		g->ctrl_count = 0;
	}
	if (++g->ctrl_count > d->cfg.h2_max_ctrl_frames_per_sec) {
		atomic_fetch_add_explicit(&d->dropped_h2_flood, 1, memory_order_relaxed);
		return HW_H2_FLOOD_CTRL;
	}
	return HW_H2_OK;
}

int hw_dos_body_rate_ok(const hw_dos_shield *d, uint64_t bytes_recv, uint64_t elapsed_ms) {
	if (!d || !d->cfg.enabled || d->cfg.min_body_bytes_per_sec == 0) return 1;
	if (elapsed_ms < 2000) return 1; // grace window for initial RTT
	uint64_t need = (uint64_t)d->cfg.min_body_bytes_per_sec * (elapsed_ms / 1000);
	return bytes_recv >= need;
}
