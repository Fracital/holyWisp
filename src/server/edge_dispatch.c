/*
 * server/edge_dispatch.c - unified HTTP (:80) and HTTPS (:443) edge request dispatcher.
 */
#if !defined(_GNU_SOURCE) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "edge_dispatch.h"

#include "acme_client.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#define ACME_PREFIX     "/.well-known/acme-challenge/"
#define ACME_PREFIX_LEN (sizeof(ACME_PREFIX) - 1)

// ---- Helpers ---------------------------------------------------------------------------------

static int has_crlf(const char *s) {
	if (!s) return 0;
	for (; *s; s++) {
		if (*s == '\r' || *s == '\n') return 1;
	}
	return 0;
}

static int ci_eq(const char *a, const char *b) {
	while (*a && *b) {
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

static int ci_eq_n(const char *a, size_t a_len, const char *b) {
	size_t b_len = strlen(b);
	if (a_len != b_len) return 0;
	for (size_t i = 0; i < a_len; i++) {
		if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
	}
	return 1;
}

static int parse_valid_port(const char *port, size_t plen) {
	if (!port || plen == 0 || plen > 5) return 0;
	unsigned pval = 0;
	for (size_t i = 0; i < plen; i++) {
		if (port[i] < '0' || port[i] > '9') return 0;
		pval = pval * 10u + (unsigned)(port[i] - '0');
	}
	return pval > 0 && pval <= 65535u;
}

static int is_valid_http80_uri(const char *s) {
	if (!s || s[0] != '/') return 0;
	if (s[1] == '/' || s[1] == '\\') return 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p < 0x20 || *p == 0x7f) return 0;
	}
	return 1;
}

static int is_valid_acme_token(const char *s, size_t len) {
	if (!s || len == 0 || len >= 128) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' ||
		      ch == '-')) {
			return 0;
		}
	}
	return 1;
}

// Normalize a Host header into lowercase without optional :port or trailing dot.
// Strictly validates RFC 3986 host characters (no @, /, \, ?, #, or control chars).
// Returns 0 on success, -1 on empty/invalid/too-long host.
static int normalize_host_header(const char *host, char *out, size_t cap) {
	if (!host || !*host || !out || cap == 0) return -1;
	if (has_crlf(host)) return -1;

	while (*host == ' ' || *host == '\t') host++;
	size_t len = strlen(host);
	while (len > 0 && (host[len - 1] == ' ' || host[len - 1] == '\t')) len--;
	if (len == 0) return -1;

	// Strip optional :port (preserving bracketed IPv6 literal).
	if (host[0] == '[') {
		const char *rb = memchr(host, ']', len);
		if (!rb || rb == host + 1) return -1;
		size_t blen = (size_t)(rb - host) + 1;
		if (blen < len) {
			if (host[blen] != ':' || !parse_valid_port(host + blen + 1, len - blen - 1)) return -1;
		}
		if (blen >= cap) return -1;
		out[0] = '[';
		for (size_t i = 1; i + 1 < blen; i++) {
			unsigned char ch = (unsigned char)host[i];
			if (!isxdigit(ch) && ch != ':' && ch != '.') return -1;
			out[i] = (char)tolower(ch);
		}
		out[blen - 1] = ']';
		out[blen] = '\0';
		return 0;
	}

	const char *colon = memchr(host, ':', len);
	if (colon) {
		if (!parse_valid_port(colon + 1, len - (size_t)(colon - host) - 1)) return -1;
		len = (size_t)(colon - host);
	}

	while (len > 0 && host[len - 1] == '.') len--;
	if (len == 0 || len >= cap) return -1;
	if (host[0] == '.' || host[0] == '-' || host[len - 1] == '-') return -1;

	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)host[i];
		if (ch == '.') {
			if (i + 1 < len && host[i + 1] == '.') return -1;
			out[i] = '.';
		} else if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-') {
			out[i] = (char)tolower(ch);
		} else {
			return -1;
		}
	}
	out[len] = '\0';
	return 0;
}

