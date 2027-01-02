/*
 * holywisp/hosts.h implementation: unified thread-safe hosts table with
 * vibeos > holywisp > os precedence.
 */
#include "holywisp/hosts.h"

#include "holywisp/buf.h"
#include "holywisp/smap.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <arpa/inet.h>
#include <netinet/in.h>

#define HW_HOSTS_MAX     4096
#define HW_HOSTS_MIN_CAP 64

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

// Allowed hostname bytes: [A-Za-z0-9._-].
static const uint8_t k_host_char[256] = {
    ['-'] = 1, ['.'] = 1, ['_'] = 1,
    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1,
    ['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1,
    ['J'] = 1, ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1,
    ['S'] = 1, ['T'] = 1, ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
    ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1,
    ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1,
    ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

typedef struct hw_host_entry {
	char host[256];
	char ip[64];
	uint16_t host_len;
	uint8_t ip_len;
	hw_host_source source;
} hw_host_entry;

// Open-addressing index keyed by normalized hostname, storing the entry index for each
// hw_host_source (0=OS, 1=HOLYWISP, 2=VIBEOS) so lookup/upsert are O(1) without storing
// duplicate host strings or risking dangling pointers across entries realloc().
typedef struct hw_host_slot {
	uint32_t hash;
	uint16_t host_len;
	int8_t best_src;
	uint8_t used; // 0 = empty, 1 = occupied
	int32_t idx[3];
} hw_host_slot;

struct hw_hosts {
	pthread_rwlock_t rw;
	hw_host_entry *entries;
	size_t count;
	size_t cap;
	hw_host_slot *slots;
	size_t slot_cap;
	size_t slot_count;
	_Atomic uint64_t version;
};

static int normalize_host(const char *in, char out[256]) {
	if (!in || !in[0]) return -1;
	size_t len = 0;
	for (; in[len]; len++) {
		unsigned char ch = (unsigned char)in[len];
		if (len >= 255) {
			// Still allow trailing dots that trim below 254, matching original behavior.
			size_t full = strlen(in);
			while (full > 0 && in[full - 1] == '.') full--;
			if (full == 0 || full >= 254) return -1;
			for (; len < full; len++) {
				unsigned char c2 = (unsigned char)in[len];
				if (!k_host_char[c2]) return -1;
				out[len] = (char)k_lower[c2];
			}
			out[full] = '\0';
			return (int)full;
		}
		if (!k_host_char[ch]) return -1;
		out[len] = (char)k_lower[ch];
	}
	while (len > 0 && out[len - 1] == '.') len--;
	if (len == 0 || len >= 254) return -1;
	out[len] = '\0';
	return (int)len;
}

static inline uint32_t hash_host(const char *norm, size_t len) {
	uint64_t h64 = hw_hash_bytes(norm, len);
	uint32_t h = (uint32_t)(h64 ^ (h64 >> 32));
	return h ? h : 1;
}

static hw_host_slot *index_find(const hw_hosts *h, const char *norm, size_t len, uint32_t hash) {
	if (h->slot_cap == 0) return NULL;
	size_t mask = h->slot_cap - 1;
	size_t i = hash & mask;
	for (;;) {
		hw_host_slot *s = &h->slots[i];
		if (!s->used) return NULL;
		if (s->hash == hash && s->host_len == len && s->best_src >= 0) {
			const hw_host_entry *e = &h->entries[s->idx[s->best_src]];
			if (memcmp(e->host, norm, len) == 0) return s;
		}
		i = (i + 1) & mask;
	}
}

static void index_insert_entry(hw_hosts *h, size_t entry_idx, uint32_t hash) {
	hw_host_entry *e = &h->entries[entry_idx];
	size_t mask = h->slot_cap - 1;
	size_t i = hash & mask;
	for (;;) {
		hw_host_slot *s = &h->slots[i];
		if (!s->used) {
			s->used = 1;
			s->hash = hash;
			s->host_len = e->host_len;
			s->idx[0] = -1;
			s->idx[1] = -1;
			s->idx[2] = -1;
			s->idx[e->source] = (int32_t)entry_idx;
			s->best_src = (int8_t)e->source;
			h->slot_count++;
			return;
		}
		if (s->hash == hash && s->host_len == e->host_len && s->best_src >= 0) {
			const hw_host_entry *cur = &h->entries[s->idx[s->best_src]];
			if (memcmp(cur->host, e->host, e->host_len) == 0) {
				s->idx[e->source] = (int32_t)entry_idx;
				if ((int8_t)e->source > s->best_src) s->best_src = (int8_t)e->source;
				return;
			}
		}
		i = (i + 1) & mask;
	}
}

static void index_rebuild_in_place(hw_hosts *h) {
	if (!h->slots || h->slot_cap == 0) return;
	memset(h->slots, 0, h->slot_cap * sizeof(*h->slots));
	h->slot_count = 0;
	for (size_t i = 0; i < h->count; i++) {
		uint32_t hash = hash_host(h->entries[i].host, h->entries[i].host_len);
		index_insert_entry(h, i, hash);
	}
}

static int index_rebuild(hw_hosts *h, size_t new_cap) {
	hw_host_slot *ns = calloc(new_cap, sizeof(*ns));
	if (!ns) return -1;
	free(h->slots);
	h->slots = ns;
	h->slot_cap = new_cap;
	index_rebuild_in_place(h);
	return 0;
}

static int index_ensure(hw_hosts *h) {
	if (h->slot_cap == 0) return index_rebuild(h, HW_HOSTS_MIN_CAP);
	if ((h->slot_count + 1) * 10 > h->slot_cap * 7) return index_rebuild(h, h->slot_cap * 2);
	return 0;
}

static int validate_ip(const char *ip, char canon[64], uint8_t *len_out) {
	if (!ip || !ip[0]) return -1;
	struct in_addr a4;
	struct in6_addr a6;
	if (inet_pton(AF_INET, ip, &a4) == 1) {
		if (!inet_ntop(AF_INET, &a4, canon, 64)) return -1;
		if (len_out) *len_out = (uint8_t)strlen(canon);
		return 0;
	}
	if (inet_pton(AF_INET6, ip, &a6) == 1) {
		if (!inet_ntop(AF_INET6, &a6, canon, 64)) return -1;
		if (len_out) *len_out = (uint8_t)strlen(canon);
		return 0;
	}
	return -1;
}

static const char *source_name(hw_host_source s) {
	switch (s) {
	case HW_HOST_SRC_VIBEOS:
		return "vibeos";
	case HW_HOST_SRC_HOLYWISP:
		return "holywisp";
	case HW_HOST_SRC_OS:
	default:
		return "os";
	}
}

int hw_hosts_parse_source(const char *s, hw_host_source *out) {
	if (!s || !out) return -1;
	if (strcasecmp(s, "vibeos") == 0) {
		*out = HW_HOST_SRC_VIBEOS;
		return 0;
	}
	if (strcasecmp(s, "holywisp") == 0 || strcasecmp(s, "dynamic") == 0) {
		*out = HW_HOST_SRC_HOLYWISP;
		return 0;
	}
	if (strcasecmp(s, "os") == 0 || strcasecmp(s, "system") == 0) {
		*out = HW_HOST_SRC_OS;
		return 0;
	}
	return -1;
}

hw_hosts *hw_hosts_new(void) {
	hw_hosts *h = calloc(1, sizeof(*h));
	if (!h) return NULL;
	if (pthread_rwlock_init(&h->rw, NULL) != 0) {
		free(h);
		return NULL;
	}
	atomic_init(&h->version, 1);
	return h;
}

void hw_hosts_free(hw_hosts *h) {
	if (!h) return;
	pthread_rwlock_destroy(&h->rw);
	free(h->slots);
	free(h->entries);
	free(h);
}

static int upsert_locked(hw_hosts *h, const char *norm_host, size_t norm_len, const char *canon_ip, uint8_t ip_len,
                         hw_host_source source) {
	if (index_ensure(h) != 0) return -1;
	uint32_t hash = hash_host(norm_host, norm_len);
	hw_host_slot *s = index_find(h, norm_host, norm_len, hash);
	if (s && s->idx[source] >= 0) {
		hw_host_entry *e = &h->entries[s->idx[source]];
		memcpy(e->ip, canon_ip, ip_len + 1);
		e->ip_len = ip_len;
		atomic_fetch_add_explicit(&h->version, 1, memory_order_relaxed);
		return 0;
	}
	if (h->count >= HW_HOSTS_MAX) return -1;
	if (h->count == h->cap) {
		size_t ncap = h->cap ? h->cap * 2 : 32;
		if (ncap > HW_HOSTS_MAX) ncap = HW_HOSTS_MAX;
		hw_host_entry *ne = realloc(h->entries, ncap * sizeof(*ne));
		if (!ne) return -1;
		h->entries = ne;
		h->cap = ncap;
	}
	size_t idx = h->count++;
	hw_host_entry *e = &h->entries[idx];
	memcpy(e->host, norm_host, norm_len + 1);
	e->host_len = (uint16_t)norm_len;
	memcpy(e->ip, canon_ip, ip_len + 1);
	e->ip_len = ip_len;
	e->source = source;
	if (s) {
		s->idx[source] = (int32_t)idx;
		if ((int8_t)source > s->best_src) s->best_src = (int8_t)source;
	} else {
		index_insert_entry(h, idx, hash);
	}
	atomic_fetch_add_explicit(&h->version, 1, memory_order_relaxed);
	return 0;
}

int hw_hosts_upsert(hw_hosts *h, const char *host, const char *ip, hw_host_source source) {
	if (!h) return -1;
	char norm[256], canon[64];
	int nlen = normalize_host(host, norm);
	if (nlen < 0) return -1;
	uint8_t ip_len = 0;
	if (validate_ip(ip, canon, &ip_len) != 0) return -1;
	pthread_rwlock_wrlock(&h->rw);
	int r = upsert_locked(h, norm, (size_t)nlen, canon, ip_len, source);
	pthread_rwlock_unlock(&h->rw);
	return r;
}

int hw_hosts_remove(hw_hosts *h, const char *host) {
	if (!h) return 0;
	char norm[256];
	int nlen = normalize_host(host, norm);
	if (nlen < 0) return 0;
	int removed = 0;
	pthread_rwlock_wrlock(&h->rw);
	uint32_t hash = hash_host(norm, (size_t)nlen);
	hw_host_slot *s = index_find(h, norm, (size_t)nlen, hash);
	if (s && (s->idx[HW_HOST_SRC_HOLYWISP] >= 0 || s->idx[HW_HOST_SRC_VIBEOS] >= 0)) {
		size_t w = 0;
		for (size_t i = 0; i < h->count; i++) {
			if (h->entries[i].source != HW_HOST_SRC_OS && h->entries[i].host_len == (uint16_t)nlen &&
			    memcmp(h->entries[i].host, norm, (size_t)nlen) == 0) {
				removed++;
				continue;
			}
			if (w != i) h->entries[w] = h->entries[i];
			w++;
		}
		h->count = w;
		if (removed > 0) {
			index_rebuild_in_place(h);
			atomic_fetch_add_explicit(&h->version, 1, memory_order_relaxed);
		}
	}
	pthread_rwlock_unlock(&h->rw);
	return removed > 0 ? 1 : 0;
}

int hw_hosts_load_file(hw_hosts *h, const char *path) {
	if (!h) return -1;
	char pbuf[512];
	const char *p = (path && path[0]) ? path : hw_sys_hosts_path(pbuf, sizeof(pbuf));
	FILE *f = fopen(p, "r");
	if (!f) return 0;

	// Parse outside the lock so file I/O never blocks concurrent lookups.
	hw_host_entry *parsed = NULL;
	size_t parsed_n = 0, parsed_cap = 0;
	char line[1024];
	while (fgets(line, sizeof(line), f)) {
		char *hash = strchr(line, '#');
		if (hash) *hash = '\0';
		char *s = line;
		while (*s && isspace((unsigned char)*s)) s++;
		if (!*s) continue;
		char *ip_tok = s;
		while (*s && !isspace((unsigned char)*s)) s++;
		if (!*s) continue;
		*s++ = '\0';
		char canon[64];
		uint8_t ip_len = 0;
		if (validate_ip(ip_tok, canon, &ip_len) != 0) continue;
		while (*s) {
			while (*s && isspace((unsigned char)*s)) s++;
			if (!*s) break;
			char *h_tok = s;
			while (*s && !isspace((unsigned char)*s)) s++;
			if (*s) *s++ = '\0';
			char norm[256];
			int nlen = normalize_host(h_tok, norm);
			if (nlen > 0 && parsed_n < HW_HOSTS_MAX) {
				if (parsed_n == parsed_cap) {
					size_t ncap = parsed_cap ? parsed_cap * 2 : 32;
					if (ncap > HW_HOSTS_MAX) ncap = HW_HOSTS_MAX;
					hw_host_entry *np = realloc(parsed, ncap * sizeof(*np));
					if (!np) break;
					parsed = np;
					parsed_cap = ncap;
				}
				memcpy(parsed[parsed_n].host, norm, (size_t)nlen + 1);
				parsed[parsed_n].host_len = (uint16_t)nlen;
				memcpy(parsed[parsed_n].ip, canon, ip_len + 1);
				parsed[parsed_n].ip_len = ip_len;
				parsed[parsed_n].source = HW_HOST_SRC_OS;
				parsed_n++;
			}
		}
	}
	fclose(f);

	int loaded = 0;
	pthread_rwlock_wrlock(&h->rw);
	size_t keep_n = 0;
	for (size_t i = 0; i < h->count; i++) {
		if (h->entries[i].source != HW_HOST_SRC_OS) keep_n++;
	}
	size_t target_cap = HW_HOSTS_MIN_CAP;
	while (target_cap * 7 < (keep_n + parsed_n + 1) * 10) target_cap *= 2;
	if (h->slot_cap < target_cap) {
		hw_host_slot *ns = calloc(target_cap, sizeof(*ns));
		if (!ns) {
			pthread_rwlock_unlock(&h->rw);
			free(parsed);
			return -1;
		}
		free(h->slots);
		h->slots = ns;
		h->slot_cap = target_cap;
	}
	size_t w = 0;
	for (size_t i = 0; i < h->count; i++) {
		if (h->entries[i].source != HW_HOST_SRC_OS) {
			if (w != i) h->entries[w] = h->entries[i];
			w++;
		}
	}
	h->count = w;
	index_rebuild_in_place(h);
	for (size_t i = 0; i < parsed_n; i++) {
		if (upsert_locked(h, parsed[i].host, parsed[i].host_len, parsed[i].ip, parsed[i].ip_len, HW_HOST_SRC_OS) == 0) {
			loaded++;
		}
	}
	pthread_rwlock_unlock(&h->rw);
	free(parsed);
	return loaded;
}

int hw_hosts_lookup(const hw_hosts *h, const char *host, char ip_out[64]) {
	if (!h || !host || !ip_out) return 0;
	char norm[256];
	int nlen = normalize_host(host, norm);
	if (nlen < 0) return 0;
	uint32_t hash = hash_host(norm, (size_t)nlen);
	int found = 0;
	pthread_rwlock_rdlock((pthread_rwlock_t *)&h->rw);
	const hw_host_slot *s = index_find(h, norm, (size_t)nlen, hash);
	if (s && s->best_src >= 0) {
		const hw_host_entry *e = &h->entries[s->idx[s->best_src]];
		memcpy(ip_out, e->ip, e->ip_len + 1);
		found = 1;
	}
	pthread_rwlock_unlock((pthread_rwlock_t *)&h->rw);
	return found;
}

uint64_t hw_hosts_version(const hw_hosts *h) {
	if (!h) return 0;
	return atomic_load_explicit(&h->version, memory_order_relaxed);
}

static char *hosts_put_u64(char *dst, uint64_t v) {
	char tmp[20];
	int n = 0;
	do {
		tmp[n++] = (char)('0' + (v % 10u));
		v /= 10u;
	} while (v != 0);
	while (n > 0) *dst++ = tmp[--n];
	return dst;
}

char *hw_hosts_to_json(const hw_hosts *h, size_t *len_out) {
	if (!h) return NULL;
	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"entries\":[", 12) != 0) {
		hw_buf_free(&b);
		return NULL;
	}
	pthread_rwlock_rdlock((pthread_rwlock_t *)&h->rw);
	for (size_t i = 0; i < h->count; i++) {
		char item[512];
		const char *host = h->entries[i].host;
		const char *ip = h->entries[i].ip;
		const char *src = source_name(h->entries[i].source);
		size_t hlen = strlen(host);
		size_t ilen = strlen(ip);
		size_t slen = strlen(src);
		size_t need = (i ? 1u : 0u) + 9u + hlen + 8u + ilen + 12u + slen + 2u;
		if (need < sizeof(item)) {
			char *d = item;
			if (i) *d++ = ',';
			memcpy(d, "{\"host\":\"", 9);
			d += 9;
			memcpy(d, host, hlen);
			d += hlen;
			memcpy(d, "\",\"ip\":\"", 8);
			d += 8;
			memcpy(d, ip, ilen);
			d += ilen;
			memcpy(d, "\",\"source\":\"", 12);
			d += 12;
			memcpy(d, src, slen);
			d += slen;
			*d++ = '"';
			*d++ = '}';
			if (hw_buf_append(&b, item, (size_t)(d - item)) != 0) {
				pthread_rwlock_unlock((pthread_rwlock_t *)&h->rw);
				hw_buf_free(&b);
				return NULL;
			}
		}
	}
	uint64_t ver = atomic_load_explicit(&h->version, memory_order_relaxed);
	pthread_rwlock_unlock((pthread_rwlock_t *)&h->rw);
	char tail[40];
	memcpy(tail, "],\"version\":", 12);
	char *te = hosts_put_u64(tail + 12, ver);
	*te++ = '}';
	*te++ = '\n';
	if (hw_buf_append(&b, tail, (size_t)(te - tail)) != 0) {
		hw_buf_free(&b);
		return NULL;
	}
	size_t n = hw_buf_avail(&b);
	if (b.off == 0 && hw_buf_append_u8(&b, '\0') == 0) {
		char *out = (char *)b.data;
		if (len_out) *len_out = n;
		return out;
	}
	char *out = malloc(n + 1);
	if (!out) {
		hw_buf_free(&b);
		return NULL;
	}
	memcpy(out, hw_buf_head(&b), n);
	out[n] = '\0';
	hw_buf_free(&b);
	if (len_out) *len_out = n;
	return out;
}
