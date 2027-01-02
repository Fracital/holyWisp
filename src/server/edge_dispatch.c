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

static inline unsigned char ascii_lower(unsigned char c) {
	return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static int ci_eq(const char *a, const char *b) {
	while (*a && *b) {
		if (ascii_lower((unsigned char)*a) != ascii_lower((unsigned char)*b)) return 0;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

static int ci_eq_n(const char *a, size_t a_len, const char *b, size_t b_len) {
	if (a_len != b_len) return 0;
	for (size_t i = 0; i < a_len; i++) {
		if (ascii_lower((unsigned char)a[i]) != ascii_lower((unsigned char)b[i])) return 0;
	}
	return 1;
}

static inline size_t u64_to_dec(uint64_t v, char *out) {
	char tmp[24];
	size_t n = 0;
	do {
		tmp[n++] = (char)('0' + (v % 10u));
		v /= 10u;
	} while (v != 0);
	for (size_t i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
	return n;
}

static inline int hdr_val_crlf_clean(const char *v, size_t len) {
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)v[i];
		if (ch == '\r' || ch == '\n' || ch == '\0') return 0;
	}
	return 1;
}

static inline int append_bytes(uint8_t *out, size_t cap, size_t *pos, const void *src, size_t len) {
	if (cap - *pos < len) return -1;
	if (len > 0) memcpy(out + *pos, src, len);
	*pos += len;
	return 0;
}

static inline int append_hdr_lit(uint8_t *out, size_t cap, size_t *pos, const char *name, size_t nlen, const char *val,
                                 size_t vlen) {
	if (!hdr_val_crlf_clean(val, vlen)) return -1;
	if (cap - *pos < nlen + 2 + vlen + 2) return -1;
	uint8_t *p = out + *pos;
	memcpy(p, name, nlen);
	p += nlen;
	*p++ = ':';
	*p++ = ' ';
	if (vlen > 0) memcpy(p, val, vlen);
	p += vlen;
	*p++ = '\r';
	*p++ = '\n';
	*pos = (size_t)(p - out);
	return 0;
}

static inline int append_status_line(uint8_t *out, size_t cap, size_t *pos, int status, const char *reason,
                                     size_t rlen) {
	// "HTTP/1.1 " (9) + 3 digits + ' ' (1) + reason + "\r\n" (2)
	if (cap - *pos < 15 + rlen) return -1;
	uint8_t *p = out + *pos;
	memcpy(p, "HTTP/1.1 ", 9);
	p += 9;
	*p++ = (uint8_t)('0' + (status / 100));
	*p++ = (uint8_t)('0' + ((status / 10) % 10));
	*p++ = (uint8_t)('0' + (status % 10));
	*p++ = ' ';
	memcpy(p, reason, rlen);
	p += rlen;
	*p++ = '\r';
	*p++ = '\n';
	*pos = (size_t)(p - out);
	return 0;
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

	while (*host == ' ' || *host == '\t') host++;
	if (*host == '\0') return -1;

	// Fast single-pass scan for non-IPv6 hosts: validate characters, lowercase, and locate ':'
	// while also checking for CR/LF anywhere in the input string.
	if (host[0] != '[') {
		size_t out_len = 0;
		size_t i = 0;
		for (;;) {
			unsigned char ch = (unsigned char)host[i];
			if (ch == '\0') break;
			if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '.') {
				if (ch == '.' && i > 0 && host[i - 1] == '.') return -1;
				if (i + 1 >= cap) return -1;
				out[i] = (char)ch;
				i++;
				continue;
			}
			if (ch >= 'A' && ch <= 'Z') {
				if (i + 1 >= cap) return -1;
				out[i] = (char)(ch + ('a' - 'A'));
				i++;
				continue;
			}
			if (ch == ':') {
				out_len = i;
				// Validate optional :port and trailing whitespace (rejecting CR/LF and garbage).
				const char *ps = host + i + 1;
				const char *pe = ps;
				while (*pe >= '0' && *pe <= '9') pe++;
				if (!parse_valid_port(ps, (size_t)(pe - ps))) return -1;
				while (*pe == ' ' || *pe == '\t') pe++;
				if (*pe != '\0') return -1;
				goto trim_dots;
			}
			if (ch == ' ' || ch == '\t') {
				out_len = i;
				const char *pe = host + i;
				while (*pe == ' ' || *pe == '\t') pe++;
				if (*pe != '\0') return -1;
				goto trim_dots;
			}
			return -1;
		}
		out_len = i;
	trim_dots:
		while (out_len > 0 && out[out_len - 1] == '.') out_len--;
		if (out_len == 0 || out_len >= cap) return -1;
		if (out[0] == '.' || out[0] == '-' || out[out_len - 1] == '-') return -1;
		out[out_len] = '\0';
		return 0;
	}

	// Bracketed IPv6 literal path.
	size_t len = 0;
	for (const char *p = host; *p; p++) {
		if (*p == '\r' || *p == '\n') return -1;
		len++;
	}
	while (len > 0 && (host[len - 1] == ' ' || host[len - 1] == '\t')) len--;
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
		out[i] = (char)ascii_lower(ch);
	}
	out[blen - 1] = ']';
	out[blen] = '\0';
	return 0;
}