static const char *http_reason_phrase(int status) {
	switch (status) {
	case 200:
		return "OK";
	case 201:
		return "Created";
	case 204:
		return "No Content";
	case 206:
		return "Partial Content";
	case 301:
		return "Moved Permanently";
	case 302:
		return "Found";
	case 304:
		return "Not Modified";
	case 307:
		return "Temporary Redirect";
	case 308:
		return "Permanent Redirect";
	case 400:
		return "Bad Request";
	case 401:
		return "Unauthorized";
	case 403:
		return "Forbidden";
	case 404:
		return "Not Found";
	case 405:
		return "Method Not Allowed";
	case 413:
		return "Content Too Large";
	case 416:
		return "Range Not Satisfiable";
	case 429:
		return "Too Many Requests";
	case 500:
		return "Internal Server Error";
	case 502:
		return "Bad Gateway";
	case 503:
		return "Service Unavailable";
	case 504:
		return "Gateway Timeout";
	default:
		return "OK";
	}
}

static const char *hdr_list_find(const hw_hdr_list *hl, const char *name) {
	for (size_t i = 0; i < hl->count; i++) {
		if (ci_eq(hl->items[i].name, name)) return hl->items[i].value;
	}
	return NULL;
}

static void hdr_list_remove(hw_hdr_list *hl, const char *name) {
	size_t w = 0;
	for (size_t i = 0; i < hl->count; i++) {
		if (ci_eq(hl->items[i].name, name)) continue;
		if (w != i) hl->items[w] = hl->items[i];
		w++;
	}
	hl->count = w;
}

static int vary_is_cacheable(const char *vary) {
	if (!vary || !*vary) return 1;
	const char *p = vary;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',') p++;
		const char *end = p;
		while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
		size_t len = (size_t)(end - start);
		if (len == 0) continue;
		if (!ci_eq_n(start, len, "Accept-Encoding") && !ci_eq_n(start, len, "Origin")) return 0;
	}
	return 1;
}

typedef struct cc_directives {
	int no_store;
	int is_private;
	int no_cache;
	int has_max_age;
	uint64_t max_age_s;
	int has_s_maxage;
	uint64_t s_maxage_s;
	uint64_t swr_s;
} cc_directives;

static int parse_u64_digits(const char *s, size_t len, uint64_t *out) {
	if (!s || len == 0) return -1;
	uint64_t v = 0;
	for (size_t i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9') return -1;
		uint64_t digit = (uint64_t)(s[i] - '0');
		if (v > (UINT64_MAX - digit) / 10ULL) return -1;
		v = v * 10ULL + digit;
	}
	*out = v;
	return 0;
}

static void parse_cache_control(const char *cc, cc_directives *out) {
	memset(out, 0, sizeof(*out));
	if (!cc) return;

	const char *p = cc;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;

		const char *tok_start = p;
		while (*p && *p != ',' && *p != '=') p++;
		const char *tok_end = p;
		while (tok_end > tok_start && (tok_end[-1] == ' ' || tok_end[-1] == '\t')) tok_end--;
		size_t tok_len = (size_t)(tok_end - tok_start);

		const char *val_start = NULL;
		size_t val_len = 0;
		if (*p == '=') {
			p++;
			while (*p == ' ' || *p == '\t') p++;
			if (*p == '"') {
				p++;
				val_start = p;
				while (*p && *p != '"') p++;
				val_len = (size_t)(p - val_start);
				if (*p == '"') p++;
				while (*p && *p != ',') p++;
			} else {
				val_start = p;
				while (*p && *p != ',') p++;
				const char *val_end = p;
				while (val_end > val_start && (val_end[-1] == ' ' || val_end[-1] == '\t')) val_end--;
				val_len = (size_t)(val_end - val_start);
			}
		}

		if (ci_eq_n(tok_start, tok_len, "no-store")) {
			out->no_store = 1;
		} else if (ci_eq_n(tok_start, tok_len, "private")) {
			out->is_private = 1;
		} else if (ci_eq_n(tok_start, tok_len, "no-cache")) {
			out->no_cache = 1;
		} else if (ci_eq_n(tok_start, tok_len, "max-age") && val_start) {
			uint64_t secs = 0;
			if (parse_u64_digits(val_start, val_len, &secs) == 0) {
				out->has_max_age = 1;
				out->max_age_s = secs;
			}
		} else if (ci_eq_n(tok_start, tok_len, "s-maxage") && val_start) {
			uint64_t secs = 0;
			if (parse_u64_digits(val_start, val_len, &secs) == 0) {
				out->has_s_maxage = 1;
				out->s_maxage_s = secs;
			}
		} else if (ci_eq_n(tok_start, tok_len, "stale-while-revalidate") && val_start) {
			uint64_t secs = 0;
			if (parse_u64_digits(val_start, val_len, &secs) == 0) out->swr_s = secs;
		}
	}
}

