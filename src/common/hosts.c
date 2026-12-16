/*
 * holywisp/hosts.h implementation: unified thread-safe hosts table with
 * vibeos > holywisp > os precedence.
 */
#include "holywisp/hosts.h"

#include "holywisp/buf.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <arpa/inet.h>
#include <netinet/in.h>

#define HW_HOSTS_MAX 4096

typedef struct hw_host_entry {
	char host[256];
	char ip[64];
	hw_host_source source;
} hw_host_entry;

struct hw_hosts {
	pthread_mutex_t mu;
	hw_host_entry *entries;
	size_t count;
	size_t cap;
	uint64_t version;
};

static int normalize_host(const char *in, char out[256]) {
	if (!in || !in[0]) return -1;
	size_t len = strlen(in);
	while (len > 0 && in[len - 1] == '.') len--;
	if (len == 0 || len >= 254) return -1;
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)in[i];
		if (isalnum(ch) || ch == '-' || ch == '.' || ch == '_') {
			out[i] = (char)tolower(ch);
		} else {
			return -1;
		}
	}
	out[len] = '\0';
	return 0;
}

static int validate_ip(const char *ip, char canon[64]) {
	if (!ip || !ip[0]) return -1;
	struct in_addr a4;
	struct in6_addr a6;
	if (inet_pton(AF_INET, ip, &a4) == 1) {
		return inet_ntop(AF_INET, &a4, canon, 64) ? 0 : -1;
	}
	if (inet_pton(AF_INET6, ip, &a6) == 1) {
		return inet_ntop(AF_INET6, &a6, canon, 64) ? 0 : -1;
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
	pthread_mutex_init(&h->mu, NULL);
	h->version = 1;
	return h;
}

void hw_hosts_free(hw_hosts *h) {
	if (!h) return;
	pthread_mutex_destroy(&h->mu);
	free(h->entries);
	free(h);
}

static int upsert_locked(hw_hosts *h, const char *norm_host, const char *canon_ip, hw_host_source source) {
	for (size_t i = 0; i < h->count; i++) {
		if (h->entries[i].source == source && strcmp(h->entries[i].host, norm_host) == 0) {
			snprintf(h->entries[i].ip, sizeof(h->entries[i].ip), "%s", canon_ip);
			h->version++;
			return 0;
		}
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
	hw_host_entry *e = &h->entries[h->count++];
	snprintf(e->host, sizeof(e->host), "%s", norm_host);
	snprintf(e->ip, sizeof(e->ip), "%s", canon_ip);
	e->source = source;
	h->version++;
	return 0;
}

int hw_hosts_upsert(hw_hosts *h, const char *host, const char *ip, hw_host_source source) {
	if (!h) return -1;
	char norm[256], canon[64];
	if (normalize_host(host, norm) != 0) return -1;
	if (validate_ip(ip, canon) != 0) return -1;
	pthread_mutex_lock(&h->mu);
	int r = upsert_locked(h, norm, canon, source);
	pthread_mutex_unlock(&h->mu);
	return r;
}

int hw_hosts_remove(hw_hosts *h, const char *host) {
	if (!h) return 0;
	char norm[256];
	if (normalize_host(host, norm) != 0) return 0;
	int removed = 0;
	pthread_mutex_lock(&h->mu);
	size_t w = 0;
	for (size_t i = 0; i < h->count; i++) {
		if (h->entries[i].source != HW_HOST_SRC_OS && strcmp(h->entries[i].host, norm) == 0) {
			removed++;
			continue;
		}
		if (w != i) h->entries[w] = h->entries[i];
		w++;
	}
	h->count = w;
	if (removed > 0) h->version++;
	pthread_mutex_unlock(&h->mu);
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
		if (validate_ip(ip_tok, canon) != 0) continue;
		while (*s) {
			while (*s && isspace((unsigned char)*s)) s++;
			if (!*s) break;
			char *h_tok = s;
			while (*s && !isspace((unsigned char)*s)) s++;
			if (*s) *s++ = '\0';
			char norm[256];
			if (normalize_host(h_tok, norm) == 0 && parsed_n < HW_HOSTS_MAX) {
				if (parsed_n == parsed_cap) {
					size_t ncap = parsed_cap ? parsed_cap * 2 : 32;
					if (ncap > HW_HOSTS_MAX) ncap = HW_HOSTS_MAX;
					hw_host_entry *np = realloc(parsed, ncap * sizeof(*np));
					if (!np) break;
					parsed = np;
					parsed_cap = ncap;
				}
				snprintf(parsed[parsed_n].host, sizeof(parsed[parsed_n].host), "%s", norm);
				snprintf(parsed[parsed_n].ip, sizeof(parsed[parsed_n].ip), "%s", canon);
				parsed[parsed_n].source = HW_HOST_SRC_OS;
				parsed_n++;
			}
		}
	}
	fclose(f);

	int loaded = 0;
	pthread_mutex_lock(&h->mu);
	size_t w = 0;
	for (size_t i = 0; i < h->count; i++) {
		if (h->entries[i].source != HW_HOST_SRC_OS) {
			if (w != i) h->entries[w] = h->entries[i];
			w++;
		}
	}
	h->count = w;
	for (size_t i = 0; i < parsed_n; i++) {
		if (upsert_locked(h, parsed[i].host, parsed[i].ip, HW_HOST_SRC_OS) == 0) loaded++;
	}
	pthread_mutex_unlock(&h->mu);
	free(parsed);
	return loaded;
}

int hw_hosts_lookup(const hw_hosts *h, const char *host, char ip_out[64]) {
	if (!h || !host || !ip_out) return 0;
	char norm[256];
	if (normalize_host(host, norm) != 0) return 0;
	int found = 0;
	int best_prio = -1;
	char best_ip[64] = "";
	pthread_mutex_lock((pthread_mutex_t *)&h->mu);
	for (size_t i = 0; i < h->count; i++) {
		if (strcmp(h->entries[i].host, norm) == 0 && (int)h->entries[i].source > best_prio) {
			best_prio = (int)h->entries[i].source;
			snprintf(best_ip, sizeof(best_ip), "%s", h->entries[i].ip);
			found = 1;
		}
	}
	pthread_mutex_unlock((pthread_mutex_t *)&h->mu);
	if (found) snprintf(ip_out, 64, "%s", best_ip);
	return found;
}

uint64_t hw_hosts_version(const hw_hosts *h) {
	if (!h) return 0;
	pthread_mutex_lock((pthread_mutex_t *)&h->mu);
	uint64_t v = h->version;
	pthread_mutex_unlock((pthread_mutex_t *)&h->mu);
	return v;
}

char *hw_hosts_to_json(const hw_hosts *h, size_t *len_out) {
	if (!h) return NULL;
	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "{\"entries\":[", 12) != 0) {
		hw_buf_free(&b);
		return NULL;
	}
	pthread_mutex_lock((pthread_mutex_t *)&h->mu);
	for (size_t i = 0; i < h->count; i++) {
		char item[512];
		int n = snprintf(item, sizeof(item), "%s{\"host\":\"%s\",\"ip\":\"%s\",\"source\":\"%s\"}", i ? "," : "",
		                 h->entries[i].host, h->entries[i].ip, source_name(h->entries[i].source));
		if (n > 0 && (size_t)n < sizeof(item)) {
			if (hw_buf_append(&b, item, (size_t)n) != 0) {
				pthread_mutex_unlock((pthread_mutex_t *)&h->mu);
				hw_buf_free(&b);
				return NULL;
			}
		}
	}
	uint64_t ver = h->version;
	pthread_mutex_unlock((pthread_mutex_t *)&h->mu);
	char tail[64];
	int tn = snprintf(tail, sizeof(tail), "],\"version\":%llu}\n", (unsigned long long)ver);
	if (tn < 0 || hw_buf_append(&b, tail, (size_t)tn) != 0) {
		hw_buf_free(&b);
		return NULL;
	}
	size_t n = hw_buf_avail(&b);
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