static const char *http_reason_phrase(int status, size_t *len_out) {
	const char *s = "OK";
	size_t l = 2;
	switch (status) {
	case 200:
		s = "OK";
		l = 2;
		break;
	case 201:
		s = "Created";
		l = 7;
		break;
	case 204:
		s = "No Content";
		l = 10;
		break;
	case 206:
		s = "Partial Content";
		l = 15;
		break;
	case 301:
		s = "Moved Permanently";
		l = 17;
		break;
	case 302:
		s = "Found";
		l = 5;
		break;
	case 304:
		s = "Not Modified";
		l = 12;
		break;
	case 307:
		s = "Temporary Redirect";
		l = 18;
		break;
	case 308:
		s = "Permanent Redirect";
		l = 18;
		break;
	case 400:
		s = "Bad Request";
		l = 11;
		break;
	case 401:
		s = "Unauthorized";
		l = 12;
		break;
	case 403:
		s = "Forbidden";
		l = 9;
		break;
	case 404:
		s = "Not Found";
		l = 9;
		break;
	case 405:
		s = "Method Not Allowed";
		l = 18;
		break;
	case 413:
		s = "Content Too Large";
		l = 17;
		break;
	case 416:
		s = "Range Not Satisfiable";
		l = 21;
		break;
	case 429:
		s = "Too Many Requests";
		l = 17;
		break;
	case 500:
		s = "Internal Server Error";
		l = 21;
		break;
	case 502:
		s = "Bad Gateway";
		l = 11;
		break;
	case 503:
		s = "Service Unavailable";
		l = 19;
		break;
	case 504:
		s = "Gateway Timeout";
		l = 15;
		break;
	default:
		s = "OK";
		l = 2;
		break;
	}
	if (len_out) *len_out = l;
	return s;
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
		if (!ci_eq_n(start, len, "Accept-Encoding", 15) && !ci_eq_n(start, len, "Origin", 6)) return 0;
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

		if (tok_len == 8 && ci_eq_n(tok_start, 8, "no-store", 8)) {
			out->no_store = 1;
		} else if (tok_len == 7 && ci_eq_n(tok_start, 7, "private", 7)) {
			out->is_private = 1;
		} else if (tok_len == 8 && ci_eq_n(tok_start, 8, "no-cache", 8)) {
			out->no_cache = 1;
		} else if (tok_len == 7 && ci_eq_n(tok_start, 7, "max-age", 7) && val_start) {
			uint64_t secs = 0;
			if (parse_u64_digits(val_start, val_len, &secs) == 0) {
				out->has_max_age = 1;
				out->max_age_s = secs;
			}
		} else if (tok_len == 8 && ci_eq_n(tok_start, 8, "s-maxage", 8) && val_start) {
			uint64_t secs = 0;
			if (parse_u64_digits(val_start, val_len, &secs) == 0) {
				out->has_s_maxage = 1;
				out->s_maxage_s = secs;
			}
		} else if (tok_len == 22 && ci_eq_n(tok_start, 22, "stale-while-revalidate", 22) && val_start) {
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
		if (name_len == 17 && ci_eq_n(name, 17, "Transfer-Encoding", 17)) continue;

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
	if (sites) atomic_fetch_add_explicit(&sites->refs, 1, memory_order_relaxed);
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

static const hw_edge_acme_forward *lookup_acme_forward_norm(const hw_edge_dispatcher *disp, const char *norm) {
	for (size_t i = 0; i < disp->acme_forward_count; i++) {
		if (strcmp(disp->acme_forwards[i].host, norm) == 0) return &disp->acme_forwards[i];
	}
	return NULL;
}

const hw_edge_acme_forward *hw_edge_lookup_acme_forward(const hw_edge_dispatcher *disp, const char *host) {
	if (!disp || !host || !*host) return NULL;
	char norm[128];
	if (normalize_host_header(host, norm, sizeof(norm)) != 0) return NULL;
	return lookup_acme_forward_norm(disp, norm);
}

static int format_http80_redirect(const char *prefix, size_t plen, const char *host, size_t hlen, const char *uri,
                                  size_t ulen, char *out_buf, size_t out_cap, size_t *out_len) {
	static const char suffix[] = "\r\nX-Content-Type-Options: nosniff\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
	const size_t slen = sizeof(suffix) - 1;
	size_t total = plen + hlen + ulen + slen;
	if (total + 1 > out_cap) return -1;
	char *p = out_buf;
	memcpy(p, prefix, plen);
	p += plen;
	if (hlen > 0) {
		memcpy(p, host, hlen);
		p += hlen;
	}
	memcpy(p, uri, ulen);
	p += ulen;
	memcpy(p, suffix, slen + 1);
	if (out_len) *out_len = total;
	return 1;
}

static int format_http80_acme_ok(const char *key_auth, size_t body_len, char *out_buf, size_t out_cap,
                                 size_t *out_len) {
	static const char prefix[] =
	    "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nX-Content-Type-Options: nosniff\r\nContent-Length: ";
	static const char mid[] = "\r\nConnection: close\r\n\r\n";
	char cl[24];
	size_t cl_len = u64_to_dec(body_len, cl);
	const size_t plen = sizeof(prefix) - 1;
	const size_t mlen = sizeof(mid) - 1;
	size_t total = plen + cl_len + mlen + body_len;
	if (total + 1 > out_cap) return -1;
	char *p = out_buf;
	memcpy(p, prefix, plen);
	p += plen;
	memcpy(p, cl, cl_len);
	p += cl_len;
	memcpy(p, mid, mlen);
	p += mlen;
	memcpy(p, key_auth, body_len);
	p[body_len] = '\0';
	if (out_len) *out_len = total;
	return 1;
}

int hw_edge_handle_http80(hw_edge_dispatcher *disp, const char *host, const char *path, const char *req_uri,
                          char *out_buf, size_t out_cap, size_t *out_len) {
	if (!out_buf || out_cap == 0) return -1;
	if (out_len) *out_len = 0;

	const char *uri = (req_uri && *req_uri) ? req_uri : "/";
	if (!is_valid_http80_uri(uri)) return -1;
	if (path && *path && path != uri && !is_valid_http80_uri(path)) return -1;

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
				return format_http80_acme_ok(key_auth, strlen(key_auth), out_buf, out_cap, out_len);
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
							return format_http80_acme_ok(key_auth, rlen, out_buf, out_cap, out_len);
						}
					} else {
						close(fd);
					}
				}
			}
		}

		// Not found locally: if host is configured for ACME forwarding, let caller proxy it.
		if (disp && has_host && lookup_acme_forward_norm(disp, norm_host) != NULL) return 0;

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

	size_t ulen = strlen(uri);
	size_t hlen = strlen(norm_host);

	// 2. Proxmox host UI redirect (divide.eli.gift -> :8006).
	if (hlen == 15 && memcmp(norm_host, "divide.eli.gift", 15) == 0) {
		static const char p_div[] = "HTTP/1.1 301 Moved Permanently\r\nLocation: https://divide.eli.gift:8006";
		return format_http80_redirect(p_div, sizeof(p_div) - 1, NULL, 0, uri, ulen, out_buf, out_cap, out_len);
	}

	// 3. Default HTTP -> HTTPS permanent redirect.
	static const char p_def[] = "HTTP/1.1 301 Moved Permanently\r\nLocation: https://";
	return format_http80_redirect(p_def, sizeof(p_def) - 1, norm_host, hlen, uri, ulen, out_buf, out_cap, out_len);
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
	out->nginx_server = NULL;
	out->nginx_location = NULL;
	out->site = NULL;
	out->site_route = NULL;
	out->is_byod = 0;
	out->byod_site[0] = '\0';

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
			atomic_fetch_add_explicit(&retained_sites->refs, 1, memory_order_relaxed);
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

	char cl_val[24];
	size_t cl_len = u64_to_dec(body_len, cl_val);
	cl_val[cl_len] = '\0';
	if (hw_hdr_list_add(&hl, "Content-Length", cl_val) != 0) return -1;

	// Store cacheable 200 responses into hw_cdn_cache when configured.
	if (disp && disp->cdn && cache_key && cache_key->host && cache_key->path && status == 200) {
		const char *cc_hdr = NULL;
		const char *set_cookie = NULL;
		const char *vary_hdr = NULL;
		const char *content_type = NULL;
		const char *content_encoding = NULL;
		const char *etag = NULL;
		const char *lm_hdr = NULL;
		const char *surrogate_key = NULL;
		const char *cache_tag = NULL;
		const char *x_tags = NULL;
		const char *x_cache = NULL;

		for (size_t i = 0; i < hl.count; i++) {
			const char *nm = hl.items[i].name;
			const char *vl = hl.items[i].value;
			unsigned char c0 = ascii_lower((unsigned char)nm[0]);
			switch (c0) {
			case 'c':
				if (ci_eq(nm, "Cache-Control")) cc_hdr = vl;
				else if (ci_eq(nm, "Content-Type")) content_type = vl;
				else if (ci_eq(nm, "Content-Encoding")) content_encoding = vl;
				else if (ci_eq(nm, "Cache-Tag")) cache_tag = vl;
				break;
			case 'e':
				if (ci_eq(nm, "ETag")) etag = vl;
				break;
			case 'l':
				if (ci_eq(nm, "Last-Modified")) lm_hdr = vl;
				break;
			case 's':
				if (ci_eq(nm, "Set-Cookie")) set_cookie = vl;
				else if (ci_eq(nm, "Surrogate-Key")) surrogate_key = vl;
				break;
			case 'v':
				if (ci_eq(nm, "Vary")) vary_hdr = vl;
				break;
			case 'x':
				if (ci_eq(nm, "X-Tags")) x_tags = vl;
				else if (ci_eq(nm, "X-Cache")) x_cache = vl;
				break;
			default:
				break;
			}
		}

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
			opts.content_type = content_type;
			opts.content_encoding = content_encoding ? content_encoding : cache_key->encoding;
			opts.etag = etag;
			if (lm_hdr) {
				int64_t lm_sec = 0;
				if (hw_http_parse_date(lm_hdr, &lm_sec) == 0) opts.last_modified = lm_sec;
			}
			opts.cache_control = cc_hdr;
			opts.vary = vary_hdr;
			opts.tags_hdr = surrogate_key ? surrogate_key : (cache_tag ? cache_tag : x_tags);
			opts.ttl_ms = ttl_ms;
			opts.swr_ms = cc.swr_s * 1000ULL;

			(void)hw_cdn_cache_put(disp->cdn, cache_key, &opts);
		}

		if (!x_cache) {
			if (hw_hdr_list_add(&hl, "X-Cache", "MISS") != 0) return -1;
		}
	}

	// Strip internal cache-tagging headers before sending to clients in one pass.
	{
		size_t w = 0;
		for (size_t i = 0; i < hl.count; i++) {
			const char *nm = hl.items[i].name;
			unsigned char c0 = ascii_lower((unsigned char)nm[0]);
			if ((c0 == 's' && ci_eq(nm, "Surrogate-Key")) || (c0 == 'c' && ci_eq(nm, "Cache-Tag")) ||
			    (c0 == 'x' && ci_eq(nm, "X-Tags"))) {
				continue;
			}
			if (w != i) hl.items[w] = hl.items[i];
			w++;
		}
		hl.count = w;
	}

	size_t rlen = 0;
	const char *reason = http_reason_phrase(status, &rlen);
	size_t pos = 0;
	if (append_status_line(out_buf, out_cap, &pos, status, reason, rlen) != 0) return -1;

	size_t hdr_len = 0;
	if (hw_hdr_list_format(&hl, (char *)out_buf + pos, out_cap - pos, &hdr_len) != 0) return -1;
	pos += hdr_len;

	if (out_cap - pos < 2 || out_cap - pos - 2 < body_len) return -1;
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

	// Format known, normalized CDN metadata headers directly into out_buf without allocating
	// a 267 KB hw_hdr_list or running deduplication scans / snprintf.
	int status = e->status > 0 ? e->status : 200;
	size_t rlen = 0;
	const char *reason = http_reason_phrase(status, &rlen);
	size_t pos = 0;
	int rc = append_status_line(out_buf, out_cap, &pos, status, reason, rlen);

	if (rc == 0 && e->content_type[0] != '\0') {
		rc = append_hdr_lit(out_buf, out_cap, &pos, "Content-Type", 12, e->content_type, strlen(e->content_type));
	}
	if (rc == 0 && e->content_encoding[0] != '\0' && strcmp(e->content_encoding, "identity") != 0) {
		rc = append_hdr_lit(out_buf, out_cap, &pos, "Content-Encoding", 16, e->content_encoding,
		                    strlen(e->content_encoding));
	}
	if (rc == 0 && e->etag[0] != '\0') {
		rc = append_hdr_lit(out_buf, out_cap, &pos, "ETag", 4, e->etag, strlen(e->etag));
	}
	if (rc == 0 && e->last_modified > 0) {
		char lm_buf[32];
		if (hw_http_format_date(e->last_modified, lm_buf, sizeof(lm_buf)) == 0) {
			rc = append_hdr_lit(out_buf, out_cap, &pos, "Last-Modified", 13, lm_buf, strlen(lm_buf));
		}
	}
	if (rc == 0 && e->cache_control[0] != '\0') {
		rc = append_hdr_lit(out_buf, out_cap, &pos, "Cache-Control", 13, e->cache_control, strlen(e->cache_control));
	}
	if (rc == 0 && e->vary[0] != '\0') {
		rc = append_hdr_lit(out_buf, out_cap, &pos, "Vary", 4, e->vary, strlen(e->vary));
	}
	if (rc == 0) {
		static const char xcache_line[] = "X-Cache: HIT\r\nX-Cache-Status: HIT\r\nContent-Length: ";
		rc = append_bytes(out_buf, out_cap, &pos, xcache_line, sizeof(xcache_line) - 1);
	}
	if (rc == 0) {
		char cl_val[24];
		size_t cl_len = u64_to_dec(e->body_len, cl_val);
		rc = append_bytes(out_buf, out_cap, &pos, cl_val, cl_len);
	}
	if (rc == 0) {
		if (out_cap - pos < 4 || out_cap - pos - 4 < e->body_len) {
			rc = -1;
		} else {
			out_buf[pos++] = '\r';
			out_buf[pos++] = '\n';
			out_buf[pos++] = '\r';
			out_buf[pos++] = '\n';
			if (e->body_len > 0) {
				memcpy(out_buf + pos, e->body, e->body_len);
				pos += e->body_len;
			}
		}
	}

	hw_cdn_entry_unref(e);
	if (rc != 0) return -1;
	if (out_len) *out_len = pos;
	return 1;
}