// Parse raw header lines ("Name: Value\r\n...") into `hl` via hw_hdr_list_add.
// If `raw_headers` starts with "HTTP/", the status line is skipped.
// Returns 0 on success, -1 on malformed or injected header line.
static int parse_raw_headers(const char *raw_headers, hw_hdr_list *hl) {
	if (!raw_headers || !*raw_headers) return 0;

	const char *p = raw_headers;
	if (strncmp(p, "HTTP/", 5) == 0) {
		const char *nl = strchr(p, '\n');
		if (!nl) return -1;
		p = nl + 1;
	}

	while (*p) {
		const char *line_start = p;
		const char *nl = strchr(p, '\n');
		const char *line_end = nl ? nl : (p + strlen(p));
		p = nl ? (nl + 1) : line_end;

		if (line_end > line_start && line_end[-1] == '\r') line_end--;
		size_t line_len = (size_t)(line_end - line_start);
		if (line_len == 0) continue;

		const char *colon = memchr(line_start, ':', line_len);
		if (!colon) return -1;

		size_t name_len = (size_t)(colon - line_start);
		if (name_len == 0 || name_len >= HW_HDR_NAME_MAX) return -1;

		const char *val_start = colon + 1;
		while (val_start < line_end && (*val_start == ' ' || *val_start == '\t')) val_start++;
		const char *val_end = line_end;
		while (val_end > val_start && (val_end[-1] == ' ' || val_end[-1] == '\t')) val_end--;
		size_t val_len = (size_t)(val_end - val_start);
		if (val_len >= HW_HDR_VAL_MAX) return -1;

		char name[HW_HDR_NAME_MAX];
		char val[HW_HDR_VAL_MAX];
		memcpy(name, line_start, name_len);
		name[name_len] = '\0';
		memcpy(val, val_start, val_len);
		val[val_len] = '\0';

		// Skip hop-by-hop Transfer-Encoding when assembling a complete fixed-length response.
		if (ci_eq(name, "Transfer-Encoding")) continue;

		if (hw_hdr_list_add(hl, name, val) != 0) return -1;
	}
	return 0;
}

// ---- Dispatcher API --------------------------------------------------------------------------

void hw_edge_dispatcher_init(hw_edge_dispatcher *disp) {
	if (!disp) return;
	memset(disp, 0, sizeof(*disp));
	if (pthread_mutex_init(&disp->sites_mu, NULL) == 0) disp->sites_mu_init = 1;
	disp->default_cache_ttl_ms = HW_EDGE_DEFAULT_CACHE_TTL_MS;
	(void)hw_edge_dispatcher_add_acme_forward(disp, "divide.eli.gift", "172.16.5.1", 80);
	(void)hw_edge_dispatcher_add_acme_forward(disp, "91.199.82.174", "172.16.5.48", 80);
}

void hw_edge_dispatcher_set_sites(hw_edge_dispatcher *disp, hw_site_table *sites) {
	if (!disp) return;
	if (sites) atomic_fetch_add(&sites->refs, 1);
	hw_site_table *old = NULL;
	int old_owned = 0;
	if (disp->sites_mu_init) pthread_mutex_lock(&disp->sites_mu);
	old = disp->sites;
	old_owned = disp->owns_sites_ref;
	disp->sites = sites;
	disp->owns_sites_ref = (sites != NULL);
	if (disp->sites_mu_init) pthread_mutex_unlock(&disp->sites_mu);
	if (old && old_owned) hw_site_table_unref(old);
}

void hw_edge_dispatcher_destroy(hw_edge_dispatcher *disp) {
	if (!disp) return;
	hw_edge_dispatcher_set_sites(disp, NULL);
	if (disp->sites_mu_init) {
		pthread_mutex_destroy(&disp->sites_mu);
		disp->sites_mu_init = 0;
	}
}

