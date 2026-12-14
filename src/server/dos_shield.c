/*
 * server/dos_shield.h implementation.
 */
#include "dos_shield.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <arpa/inet.h>

static uint32_t ban_hash(const char *s) {
	uint32_t h = 2166136261u;
	for (; *s; s++) {
		h ^= (unsigned char)*s;
		h *= 16777619u;
	}
	return h;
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
	struct in_addr v4;
	if (inet_pton(AF_INET, ip, &v4) == 1) {
		const uint8_t *b = (const uint8_t *)&v4.s_addr;
		snprintf(out, 64, "%u.%u.%u.0/24", b[0], b[1], b[2]);
		return 0;
	}
	struct in6_addr v6;
	if (inet_pton(AF_INET6, ip, &v6) == 1) {
		const uint8_t *b = v6.s6_addr;
		// Check IPv4-mapped IPv6 (::ffff:a.b.c.d) so attackers cannot evade /24 bans via v6 mapping.
		static const uint8_t v4map[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
		if (memcmp(b, v4map, 12) == 0) {
			snprintf(out, 64, "%u.%u.%u.0/24", b[12], b[13], b[14]);
			return 0;
		}
		snprintf(out, 64, "%02x%02x:%02x%02x:%02x%02x::/48", b[0], b[1], b[2], b[3], b[4], b[5]);
		return 0;
	}
	return -1;
}

#define HW_DOS_MAX_BANS 65536

static int ip_canonicalize(const char *ip, char out[64]) {
	if (!ip || !*ip) return -1;
	struct in_addr v4;
	if (inet_pton(AF_INET, ip, &v4) == 1) {
		return inet_ntop(AF_INET, &v4, out, 64) ? 0 : -1;
	}
	struct in6_addr v6;
	if (inet_pton(AF_INET6, ip, &v6) == 1) {
		static const uint8_t v4map[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
		if (memcmp(v6.s6_addr, v4map, 12) == 0) {
			memcpy(&v4.s_addr, v6.s6_addr + 12, 4);
			return inet_ntop(AF_INET, &v4, out, 64) ? 0 : -1;
		}
		return inet_ntop(AF_INET6, &v6, out, 64) ? 0 : -1;
	}
	return -1;
}

void hw_dos_ban_add(hw_dos_shield *d, const char *ip_or_subnet, uint64_t ttl_ms, uint64_t now_ms) {
	if (!d || !ip_or_subnet || !*ip_or_subnet) return;
	char canon[64];
	const char *key = ip_or_subnet;
	if (strchr(ip_or_subnet, '/') == NULL && ip_canonicalize(ip_or_subnet, canon) == 0) {
		key = canon;
	}
	uint64_t add = ttl_ms ? ttl_ms : 60000;
	uint64_t until = now_ms > UINT64_MAX - add ? UINT64_MAX : now_ms + add;
	size_t idx = ban_hash(key) & 255u;
	pthread_mutex_lock(&d->ban_lock);
	for (hw_ban_entry *e = d->bans[idx]; e; e = e->next) {
		if (strcmp(e->key, key) == 0) {
			if (until > e->until_ms) e->until_ms = until;
			pthread_mutex_unlock(&d->ban_lock);
			return;
		}
	}
	if (d->ban_count < HW_DOS_MAX_BANS) {
		hw_ban_entry *e = calloc(1, sizeof(*e));
		if (e) {
			snprintf(e->key, sizeof(e->key), "%s", key);
			e->until_ms = until;
			e->next = d->bans[idx];
			d->bans[idx] = e;
			d->ban_count++;
		}
	}
	pthread_mutex_unlock(&d->ban_lock);
}

static int ban_lookup_locked(hw_dos_shield *d, const char *key, uint64_t now_ms) {
	size_t idx = ban_hash(key) & 255u;
	for (hw_ban_entry *e = d->bans[idx]; e; e = e->next) {
		if (strcmp(e->key, key) == 0) return now_ms < e->until_ms;
	}
	return 0;
}

int hw_dos_is_banned(hw_dos_shield *d, const char *ip, uint64_t now_ms) {
	if (!d || !ip || !*ip) return 0;
	char canon[64], sub[64];
	const char *key = ip_canonicalize(ip, canon) == 0 ? canon : ip;
	int has_sub = hw_subnet_key(key, sub) == 0;
	pthread_mutex_lock(&d->ban_lock);
	int banned = ban_lookup_locked(d, key, now_ms) || (has_sub && ban_lookup_locked(d, sub, now_ms));
	pthread_mutex_unlock(&d->ban_lock);
	if (banned) atomic_fetch_add(&d->dropped_banned, 1);
	return banned;
}

void hw_dos_ban_sweep(hw_dos_shield *d, uint64_t now_ms) {
	if (!d) return;
	pthread_mutex_lock(&d->ban_lock);
	for (size_t i = 0; i < 256; i++) {
		hw_ban_entry **pp = &d->bans[i];
		while (*pp) {
			if (now_ms >= (*pp)->until_ms) {
				hw_ban_entry *dead = *pp;
				*pp = dead->next;
				free(dead);
				if (d->ban_count > 0) d->ban_count--;
			} else {
				pp = &(*pp)->next;
			}
		}
	}
	pthread_mutex_unlock(&d->ban_lock);
	// Evict stale rate-limit window entries so spoofed-IP floods cannot grow smap unboundedly.
	if (d->req_ip) hw_window_evict(d->req_ip, 10000);
	if (d->req_subnet) hw_window_evict(d->req_subnet, 10000);
	if (d->quic_ip) hw_window_evict(d->quic_ip, 10000);
	if (d->quic_subnet) hw_window_evict(d->quic_subnet, 10000);
}

int hw_dos_allow_request(hw_dos_shield *d, const char *ip, uint64_t now_ms) {
	if (!d || !d->cfg.enabled || !ip) return 1;
	char canon[64];
	const char *key = ip_canonicalize(ip, canon) == 0 ? canon : ip;
	if (hw_dos_is_banned(d, key, now_ms)) return 0;
	if (d->req_ip && !hw_window_allow(d->req_ip, key)) {
		atomic_fetch_add(&d->dropped_rate, 1);
		return 0;
	}
	if (d->req_subnet) {
		char sub[64];
		if (hw_subnet_key(key, sub) == 0 && !hw_window_allow(d->req_subnet, sub)) {
			atomic_fetch_add(&d->dropped_rate, 1);
			return 0;
		}
	}
	return 1;
}

int hw_dos_allow_quic_initial(hw_dos_shield *d, const char *ip, uint64_t now_ms) {
	if (!d || !d->cfg.enabled || !ip) return 1;
	char canon[64];
	const char *key = ip_canonicalize(ip, canon) == 0 ? canon : ip;
	if (hw_dos_is_banned(d, key, now_ms)) return 0;
	if (d->quic_ip && !hw_window_allow(d->quic_ip, key)) {
		atomic_fetch_add(&d->dropped_rate, 1);
		return 0;
	}
	if (d->quic_subnet) {
		char sub[64];
		if (hw_subnet_key(key, sub) == 0 && !hw_window_allow(d->quic_subnet, sub)) {
			atomic_fetch_add(&d->dropped_rate, 1);
			return 0;
		}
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
		atomic_fetch_add(&d->dropped_h2_flood, 1);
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
		atomic_fetch_add(&d->dropped_h2_flood, 1);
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