int hw_edge_dispatcher_add_acme_forward(hw_edge_dispatcher *disp, const char *host, const char *upstream_host,
                                        uint16_t upstream_port) {
	if (!disp || !host || !*host || !upstream_host || !*upstream_host || upstream_port == 0) return -1;

	char norm[128];
	if (normalize_host_header(host, norm, sizeof(norm)) != 0) return -1;
	if (strlen(upstream_host) >= sizeof(disp->acme_forwards[0].upstream_host)) return -1;

	for (size_t i = 0; i < disp->acme_forward_count; i++) {
		if (strcmp(disp->acme_forwards[i].host, norm) == 0) {
			snprintf(disp->acme_forwards[i].upstream_host, sizeof(disp->acme_forwards[i].upstream_host), "%s",
			         upstream_host);
			disp->acme_forwards[i].upstream_port = upstream_port;
			return 0;
		}
	}

	if (disp->acme_forward_count >= HW_EDGE_MAX_ACME_FORWARDS) return -1;
	hw_edge_acme_forward *slot = &disp->acme_forwards[disp->acme_forward_count++];
	snprintf(slot->host, sizeof(slot->host), "%s", norm);
	snprintf(slot->upstream_host, sizeof(slot->upstream_host), "%s", upstream_host);
	slot->upstream_port = upstream_port;
	return 0;
}

const hw_edge_acme_forward *hw_edge_lookup_acme_forward(const hw_edge_dispatcher *disp, const char *host) {
	if (!disp || !host || !*host) return NULL;
	char norm[128];
	if (normalize_host_header(host, norm, sizeof(norm)) != 0) return NULL;

	for (size_t i = 0; i < disp->acme_forward_count; i++) {
		if (strcmp(disp->acme_forwards[i].host, norm) == 0) return &disp->acme_forwards[i];
	}
	return NULL;
}

int hw_edge_handle_http80(hw_edge_dispatcher *disp, const char *host, const char *path, const char *req_uri,
                          char *out_buf, size_t out_cap, size_t *out_len) {
	if (!out_buf || out_cap == 0) return -1;
	if (out_len) *out_len = 0;

	const char *uri = (req_uri && *req_uri) ? req_uri : "/";
	if (!is_valid_http80_uri(uri) || (path && *path && !is_valid_http80_uri(path))) return -1;

	char norm_host[256];
	int has_host = 0;
	if (host && *host) {
		if (normalize_host_header(host, norm_host, sizeof(norm_host)) != 0) return -1;
		has_host = 1;
	} else {
		norm_host[0] = '\0';
	}

	const char *eff_path = (path && *path) ? path : uri;

	// 1. ACME HTTP-01 challenge path.
	if (strncmp(eff_path, ACME_PREFIX, ACME_PREFIX_LEN) == 0) {
		const char *tok_start = eff_path + ACME_PREFIX_LEN;
		const char *q = strchr(tok_start, '?');
		size_t tok_len = q ? (size_t)(q - tok_start) : strlen(tok_start);

		if (disp && (disp->cert_cache || disp->acme) && tok_len > 0 && tok_len < 128) {
			char token[128];
			memcpy(token, tok_start, tok_len);
			token[tok_len] = '\0';

			char key_auth[512];
			int rc = disp->cert_cache ? hw_cert_cache_acme_get(disp->cert_cache, token, key_auth, sizeof(key_auth)) : 0;
			if (rc != 1 && disp->acme) {
				rc = hw_acme_client_challenge_get(disp->acme, token, key_auth, sizeof(key_auth));
			}
			if (rc == 1) {
				size_t body_len = strlen(key_auth);
				int n = snprintf(out_buf, out_cap,
				                 "HTTP/1.1 200 OK\r\n"
				                 "Content-Type: text/plain\r\n"
				                 "X-Content-Type-Options: nosniff\r\n"
				                 "Content-Length: %zu\r\n"
				                 "Connection: close\r\n"
				                 "\r\n"
				                 "%s",
				                 body_len, key_auth);
				if (n < 0 || (size_t)n >= out_cap) return -1;
				if (out_len) *out_len = (size_t)n;
				return 1;
			}
		}

		// Local certbot webroot fallback (/var/lib/abulxt-wisp-acme/.well-known/acme-challenge/<token>).
		if (is_valid_acme_token(tok_start, tok_len)) {
			char tok[128];
			memcpy(tok, tok_start, tok_len);
			tok[tok_len] = '\0';
			int dirfd = open("/var/lib/abulxt-wisp-acme/.well-known/acme-challenge",
			                 O_RDONLY | O_DIRECTORY | O_CLOEXEC);
			if (dirfd >= 0) {
				int fd = openat(dirfd, tok, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
				close(dirfd);
				if (fd >= 0) {
					struct stat st;
					if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
						char key_auth[512];
						ssize_t rr = read(fd, key_auth, sizeof(key_auth) - 1);
						close(fd);
						if (rr >= 0) {
							size_t rlen = (size_t)rr;
							while (rlen > 0 && (key_auth[rlen - 1] == '\r' || key_auth[rlen - 1] == '\n')) rlen--;
							key_auth[rlen] = '\0';
							int n = snprintf(out_buf, out_cap,
							                 "HTTP/1.1 200 OK\r\n"
							                 "Content-Type: text/plain\r\n"
							                 "X-Content-Type-Options: nosniff\r\n"
							                 "Content-Length: %zu\r\n"
							                 "Connection: close\r\n"
							                 "\r\n"
							                 "%s",
							                 rlen, key_auth);
							if (n < 0 || (size_t)n >= out_cap) return -1;
							if (out_len) *out_len = (size_t)n;
							return 1;
						}
					} else {
						close(fd);
					}
				}
			}
		}

		// Not found locally: if host is configured for ACME forwarding, let caller proxy it.
		if (disp && has_host && hw_edge_lookup_acme_forward(disp, norm_host) != NULL) return 0;

		static const char not_found[] = "HTTP/1.1 404 Not Found\r\n"
		                                "Content-Type: text/plain\r\n"
		                                "X-Content-Type-Options: nosniff\r\n"
		                                "Content-Length: 9\r\n"
		                                "Connection: close\r\n"
		                                "\r\n"
		                                "Not Found";
		size_t nf_len = sizeof(not_found) - 1;
		if (nf_len + 1 > out_cap) return -1;
		memcpy(out_buf, not_found, nf_len + 1);
		if (out_len) *out_len = nf_len;
		return 1;
	}

	if (!has_host) return -1;

	// 2. Proxmox host UI redirect (divide.eli.gift -> :8006).
	if (strcmp(norm_host, "divide.eli.gift") == 0) {
		int n = snprintf(out_buf, out_cap,
		                 "HTTP/1.1 301 Moved Permanently\r\n"
		                 "Location: https://divide.eli.gift:8006%s\r\n"
		                 "X-Content-Type-Options: nosniff\r\n"
		                 "Content-Length: 0\r\n"
		                 "Connection: close\r\n"
		                 "\r\n",
		                 uri);
		if (n < 0 || (size_t)n >= out_cap) return -1;
		if (out_len) *out_len = (size_t)n;
		return 1;
	}

	// 3. Default HTTP -> HTTPS permanent redirect.
	int n = snprintf(out_buf, out_cap,
	                 "HTTP/1.1 301 Moved Permanently\r\n"
	                 "Location: https://%s%s\r\n"
	                 "X-Content-Type-Options: nosniff\r\n"
	                 "Content-Length: 0\r\n"
	                 "Connection: close\r\n"
	                 "\r\n",
	                 norm_host, uri);
	if (n < 0 || (size_t)n >= out_cap) return -1;
	if (out_len) *out_len = (size_t)n;
	return 1;
}

int hw_edge_resolve_byod(hw_edge_dispatcher *disp, const char *host, char *out_site, size_t out_site_cap) {
	if (!out_site || out_site_cap == 0) return -1;

	if (disp && disp->byod) {
		if (hw_byod_resolve(disp->byod, host, out_site, out_site_cap) == 0) return 0;
	}

	static const char fallback[] = "fracital";
	if (sizeof(fallback) > out_site_cap) return -1;
	memcpy(out_site, fallback, sizeof(fallback));
	return 0;
}

int hw_edge_resolve_route(hw_edge_dispatcher *disp, const char *host, uint16_t port, const char *req_target,
                          hw_edge_route_result *out) {
	if (!disp || !out) return -1;
	memset(out, 0, sizeof(*out));

	const char *target = (req_target && *req_target) ? req_target : "/";

	if (disp->nginx_cfg) {
		out->nginx_server = hw_nginx_match_server(disp->nginx_cfg, host, port);
		if (out->nginx_server) out->nginx_location = hw_nginx_match_location(out->nginx_server, target);
	}

	hw_site_table *retained_sites = NULL;
	int retained_owned = 0;
	if (disp->sites_mu_init) pthread_mutex_lock(&disp->sites_mu);
	if (disp->sites) {
		retained_sites = disp->sites;
		if (disp->owns_sites_ref) {
			atomic_fetch_add(&retained_sites->refs, 1);
			retained_owned = 1;
		}
	}
	if (disp->sites_mu_init) pthread_mutex_unlock(&disp->sites_mu);

	const hw_site_table *st = retained_sites ? retained_sites : (disp->nginx_cfg ? disp->nginx_cfg->sites : NULL);
	if (st) {
		out->site = hw_site_match_host(st, host);
		if (out->site) out->site_route = hw_site_match_route(out->site, target);
	}

	if (!out->site || out->site->catch_all) {
		if (hw_edge_resolve_byod(disp, host, out->byod_site, sizeof(out->byod_site)) == 0) out->is_byod = 1;
	}

	if (retained_sites && retained_owned) hw_site_table_unref(retained_sites);
	return 0;
}

int hw_edge_prepare_response(hw_edge_dispatcher *disp, const hw_cdn_key *cache_key, int status, const char *raw_headers,
                             const uint8_t *body, size_t body_len, uint8_t *out_buf, size_t out_cap, size_t *out_len) {
	if (!out_buf || out_cap == 0 || status < 100 || status > 599) return -1;
	if (!body && body_len > 0) return -1;
	if (out_len) *out_len = 0;

	hw_hdr_list hl;
	hw_hdr_list_init(&hl);
	if (parse_raw_headers(raw_headers, &hl) != 0) return -1;

	char cl_val[32];
	snprintf(cl_val, sizeof(cl_val), "%zu", body_len);
	if (hw_hdr_list_add(&hl, "Content-Length", cl_val) != 0) return -1;

	// Store cacheable 200 responses into hw_cdn_cache when configured.
	if (disp && disp->cdn && cache_key && cache_key->host && cache_key->path && status == 200) {
		const char *cc_hdr = hdr_list_find(&hl, "Cache-Control");
		const char *set_cookie = hdr_list_find(&hl, "Set-Cookie");
		const char *vary_hdr = hdr_list_find(&hl, "Vary");

		cc_directives cc;
		parse_cache_control(cc_hdr, &cc);

		int cacheable = !set_cookie && !cc.no_store && !cc.is_private && !cc.no_cache && vary_is_cacheable(vary_hdr);
		uint64_t ttl_ms = disp->default_cache_ttl_ms > 0 ? disp->default_cache_ttl_ms : HW_EDGE_DEFAULT_CACHE_TTL_MS;
		if (cc.has_s_maxage) {
			if (cc.s_maxage_s == 0) {
				cacheable = 0;
			} else {
				ttl_ms = cc.s_maxage_s * 1000ULL;
			}
		} else if (cc.has_max_age) {
			if (cc.max_age_s == 0) {
				cacheable = 0;
			} else {
				ttl_ms = cc.max_age_s * 1000ULL;
			}
		}

		if (cacheable) {
			hw_cdn_put_opts opts;
			memset(&opts, 0, sizeof(opts));
			opts.body = body;
			opts.body_len = body_len;
			opts.status = status;
			opts.content_type = hdr_list_find(&hl, "Content-Type");
			opts.content_encoding = hdr_list_find(&hl, "Content-Encoding");
			if (!opts.content_encoding) opts.content_encoding = cache_key->encoding;
			opts.etag = hdr_list_find(&hl, "ETag");

			const char *lm_hdr = hdr_list_find(&hl, "Last-Modified");
			if (lm_hdr) {
				int64_t lm_sec = 0;
				if (hw_http_parse_date(lm_hdr, &lm_sec) == 0) opts.last_modified = lm_sec;
			}

			opts.cache_control = cc_hdr;
			opts.vary = hdr_list_find(&hl, "Vary");
			opts.tags_hdr = hdr_list_find(&hl, "Surrogate-Key");
			if (!opts.tags_hdr) opts.tags_hdr = hdr_list_find(&hl, "Cache-Tag");
			if (!opts.tags_hdr) opts.tags_hdr = hdr_list_find(&hl, "X-Tags");
			opts.ttl_ms = ttl_ms;
			opts.swr_ms = cc.swr_s * 1000ULL;

			(void)hw_cdn_cache_put(disp->cdn, cache_key, &opts);
		}

		if (!hdr_list_find(&hl, "X-Cache")) {
			if (hw_hdr_list_add(&hl, "X-Cache", "MISS") != 0) return -1;
		}
	}

	// Strip internal cache-tagging headers before sending to clients.
	hdr_list_remove(&hl, "Surrogate-Key");
	hdr_list_remove(&hl, "Cache-Tag");
	hdr_list_remove(&hl, "X-Tags");

	int head_n = snprintf((char *)out_buf, out_cap, "HTTP/1.1 %d %s\r\n", status, http_reason_phrase(status));
	if (head_n < 0 || (size_t)head_n >= out_cap) return -1;
	size_t pos = (size_t)head_n;

	size_t hdr_len = 0;
	if (hw_hdr_list_format(&hl, (char *)out_buf + pos, out_cap - pos, &hdr_len) != 0) return -1;
	pos += hdr_len;

	if (pos + 2 + body_len > out_cap) return -1;
	out_buf[pos++] = '\r';
	out_buf[pos++] = '\n';
	if (body_len > 0) {
		memcpy(out_buf + pos, body, body_len);
		pos += body_len;
	}

	if (out_len) *out_len = pos;
	return 0;
}

int hw_edge_lookup_cache(hw_edge_dispatcher *disp, const hw_cdn_key *cache_key, uint8_t *out_buf, size_t out_cap,
                         size_t *out_len) {
	if (!out_buf || out_cap == 0) return -1;
	if (out_len) *out_len = 0;
	if (!disp || !disp->cdn || !cache_key || !cache_key->host || !cache_key->path) return 0;

	enum hw_cdn_status st = HW_CDN_MISS;
	hw_cdn_entry *e = hw_cdn_cache_get(disp->cdn, cache_key, &st);
	if (!e) return 0;
	if (st != HW_CDN_HIT) {
		hw_cdn_entry_unref(e);
		return 0;
	}

	hw_hdr_list hl;
	hw_hdr_list_init(&hl);

	int rc = 0;
	if (e->content_type[0] != '\0') rc |= hw_hdr_list_add(&hl, "Content-Type", e->content_type);
	if (e->content_encoding[0] != '\0' && strcmp(e->content_encoding, "identity") != 0) {
		rc |= hw_hdr_list_add(&hl, "Content-Encoding", e->content_encoding);
	}
	if (e->etag[0] != '\0') rc |= hw_hdr_list_add(&hl, "ETag", e->etag);
	if (e->last_modified > 0) {
		char lm_buf[32];
		if (hw_http_format_date(e->last_modified, lm_buf, sizeof(lm_buf)) == 0) {
			rc |= hw_hdr_list_add(&hl, "Last-Modified", lm_buf);
		}
	}
	if (e->cache_control[0] != '\0') rc |= hw_hdr_list_add(&hl, "Cache-Control", e->cache_control);
	if (e->vary[0] != '\0') rc |= hw_hdr_list_add(&hl, "Vary", e->vary);

	rc |= hw_hdr_list_add(&hl, "X-Cache", "HIT");
	rc |= hw_hdr_list_add(&hl, "X-Cache-Status", hw_cdn_status_str(st));

	char cl_val[32];
	snprintf(cl_val, sizeof(cl_val), "%zu", e->body_len);
	rc |= hw_hdr_list_add(&hl, "Content-Length", cl_val);

	if (rc != 0) {
		hw_cdn_entry_unref(e);
		return -1;
	}

	int status = e->status > 0 ? e->status : 200;
	int head_n = snprintf((char *)out_buf, out_cap, "HTTP/1.1 %d %s\r\n", status, http_reason_phrase(status));
	if (head_n < 0 || (size_t)head_n >= out_cap) {
		hw_cdn_entry_unref(e);
		return -1;
	}
	size_t pos = (size_t)head_n;

	size_t hdr_len = 0;
	if (hw_hdr_list_format(&hl, (char *)out_buf + pos, out_cap - pos, &hdr_len) != 0) {
		hw_cdn_entry_unref(e);
		return -1;
	}
	pos += hdr_len;

	if (pos + 2 + e->body_len > out_cap) {
		hw_cdn_entry_unref(e);
		return -1;
	}
	out_buf[pos++] = '\r';
	out_buf[pos++] = '\n';
	if (e->body_len > 0) {
		memcpy(out_buf + pos, e->body, e->body_len);
		pos += e->body_len;
	}

	hw_cdn_entry_unref(e);
	if (out_len) *out_len = pos;
	return 1;
}
