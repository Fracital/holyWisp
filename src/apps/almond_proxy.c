/*
 * apps/almond_proxy.c - Native C11 port of the Almond dev HTTPS/WS CONNECT proxy
 * (`use almond_proxy;`).
 *
 * Implements HW_APP_ABI_VERSION 1 (include/holywisp/app.h) with 1:1 parity to
 * /opt/almond-vpn/almond-dev-proxy.mjs:
 *   - Fail-closed startup: refuses to init without ALMOND_VPN_TOKEN and/or
 *     ALMOND_DEV_EMAILS / ALMOND_DEV_USER_IDS (via env or host->arg key=value pairs).
 *   - Static token auth (constant-time via hw_ct_equal) supporting both Basic and Bearer.
 *   - Fracital /api/me account allowlist verification (email/user-ID) with 512-entry
 *     SHA-256-keyed TTL cache (5 min allow / 15 s deny) and optional connect-host override.
 *   - SSRF protection blocking private, loopback, link-local, CGNAT, multicast, and
 *     IPv4-mapped IPv6 targets unless ALLOW_PRIVATE_TARGETS=1.
 *   - GET /healthz -> 200 "ok\n", 407 Proxy-Authenticate challenges, CONNECT & forward
 *     HTTP/HTTPS proxy handling, and /tunnel WebSocket-to-TCP relay.
 */
#include "holywisp/aead.h"
#include "holywisp/app.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sha256.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>

#ifdef HW_HAVE_OPENSSL
#include <openssl/err.h>
#include <openssl/ssl.h>
#endif

#define AP_DEFAULT_AUTH_HOST  "https://fracit.al"
#define AP_AUTH_CACHE_MAX     512u
#define AP_AUTH_ALLOW_TTL_MS  (5LL * 60LL * 1000LL)
#define AP_AUTH_DENY_TTL_MS   (15LL * 1000LL)
#define AP_AUTH_TIMEOUT_MS    6000
#define AP_AUTH_MAX_BODY      (64u * 1024u)
#define AP_MAX_ALLOW_LIST     64
#define AP_WS_MAX_FRAME_CHUNK (32u * 1024u)
#define AP_PROXY_MAX_BODY     (4u * 1024u * 1024u)

typedef struct ap_cache_entry {
	uint8_t key[HW_SHA256_LEN];
	int allowed;
	int64_t expires_ms;
	int used;
} ap_cache_entry;

typedef struct ap_state {
	char static_token[512];
	size_t static_token_len;
	char auth_host[512];
	char auth_connect_host[256];
	char dev_emails[AP_MAX_ALLOW_LIST][256];
	size_t dev_email_count;
	char dev_user_ids[AP_MAX_ALLOW_LIST][128];
	size_t dev_user_id_count;
	int allow_private_targets;
	uint64_t (*now_ms_fn)(void *ud);
	int64_t (*wall_sec_fn)(void *ud);
	void *clock_ud;
	pthread_mutex_t cache_mu;
	ap_cache_entry cache[AP_AUTH_CACHE_MAX];
	int64_t started_ms;
	_Atomic uint64_t requests_total;
	_Atomic uint64_t connect_total;
	_Atomic uint64_t ws_tunnel_total;
	_Atomic uint64_t auth_cache_hits;
	_Atomic uint64_t auth_cache_misses;
	_Atomic uint64_t ssrf_blocked_total;
	_Atomic uint64_t auth_denied_total;
} ap_state;

typedef struct ap_ws_tunnel {
	hw_app_ws_conn *conn;
	int upstream_fd;
	volatile int closed;
	pthread_t reader;
	int reader_started;
} ap_ws_tunnel;

static int64_t ap_now_ms(const ap_state *st) {
	if (st && st->now_ms_fn) return (int64_t)st->now_ms_fn(st->clock_ud);
	if (st && st->wall_sec_fn) return st->wall_sec_fn(st->clock_ud) * 1000LL;
	return (int64_t)hw_now_ms();
}

/* ---- String / encoding helpers ------------------------------------------------------------- */

static void trim_copy(const char *src, size_t len, char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	size_t s = 0, e = len;
	while (s < e && isspace((unsigned char)src[s])) s++;
	while (e > s && isspace((unsigned char)src[e - 1])) e--;
	size_t n = e - s;
	if (n >= cap) n = cap - 1;
	if (n > 0) memcpy(dst, src + s, n);
	dst[n] = '\0';
}

static void lower_str(char *s) {
	for (; s && *s; s++) *s = (char)tolower((unsigned char)*s);
}

static void strip_trailing_slashes(char *s) {
	size_t n = strlen(s);
	while (n > 0 && s[n - 1] == '/') s[--n] = '\0';
}

static void strip_brackets(char *s) {
	size_t n = strlen(s);
	if (n >= 2 && s[0] == '[' && s[n - 1] == ']') {
		memmove(s, s + 1, n - 2);
		s[n - 2] = '\0';
	}
}

static void parse_csv_list(const char *csv, char *out_base, size_t stride, size_t max_items, size_t *out_count,
                           int lowercase) {
	*out_count = 0;
	if (!csv || !*csv) return;
	const char *p = csv;
	while (*p && *out_count < max_items) {
		const char *comma = strchr(p, ',');
		size_t len = comma ? (size_t)(comma - p) : strlen(p);
		char *dst = out_base + (*out_count) * stride;
		trim_copy(p, len, dst, stride);
		if (dst[0]) {
			if (lowercase) lower_str(dst);
			(*out_count)++;
		}
		if (!comma) break;
		p = comma + 1;
	}
}

static void parse_arg_kv(const char *arg, const char *key, char *out, size_t cap) {
	if (!arg || !key || !out || cap == 0) return;
	size_t klen = strlen(key);
	const char *p = arg;
	while (*p) {
		while (*p && (isspace((unsigned char)*p) || *p == ';' || *p == ',')) p++;
		if (!*p) break;
		const char *eq = strchr(p, '=');
		const char *end = p;
		while (*end && !isspace((unsigned char)*end) && *end != ';') end++;
		if (eq && eq < end && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
			trim_copy(eq + 1, (size_t)(end - (eq + 1)), out, cap);
			return;
		}
		p = end;
	}
}

static int b64_val(unsigned char c) {
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

static size_t base64_decode_str(const char *in, char *out, size_t out_cap) {
	if (!in || !out || out_cap == 0) return 0;
	size_t o = 0;
	int val = 0;
	int valb = -8;
	for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
		if (isspace(*p)) continue;
		if (*p == '=') break;
		int d = b64_val(*p);
		if (d < 0) break;
		val = (val << 6) + d;
		valb += 6;
		if (valb >= 0) {
			if (o + 1 < out_cap) out[o++] = (char)((val >> valb) & 0xff);
			valb -= 8;
		}
	}
	out[o] = '\0';
	return o;
}

static const int8_t AP_HEX_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
    -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static int url_decode_param(const char *query, const char *name, char *out, size_t cap) {
	if (!query || !name || !out || cap == 0) return 0;
	size_t nlen = strlen(name);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t plen = amp ? (size_t)(amp - p) : strlen(p);
		if (plen > nlen && strncmp(p, name, nlen) == 0 && p[nlen] == '=') {
			const char *v = p + nlen + 1;
			size_t vlen = plen - nlen - 1;
			size_t o = 0;
			for (size_t i = 0; i < vlen && o + 1 < cap; i++) {
				if (v[i] == '%' && i + 2 < vlen) {
					int hi = (int)AP_HEX_VAL[(unsigned char)v[i + 1]];
					int lo = (int)AP_HEX_VAL[(unsigned char)v[i + 2]];
					if ((hi | lo) >= 0) {
						out[o++] = (char)((hi << 4) | lo);
						i += 2;
						continue;
					}
				} else if (v[i] == '+') {
					out[o++] = ' ';
					continue;
				}
				out[o++] = v[i];
			}
			out[o] = '\0';
			return 1;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static const char *req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	unsigned char n0 = (unsigned char)name[0];
	unsigned char nl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (!hn) continue;
		unsigned char h0 = (unsigned char)hn[0];
		if (h0 >= 'A' && h0 <= 'Z') h0 = (unsigned char)(h0 + 32);
		if (h0 == nl && strcasecmp(hn, name) == 0) return req->headers[i].value;
	}
	return NULL;
}

/* ---- URL & authority parsing --------------------------------------------------------------- */

typedef struct ap_url {
	int is_https;
	char host[256];     /* unbracketed hostname or IP */
	char host_hdr[272]; /* host[:port] as seen in URL */
	int port;
	char path[1024]; /* pathname + ?search */
} ap_url;

static int parse_url(const char *raw, ap_url *out) {
	if (!raw || !out) return -1;
	memset(out, 0, sizeof(*out));
	const char *p = NULL;
	if (strncasecmp(raw, "https://", 8) == 0) {
		out->is_https = 1;
		out->port = 443;
		p = raw + 8;
	} else if (strncasecmp(raw, "http://", 7) == 0) {
		out->is_https = 0;
		out->port = 80;
		p = raw + 7;
	} else {
		return -1;
	}
	const char *slash = strchr(p, '/');
	const char *qmark = strchr(p, '?');
	const char *auth_end = p + strlen(p);
	if (slash && slash < auth_end) auth_end = slash;
	if (qmark && qmark < auth_end) auth_end = qmark;
	size_t auth_len = (size_t)(auth_end - p);
	if (auth_len == 0 || auth_len >= sizeof(out->host_hdr)) return -1;
	memcpy(out->host_hdr, p, auth_len);
	out->host_hdr[auth_len] = '\0';

	if (out->host_hdr[0] == '[') {
		const char *rb = strchr(out->host_hdr, ']');
		if (!rb) return -1;
		size_t hlen = (size_t)(rb - (out->host_hdr + 1));
		if (hlen == 0 || hlen >= sizeof(out->host)) return -1;
		memcpy(out->host, out->host_hdr + 1, hlen);
		out->host[hlen] = '\0';
		if (rb[1] == ':') {
			char *end = NULL;
			long pr = strtol(rb + 2, &end, 10);
			if (end == rb + 2 || *end != '\0' || pr < 1 || pr > 65535) return -1;
			out->port = (int)pr;
		} else if (rb[1] != '\0') {
			return -1;
		}
	} else {
		const char *colon = strrchr(out->host_hdr, ':');
		if (colon) {
			size_t hlen = (size_t)(colon - out->host_hdr);
			if (hlen == 0 || hlen >= sizeof(out->host)) return -1;
			memcpy(out->host, out->host_hdr, hlen);
			out->host[hlen] = '\0';
			char *end = NULL;
			long pr = strtol(colon + 1, &end, 10);
			if (end == colon + 1 || *end != '\0' || pr < 1 || pr > 65535) return -1;
			out->port = (int)pr;
		} else {
			if (auth_len >= sizeof(out->host)) return -1;
			memcpy(out->host, out->host_hdr, auth_len);
			out->host[auth_len] = '\0';
		}
	}
	if (*auth_end == '/') {
		snprintf(out->path, sizeof(out->path), "%s", auth_end);
	} else if (*auth_end == '?') {
		snprintf(out->path, sizeof(out->path), "/%s", auth_end);
	} else {
		snprintf(out->path, sizeof(out->path), "/");
	}
	return 0;
}

static int parse_connect_authority(const char *raw_target, char *host_out, size_t host_cap, int *port_out) {
	if (!raw_target || !host_out || host_cap == 0 || !port_out) return 0;
	char target[300];
	trim_copy(raw_target, strlen(raw_target), target, sizeof(target));
	if (!target[0]) return 0;
	if (target[0] == '[') {
		const char *end = strchr(target, ']');
		if (!end || end[1] != ':') return 0;
		size_t hlen = (size_t)(end - (target + 1));
		if (hlen == 0 || hlen >= host_cap) return 0;
		char *pend = NULL;
		long port = strtol(end + 2, &pend, 10);
		if (pend == end + 2 || *pend != '\0' || port < 1 || port > 65535) return 0;
		memcpy(host_out, target + 1, hlen);
		host_out[hlen] = '\0';
		*port_out = (int)port;
		return 1;
	}
	const char *colon = strrchr(target, ':');
	if (!colon || colon == target) return 0;
	char *pend = NULL;
	long port = strtol(colon + 1, &pend, 10);
	if (pend == colon + 1 || *pend != '\0' || port < 1 || port > 65535) return 0;
	size_t hlen = (size_t)(colon - target);
	if (hlen == 0 || hlen >= host_cap) return 0;
	memcpy(host_out, target, hlen);
	host_out[hlen] = '\0';
	*port_out = (int)port;
	return 1;
}

/* ---- SSRF IP filtering (1:1 parity with almond-dev-proxy.mjs) ------------------------------ */

static int is_blocked_ipv4_bytes(const uint8_t b[4]) {
	uint8_t a = b[0], c = b[1];
	if (a == 0 || a == 10 || a == 127) return 1;
	if (a == 169 && c == 254) return 1;
	if (a == 172 && c >= 16 && c <= 31) return 1;
	if (a == 192 && c == 168) return 1;
	if (a == 100 && c >= 64 && c <= 127) return 1;
	if (a >= 224) return 1;
	return 0;
}

static int is_blocked_ipv6_bytes(const uint8_t b[16]) {
	/* :: or ::1 */
	int all_zero_15 = 1;
	for (int i = 0; i < 15; i++) {
		if (b[i] != 0) {
			all_zero_15 = 0;
			break;
		}
	}
	if (all_zero_15 && (b[15] == 0 || b[15] == 1)) return 1;
	/* ::ffff:0:0/96 IPv4-mapped */
	int is_v4mapped = 1;
	for (int i = 0; i < 10; i++) {
		if (b[i] != 0) {
			is_v4mapped = 0;
			break;
		}
	}
	if (is_v4mapped && b[10] == 0xff && b[11] == 0xff) {
		return is_blocked_ipv4_bytes(b + 12);
	}
	/* fc00::/7 */
	if ((b[0] & 0xfe) == 0xfc) return 1;
	/* fe80::/10 */
	if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) return 1;
	/* ff00::/8 */
	if (b[0] == 0xff) return 1;
	return 0;
}

/* Returns: 0 = ok, -1 = blocked (403), -2 = dns/invalid (502). */
static int resolve_safe_target(const ap_state *st, const char *hostname, char *addr_out, size_t addr_cap,
                               int *family_out) {
	if (!hostname || !*hostname) return -2;
	char clean[256];
	trim_copy(hostname, strlen(hostname), clean, sizeof(clean));
	strip_brackets(clean);
	if (!clean[0]) return -2;

	struct in_addr a4;
	if (inet_pton(AF_INET, clean, &a4) == 1) {
		if (!(st && st->allow_private_targets) && is_blocked_ipv4_bytes((const uint8_t *)&a4.s_addr)) return -1;
		snprintf(addr_out, addr_cap, "%s", clean);
		if (family_out) *family_out = AF_INET;
		return 0;
	}
	struct in6_addr a6;
	if (inet_pton(AF_INET6, clean, &a6) == 1) {
		if (!(st && st->allow_private_targets) && is_blocked_ipv6_bytes(a6.s6_addr)) return -1;
		snprintf(addr_out, addr_cap, "%s", clean);
		if (family_out) *family_out = AF_INET6;
		return 0;
	}

	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	struct addrinfo *res = NULL;
	if (getaddrinfo(clean, NULL, &hints, &res) != 0 || !res) return -2;

	int allow_priv = (st && st->allow_private_targets);
	int first_set = 0;
	int rc = 0;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		if (ai->ai_family == AF_INET) {
			struct sockaddr_in *sin = (struct sockaddr_in *)ai->ai_addr;
			if (!allow_priv && is_blocked_ipv4_bytes((const uint8_t *)&sin->sin_addr.s_addr)) {
				rc = -1;
				break;
			}
			if (!first_set) {
				inet_ntop(AF_INET, &sin->sin_addr, addr_out, (socklen_t)addr_cap);
				if (family_out) *family_out = AF_INET;
				first_set = 1;
			}
		} else if (ai->ai_family == AF_INET6) {
			struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *)ai->ai_addr;
			if (!allow_priv && is_blocked_ipv6_bytes(sin6->sin6_addr.s6_addr)) {
				rc = -1;
				break;
			}
			if (!first_set) {
				inet_ntop(AF_INET6, &sin6->sin6_addr, addr_out, (socklen_t)addr_cap);
				if (family_out) *family_out = AF_INET6;
				first_set = 1;
			}
		}
	}
	freeaddrinfo(res);
	if (rc != 0) return rc;
	return first_set ? 0 : -2;
}

/* ---- Minimal JSON field extraction for Fracital /api/me ------------------------------------ */

static int json_skip_ws_str(const char **pp, const char *end) {
	while (*pp < end && isspace((unsigned char)**pp)) (*pp)++;
	return *pp < end;
}

static int json_read_string(const char **pp, const char *end, char *out, size_t cap) {
	if (!json_skip_ws_str(pp, end) || **pp != '"') return -1;
	(*pp)++;
	size_t o = 0;
	if (out && cap > 0) out[0] = '\0';
	while (*pp < end) {
		unsigned char c = (unsigned char)*(*pp)++;
		if (c == '"') return 0;
		if (c == '\\' && *pp < end) {
			char e = *(*pp)++;
			if (out && cap > 0 && o + 1 < cap) {
				if (e == 'n')
					out[o++] = '\n';
				else if (e == 'r')
					out[o++] = '\r';
				else if (e == 't')
					out[o++] = '\t';
				else
					out[o++] = e;
				out[o] = '\0';
			}
			continue;
		}
		if (out && cap > 0 && o + 1 < cap) {
			out[o++] = (char)c;
			out[o] = '\0';
		}
	}
	return -1;
}

/* Find a simple string/number field inside a JSON object slice [p, end). */
static int json_find_scalar(const char *obj, const char *end, const char *key, char *out, size_t cap) {
	const char *p = obj;
	if (!json_skip_ws_str(&p, end) || *p != '{') return 0;
	p++;
	while (json_skip_ws_str(&p, end) && *p != '}') {
		char k[128];
		if (json_read_string(&p, end, k, sizeof(k)) != 0) return 0;
		if (!json_skip_ws_str(&p, end) || *p != ':') return 0;
		p++;
		if (!json_skip_ws_str(&p, end)) return 0;
		if (strcmp(k, key) == 0) {
			if (*p == '"') {
				return json_read_string(&p, end, out, cap) == 0;
			}
			if (*p == '-' || isdigit((unsigned char)*p)) {
				size_t o = 0;
				while (p < end && (isdigit((unsigned char)*p) || *p == '-')) {
					if (o + 1 < cap) out[o++] = *p;
					p++;
				}
				if (cap > 0) out[o] = '\0';
				return o > 0;
			}
			return 0;
		}
		/* Skip value */
		if (*p == '"') {
			if (json_read_string(&p, end, NULL, 0) != 0) return 0;
		} else if (*p == '{' || *p == '[') {
			int depth = 1;
			char open = *p++, close = (open == '{') ? '}' : ']';
			while (p < end && depth > 0) {
				if (*p == '"') {
					if (json_read_string(&p, end, NULL, 0) != 0) return 0;
					continue;
				}
				if (*p == open)
					depth++;
				else if (*p == close)
					depth--;
				p++;
			}
		} else {
			while (p < end && *p != ',' && *p != '}') p++;
		}
		if (json_skip_ws_str(&p, end) && *p == ',') p++;
	}
	return 0;
}

static int json_find_object_slice(const char *obj, const char *end, const char *key, const char **out_start,
                                  const char **out_end) {
	const char *p = obj;
	if (!json_skip_ws_str(&p, end) || *p != '{') return 0;
	p++;
	while (json_skip_ws_str(&p, end) && *p != '}') {
		char k[128];
		if (json_read_string(&p, end, k, sizeof(k)) != 0) return 0;
		if (!json_skip_ws_str(&p, end) || *p != ':') return 0;
		p++;
		if (!json_skip_ws_str(&p, end)) return 0;
		if (*p == '{') {
			const char *s = p;
			int depth = 1;
			p++;
			while (p < end && depth > 0) {
				if (*p == '"') {
					if (json_read_string(&p, end, NULL, 0) != 0) return 0;
					continue;
				}
				if (*p == '{')
					depth++;
				else if (*p == '}')
					depth--;
				p++;
			}
			if (depth == 0 && strcmp(k, key) == 0) {
				*out_start = s;
				*out_end = p;
				return 1;
			}
		} else if (*p == '"') {
			if (json_read_string(&p, end, NULL, 0) != 0) return 0;
		} else if (*p == '[') {
			int depth = 1;
			p++;
			while (p < end && depth > 0) {
				if (*p == '"') {
					if (json_read_string(&p, end, NULL, 0) != 0) return 0;
					continue;
				}
				if (*p == '[')
					depth++;
				else if (*p == ']')
					depth--;
				p++;
			}
		} else {
			while (p < end && *p != ',' && *p != '}') p++;
		}
		if (json_skip_ws_str(&p, end) && *p == ',') p++;
	}
	return 0;
}

static int check_fracital_me_body(const ap_state *st, const char *body, size_t body_len) {
	const char *root = body;
	const char *end = body + body_len;
	const char *user_s = NULL, *user_e = NULL;
	if (!json_find_object_slice(root, end, "user", &user_s, &user_e)) {
		const char *data_s = NULL, *data_e = NULL;
		if (json_find_object_slice(root, end, "data", &data_s, &data_e)) {
			if (!json_find_object_slice(data_s, data_e, "user", &user_s, &user_e)) {
				user_s = root;
				user_e = end;
			}
		} else {
			user_s = root;
			user_e = end;
		}
	}

	char email[256] = "";
	if (json_find_scalar(user_s, user_e, "email", email, sizeof(email))) {
		char norm[256];
		trim_copy(email, strlen(email), norm, sizeof(norm));
		lower_str(norm);
		for (size_t i = 0; i < st->dev_email_count; i++) {
			if (strcmp(st->dev_emails[i], norm) == 0) return 1;
		}
	}

	static const char *const k_uid_keys[] = {"id", "_id", "user_id", "userId", "sub"};
	for (size_t k = 0; k < HW_ARRAY_LEN(k_uid_keys); k++) {
		char uid[128] = "";
		if (json_find_scalar(user_s, user_e, k_uid_keys[k], uid, sizeof(uid))) {
			char norm[128];
			trim_copy(uid, strlen(uid), norm, sizeof(norm));
			if (!norm[0]) continue;
			for (size_t i = 0; i < st->dev_user_id_count; i++) {
				if (strcmp(st->dev_user_ids[i], norm) == 0) return 1;
			}
		}
	}
	return 0;
}

/* ---- TCP / TLS upstream helpers ------------------------------------------------------------ */

static int connect_tcp(const char *host, int port, int timeout_ms) {
	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%d", port);
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	struct addrinfo *res = NULL;
	if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) return -1;

	int fd = -1;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (fd < 0) continue;
		int flags = fcntl(fd, F_GETFL, 0);
		if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
		int rc = connect(fd, ai->ai_addr, ai->ai_addrlen);
		if (rc == 0) {
			if (flags >= 0) fcntl(fd, F_SETFL, flags);
			break;
		}
		if (errno == EINPROGRESS) {
			struct pollfd pfd = {fd, POLLOUT, 0};
			int pr = poll(&pfd, 1, timeout_ms > 0 ? timeout_ms : 6000);
			if (pr > 0) {
				int so_err = 0;
				socklen_t len = sizeof(so_err);
				if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &len) == 0 && so_err == 0) {
					if (flags >= 0) fcntl(fd, F_SETFL, flags);
					break;
				}
			}
		}
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	if (fd >= 0 && timeout_ms > 0) {
		struct timeval tv;
		tv.tv_sec = timeout_ms / 1000;
		tv.tv_usec = (timeout_ms % 1000) * 1000;
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	}
	return fd;
}

static int fetch_http_simple(const ap_url *u, const char *connect_host, const char *method, const char *extra_hdrs,
                             const uint8_t *req_body, size_t req_body_len, int timeout_ms, size_t max_body,
                             int *status_out, char *ctype_out, size_t ctype_cap, uint8_t **body_out,
                             size_t *body_len_out) {
	const char *target_host = (connect_host && *connect_host) ? connect_host : u->host;
	int fd = connect_tcp(target_host, u->port, timeout_ms);
	if (fd < 0) return -1;

#ifdef HW_HAVE_OPENSSL
	SSL_CTX *ctx = NULL;
	SSL *ssl = NULL;
#endif
	int rc = -1;
	char req_hdr_buf[4096];
	int hlen = snprintf(req_hdr_buf, sizeof(req_hdr_buf),
	                    "%s %s HTTP/1.1\r\n"
	                    "Host: %s\r\n"
	                    "Connection: close\r\n"
	                    "%s"
	                    "%s",
	                    method, u->path, u->host_hdr, extra_hdrs ? extra_hdrs : "", req_body_len > 0 ? "" : "\r\n");
	if (hlen < 0 || (size_t)hlen >= sizeof(req_hdr_buf)) goto done;
	if (req_body_len > 0) {
		int cl = snprintf(req_hdr_buf + hlen, sizeof(req_hdr_buf) - (size_t)hlen, "Content-Length: %zu\r\n\r\n",
		                  req_body_len);
		if (cl < 0 || (size_t)hlen + (size_t)cl >= sizeof(req_hdr_buf)) goto done;
		hlen += cl;
	}

	if (u->is_https) {
#ifdef HW_HAVE_OPENSSL
		ctx = SSL_CTX_new(TLS_client_method());
		if (!ctx) goto done;
		SSL_CTX_set_default_verify_paths(ctx);
		SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
		ssl = SSL_new(ctx);
		if (!ssl) goto done;
		SSL_set_tlsext_host_name(ssl, u->host);
		SSL_set_fd(ssl, fd);
		if (SSL_connect(ssl) != 1) goto done;
		if (SSL_write(ssl, req_hdr_buf, hlen) <= 0) goto done;
		if (req_body_len > 0 && SSL_write(ssl, req_body, (int)req_body_len) <= 0) goto done;
#else
		goto done;
#endif
	} else {
		if (send(fd, req_hdr_buf, (size_t)hlen, 0) != hlen) goto done;
		if (req_body_len > 0 && send(fd, req_body, req_body_len, 0) != (ssize_t)req_body_len) goto done;
	}

	size_t cap = 8192;
	size_t total = 0;
	uint8_t *raw = malloc(cap);
	if (!raw) goto done;
	for (;;) {
		if (total + 4096 + 1 > cap) {
			if (cap >= max_body + 16384) {
				free(raw);
				goto done;
			}
			size_t ncap = cap * 2;
			uint8_t *nr = realloc(raw, ncap);
			if (!nr) {
				free(raw);
				goto done;
			}
			raw = nr;
			cap = ncap;
		}
		ssize_t n;
#ifdef HW_HAVE_OPENSSL
		if (ssl)
			n = SSL_read(ssl, raw + total, (int)(cap - total - 1));
		else
#endif
			n = recv(fd, raw + total, cap - total - 1, 0);
		if (n <= 0) break;
		total += (size_t)n;
	}
	raw[total] = '\0';

	char *sep = strstr((char *)raw, "\r\n\r\n");
	if (!sep) {
		free(raw);
		goto done;
	}
	size_t hdr_end = (size_t)(sep - (char *)raw);
	int status = 0;
	const char *sp = strchr((const char *)raw, ' ');
	if (sp && sp < sep) status = (int)strtol(sp + 1, NULL, 10);
	if (status_out) *status_out = status;

	if (ctype_out && ctype_cap > 0) {
		ctype_out[0] = '\0';
		const char *line = (const char *)raw;
		while (line < sep) {
			const char *nl = strstr(line, "\r\n");
			if (!nl || nl > sep) nl = sep;
			if ((size_t)(nl - line) > 13 && strncasecmp(line, "Content-Type:", 13) == 0) {
				trim_copy(line + 13, (size_t)(nl - (line + 13)), ctype_out, ctype_cap);
				break;
			}
			line = nl + 2;
		}
	}

	const uint8_t *bstart = raw + hdr_end + 4;
	size_t blen = total - (hdr_end + 4);
	if (blen > max_body) {
		free(raw);
		goto done;
	}
	uint8_t *bcopy = malloc(blen + 1);
	if (!bcopy) {
		free(raw);
		goto done;
	}
	if (blen > 0) memcpy(bcopy, bstart, blen);
	bcopy[blen] = '\0';
	free(raw);

	if (body_out) *body_out = bcopy;
	if (body_len_out) *body_len_out = blen;
	rc = 0;

done:
#ifdef HW_HAVE_OPENSSL
	if (ssl) {
		SSL_shutdown(ssl);
		SSL_free(ssl);
	}
	if (ctx) SSL_CTX_free(ctx);
#endif
	close(fd);
	return rc;
}

/* ---- Auth verification --------------------------------------------------------------------- */

static int extract_proxy_secret(const hw_app_http_req *req, char *out, size_t cap) {
	const char *hdr = req_hdr(req, "Proxy-Authorization");
	if (!hdr) hdr = req_hdr(req, "Authorization");
	if (!hdr || !*hdr) return 0;
	if (strncmp(hdr, "Basic ", 6) == 0) {
		char dec[1024];
		base64_decode_str(hdr + 6, dec, sizeof(dec));
		const char *colon = strchr(dec, ':');
		const char *pw = colon ? (colon + 1) : dec;
		size_t pw_len = strlen(pw);
		if (pw_len == 0 || pw_len >= cap) return 0;
		memcpy(out, pw, pw_len);
		out[pw_len] = '\0';
		return 1;
	}
	if (strncmp(hdr, "Bearer ", 7) == 0) {
		trim_copy(hdr + 7, strlen(hdr + 7), out, cap);
		return out[0] != '\0';
	}
	return 0;
}

static int ap_is_loopback_ip(const char *ip) {
	if (!ip || !ip[0]) return 0;
	if (strcmp(ip, "127.0.0.1") == 0 || strcmp(ip, "::1") == 0 || strcmp(ip, "localhost") == 0) return 1;
	if (strncmp(ip, "127.", 4) == 0) return 1;
	if (strcmp(ip, "::ffff:127.0.0.1") == 0 || strncmp(ip, "::ffff:127.", 11) == 0) return 1;
	return 0;
}

static int verify_fracital_token(ap_state *st, const char *token) {
	if (st->dev_email_count == 0 && st->dev_user_id_count == 0) return 0;
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(token, strlen(token), digest);
	uint32_t start = ((uint32_t)digest[0] | ((uint32_t)digest[1] << 8)) & (AP_AUTH_CACHE_MAX - 1u);

	int64_t now = ap_now_ms(st);
	pthread_mutex_lock(&st->cache_mu);
	for (uint32_t p = 0; p < 16u; p++) {
		ap_cache_entry *e = &st->cache[(start + p) & (AP_AUTH_CACHE_MAX - 1u)];
		if (e->used && memcmp(e->key, digest, HW_SHA256_LEN) == 0) {
			if (e->expires_ms > now) {
				int allowed = e->allowed;
				pthread_mutex_unlock(&st->cache_mu);
				atomic_fetch_add_explicit(&st->auth_cache_hits, 1, memory_order_relaxed);
				return allowed;
			}
			e->used = 0;
			break;
		}
	}
	pthread_mutex_unlock(&st->cache_mu);
	atomic_fetch_add_explicit(&st->auth_cache_misses, 1, memory_order_relaxed);

	int allowed = 0;
	char me_url_str[768];
	snprintf(me_url_str, sizeof(me_url_str), "%s/api/me", st->auth_host);
	ap_url u;
	if (parse_url(me_url_str, &u) == 0) {
		char extra[1024];
		snprintf(extra, sizeof(extra), "Authorization: Bearer %s\r\nAccept: application/json\r\n", token);
		int status = 0;
		uint8_t *body = NULL;
		size_t blen = 0;
		if (fetch_http_simple(&u, st->auth_connect_host, "GET", extra, NULL, 0, AP_AUTH_TIMEOUT_MS, AP_AUTH_MAX_BODY,
		                      &status, NULL, 0, &body, &blen) == 0) {
			if (status >= 200 && status < 300 && body) {
				allowed = check_fracital_me_body(st, (const char *)body, blen);
				if (!allowed) HW_WARN("almond_proxy", "Fracital auth denied: account not in allowlist");
			} else {
				HW_WARN("almond_proxy", "Fracital /api/me returned http %d", status);
			}
			free(body);
		} else {
			HW_WARN("almond_proxy", "Fracital /api/me request failed");
		}
	}

	pthread_mutex_lock(&st->cache_mu);
	uint32_t slot = start;
	for (uint32_t p = 0; p < 16u; p++) {
		uint32_t idx = (start + p) & (AP_AUTH_CACHE_MAX - 1u);
		if (!st->cache[idx].used || st->cache[idx].expires_ms <= now) {
			slot = idx;
			break;
		}
	}
	memcpy(st->cache[slot].key, digest, HW_SHA256_LEN);
	st->cache[slot].allowed = allowed;
	st->cache[slot].expires_ms = now + (allowed ? AP_AUTH_ALLOW_TTL_MS : AP_AUTH_DENY_TTL_MS);
	st->cache[slot].used = 1;
	pthread_mutex_unlock(&st->cache_mu);
	return allowed;
}

static int is_secret_authorized(ap_state *st, const char *secret) {
	if (!secret || !*secret) return 0;
	if (st->static_token_len > 0 && strlen(secret) == st->static_token_len &&
	    hw_ct_equal(secret, st->static_token, st->static_token_len)) {
		return 1;
	}
	return verify_fracital_token(st, secret);
}

static int is_req_authorized(ap_state *st, const hw_app_http_req *req) {
	char secret[512];
	if (!extract_proxy_secret(req, secret, sizeof(secret))) return 0;
	return is_secret_authorized(st, secret);
}

/* ---- WebSocket /tunnel relay --------------------------------------------------------------- */

static void *ws_reader_main(void *arg) {
	ap_ws_tunnel *t = (ap_ws_tunnel *)arg;
	uint8_t buf[AP_WS_MAX_FRAME_CHUNK];
	while (!t->closed) {
		ssize_t n = recv(t->upstream_fd, buf, sizeof(buf), 0);
		if (n <= 0) break;
		if (t->conn && t->conn->send) {
			if (t->conn->send(t->conn, HW_APP_WS_BINARY, buf, (size_t)n) != 0) break;
		}
	}
	if (!t->closed && t->conn && t->conn->close) {
		t->conn->close(t->conn, 1000, "upstream closed");
	}
	return NULL;
}

static int ap_on_ws(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	ap_state *st = (ap_state *)state;
	if (!st || !conn || !frame || !conn->path) return -1;
	if (strcmp(conn->path, "/tunnel") != 0) return 0;

	if (frame->opcode == HW_APP_WS_OPEN) {
		atomic_fetch_add_explicit(&st->ws_tunnel_total, 1, memory_order_relaxed);
		const char *tok = conn->bearer_token;
		if (!tok || !*tok || !is_secret_authorized(st, tok)) {
			atomic_fetch_add_explicit(&st->auth_denied_total, 1, memory_order_relaxed);
			if (conn->close) conn->close(conn, 4401, "Unauthorized");
			return 1;
		}
		char target[300] = "";
		if (!url_decode_param(conn->query, "target", target, sizeof(target))) {
			if (conn->close) conn->close(conn, 1008, "Missing target");
			return 1;
		}
		char host[256];
		int port = 0;
		if (!parse_connect_authority(target, host, sizeof(host), &port)) {
			if (conn->close) conn->close(conn, 1008, "Invalid target");
			return 1;
		}
		char resolved_ip[INET6_ADDRSTRLEN] = "";
		int rr = resolve_safe_target(st, host, resolved_ip, sizeof(resolved_ip), NULL);
		if (rr == -1) {
			atomic_fetch_add_explicit(&st->ssrf_blocked_total, 1, memory_order_relaxed);
			if (conn->close) conn->close(conn, 4403, "Blocked private or loopback destination");
			return 1;
		}
		if (rr != 0) {
			if (conn->close) conn->close(conn, 1011, "Bad Gateway");
			return 1;
		}
		int fd = connect_tcp(resolved_ip, port, 30000);
		if (fd < 0) {
			if (conn->close) conn->close(conn, 1011, "Bad Gateway");
			return 1;
		}
		ap_ws_tunnel *t = calloc(1, sizeof(*t));
		if (!t) {
			close(fd);
			if (conn->close) conn->close(conn, 1011, "Out of memory");
			return 1;
		}
		t->conn = conn;
		t->upstream_fd = fd;
		conn->app_ud = t;
		if (pthread_create(&t->reader, NULL, ws_reader_main, t) == 0) {
			t->reader_started = 1;
		}
		return 1;
	}

	ap_ws_tunnel *t = (ap_ws_tunnel *)conn->app_ud;
	if (!t) return 1;

	if (frame->opcode == HW_APP_WS_CLOSE) {
		t->closed = 1;
		if (t->upstream_fd >= 0) {
			shutdown(t->upstream_fd, SHUT_RDWR);
			close(t->upstream_fd);
			t->upstream_fd = -1;
		}
		if (t->reader_started) pthread_join(t->reader, NULL);
		free(t);
		conn->app_ud = NULL;
		return 1;
	}

	if ((frame->opcode == HW_APP_WS_BINARY || frame->opcode == HW_APP_WS_TEXT) && frame->len > 0 &&
	    t->upstream_fd >= 0) {
		size_t sent = 0;
		while (sent < frame->len) {
			ssize_t n = send(t->upstream_fd, frame->data + sent, frame->len - sent, 0);
			if (n <= 0) break;
			sent += (size_t)n;
		}
	}
	return 1;
}

/* ---- HTTP handler -------------------------------------------------------------------------- */

static int set_text_resp(hw_app_http_resp *resp, int status, const char *text) {
	resp->status = status;
	memcpy(resp->content_type, "text/plain", 11);
	return hw_app_http_resp_set_body(resp, text, strlen(text));
}

static int ap_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	ap_state *st = (ap_state *)state;
	if (!st || !req || !resp || !req->path) return -1;
	uint64_t reqs = atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed) + 1;

	if (strcmp(req->path, "/healthz") == 0) {
		int64_t now = ap_now_ms(st);
		uint64_t up_s = now >= st->started_ms ? (uint64_t)(now - st->started_ms) / 1000ULL : 0ULL;
		char json[512];
		snprintf(json, sizeof(json),
		         "{\"ok\":true,\"uptime_sec\":%llu,\"requests_total\":%llu,\"connect_total\":%llu,"
		         "\"ws_tunnel_total\":%llu,\"auth_cache_hits\":%llu,\"auth_cache_misses\":%llu,"
		         "\"ssrf_blocked_total\":%llu,\"auth_denied_total\":%llu}",
		         (unsigned long long)up_s, (unsigned long long)reqs,
		         (unsigned long long)atomic_load_explicit(&st->connect_total, memory_order_relaxed),
		         (unsigned long long)atomic_load_explicit(&st->ws_tunnel_total, memory_order_relaxed),
		         (unsigned long long)atomic_load_explicit(&st->auth_cache_hits, memory_order_relaxed),
		         (unsigned long long)atomic_load_explicit(&st->auth_cache_misses, memory_order_relaxed),
		         (unsigned long long)atomic_load_explicit(&st->ssrf_blocked_total, memory_order_relaxed),
		         (unsigned long long)atomic_load_explicit(&st->auth_denied_total, memory_order_relaxed));
		if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
			snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Cache-Control: no-store");
		}
		hw_app_http_resp_set_json(resp, 200, json);
		return 1;
	}

	if (strcmp(req->path, "/metrics") == 0) {
		if (!ap_is_loopback_ip(req->client_ip) && !is_req_authorized(st, req)) {
			atomic_fetch_add_explicit(&st->auth_denied_total, 1, memory_order_relaxed);
			set_text_resp(resp, 401, "Unauthorized.\n");
			return 1;
		}
		int64_t now = ap_now_ms(st);
		uint64_t up_s = now >= st->started_ms ? (uint64_t)(now - st->started_ms) / 1000ULL : 0ULL;
		char body[1536];
		int blen = snprintf(body, sizeof(body),
		                    "# HELP almond_proxy_up Whether almond_proxy module is running.\n"
		                    "# TYPE almond_proxy_up gauge\n"
		                    "almond_proxy_up 1\n"
		                    "# HELP almond_proxy_uptime_seconds Module uptime in seconds.\n"
		                    "# TYPE almond_proxy_uptime_seconds gauge\n"
		                    "almond_proxy_uptime_seconds %llu\n"
		                    "# HELP almond_proxy_requests_total Total HTTP requests handled.\n"
		                    "# TYPE almond_proxy_requests_total counter\n"
		                    "almond_proxy_requests_total %llu\n"
		                    "# HELP almond_proxy_connect_total Total CONNECT tunnel requests.\n"
		                    "# TYPE almond_proxy_connect_total counter\n"
		                    "almond_proxy_connect_total %llu\n"
		                    "# HELP almond_proxy_ws_tunnel_total Total WebSocket /tunnel open attempts.\n"
		                    "# TYPE almond_proxy_ws_tunnel_total counter\n"
		                    "almond_proxy_ws_tunnel_total %llu\n"
		                    "# HELP almond_proxy_auth_cache_hits_total Total Fracital auth cache hits.\n"
		                    "# TYPE almond_proxy_auth_cache_hits_total counter\n"
		                    "almond_proxy_auth_cache_hits_total %llu\n"
		                    "# HELP almond_proxy_auth_cache_misses_total Total Fracital auth cache misses.\n"
		                    "# TYPE almond_proxy_auth_cache_misses_total counter\n"
		                    "almond_proxy_auth_cache_misses_total %llu\n"
		                    "# HELP almond_proxy_ssrf_blocked_total Total requests blocked by SSRF filter.\n"
		                    "# TYPE almond_proxy_ssrf_blocked_total counter\n"
		                    "almond_proxy_ssrf_blocked_total %llu\n"
		                    "# HELP almond_proxy_auth_denied_total Total denied auth attempts.\n"
		                    "# TYPE almond_proxy_auth_denied_total counter\n"
		                    "almond_proxy_auth_denied_total %llu\n",
		                    (unsigned long long)up_s, (unsigned long long)reqs,
		                    (unsigned long long)atomic_load_explicit(&st->connect_total, memory_order_relaxed),
		                    (unsigned long long)atomic_load_explicit(&st->ws_tunnel_total, memory_order_relaxed),
		                    (unsigned long long)atomic_load_explicit(&st->auth_cache_hits, memory_order_relaxed),
		                    (unsigned long long)atomic_load_explicit(&st->auth_cache_misses, memory_order_relaxed),
		                    (unsigned long long)atomic_load_explicit(&st->ssrf_blocked_total, memory_order_relaxed),
		                    (unsigned long long)atomic_load_explicit(&st->auth_denied_total, memory_order_relaxed));
		if (blen < 0 || (size_t)blen >= sizeof(body)) {
			set_text_resp(resp, 500, "Internal error.\n");
			return 1;
		}
		if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
			snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Cache-Control: no-store");
		}
		resp->status = 200;
		memcpy(resp->content_type, "text/plain; version=0.0.4; charset=utf-8", 41);
		hw_app_http_resp_set_body(resp, body, (size_t)blen);
		return 1;
	}

	if (!is_req_authorized(st, req)) {
		atomic_fetch_add_explicit(&st->auth_denied_total, 1, memory_order_relaxed);
		if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
			snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
			         "Proxy-Authenticate: Basic realm=\"Almond Dev VPN\"");
		}
		set_text_resp(resp, 407, "Proxy authentication required.\n");
		return 1;
	}

	if (req->method && strcmp(req->method, "CONNECT") == 0) {
		atomic_fetch_add_explicit(&st->connect_total, 1, memory_order_relaxed);
		char target[300] = "";
		if (!url_decode_param(req->query, "target", target, sizeof(target))) {
			if (req->host && *req->host)
				snprintf(target, sizeof(target), "%s", req->host);
			else if (req->path[0] == '/' && req->path[1] != '\0')
				snprintf(target, sizeof(target), "%s", req->path + 1);
		}
		char host[256];
		int port = 0;
		if (!parse_connect_authority(target, host, sizeof(host), &port)) {
			set_text_resp(resp, 400, "Invalid CONNECT authority.\n");
			return 1;
		}
		char resolved_ip[INET6_ADDRSTRLEN] = "";
		int rr = resolve_safe_target(st, host, resolved_ip, sizeof(resolved_ip), NULL);
		if (rr == -1) {
			atomic_fetch_add_explicit(&st->ssrf_blocked_total, 1, memory_order_relaxed);
			set_text_resp(resp, 403, "Blocked private or loopback destination.\n");
			return 1;
		}
		if (rr != 0) {
			set_text_resp(resp, 502, "Bad Gateway.\n");
			return 1;
		}
		set_text_resp(resp, 200, "Connection Established\n");
		return 1;
	}

	char raw_url[1536] = "";
	if (strncasecmp(req->path, "http://", 7) == 0 || strncasecmp(req->path, "https://", 8) == 0) {
		snprintf(raw_url, sizeof(raw_url), "%s%s%s", req->path, req->query ? "?" : "", req->query ? req->query : "");
	} else {
		url_decode_param(req->query, "target", raw_url, sizeof(raw_url));
	}
	if (!raw_url[0]) {
		set_text_resp(resp, 400, "Absolute proxy URL required.\n");
		return 1;
	}

	ap_url u;
	if (parse_url(raw_url, &u) != 0) {
		set_text_resp(resp, 400, "Only http/https forward requests are supported.\n");
		return 1;
	}
	char resolved_ip[INET6_ADDRSTRLEN] = "";
	int rr = resolve_safe_target(st, u.host, resolved_ip, sizeof(resolved_ip), NULL);
	if (rr == -1) {
		atomic_fetch_add_explicit(&st->ssrf_blocked_total, 1, memory_order_relaxed);
		set_text_resp(resp, 403, "Blocked private or loopback destination\n");
		return 1;
	}
	if (rr != 0) {
		set_text_resp(resp, 502, "DNS lookup failed\n");
		return 1;
	}

	int status = 0;
	char ctype[128] = "";
	uint8_t *body = NULL;
	size_t blen = 0;
	if (fetch_http_simple(&u, resolved_ip, req->method ? req->method : "GET", NULL, req->body, req->body_len, 15000,
	                      AP_PROXY_MAX_BODY, &status, ctype, sizeof(ctype), &body, &blen) != 0) {
		set_text_resp(resp, 502, "Upstream request failed.\n");
		return 1;
	}
	resp->status = status > 0 ? status : 502;
	snprintf(resp->content_type, sizeof(resp->content_type), "%s", ctype[0] ? ctype : "application/octet-stream");
	hw_app_http_resp_set_body(resp, body ? body : (const uint8_t *)"", blen);
	free(body);
	return 1;
}

/* ---- Init / Destroy / Descriptor ----------------------------------------------------------- */

static void *ap_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	const char *arg = (host && host->arg) ? host->arg : NULL;

	ap_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	pthread_mutex_init(&st->cache_mu, NULL);

	const char *env_tok = getenv("ALMOND_VPN_TOKEN");
	if (env_tok) trim_copy(env_tok, strlen(env_tok), st->static_token, sizeof(st->static_token));
	parse_arg_kv(arg, "token", st->static_token, sizeof(st->static_token));
	st->static_token_len = strlen(st->static_token);

	snprintf(st->auth_host, sizeof(st->auth_host), "%s", AP_DEFAULT_AUTH_HOST);
	const char *env_ah = getenv("FRACITAL_AUTH_HOST");
	if (env_ah && *env_ah) trim_copy(env_ah, strlen(env_ah), st->auth_host, sizeof(st->auth_host));
	parse_arg_kv(arg, "auth_host", st->auth_host, sizeof(st->auth_host));
	strip_trailing_slashes(st->auth_host);

	const char *env_ach = getenv("FRACITAL_AUTH_CONNECT_HOST");
	if (env_ach && *env_ach) trim_copy(env_ach, strlen(env_ach), st->auth_connect_host, sizeof(st->auth_connect_host));
	parse_arg_kv(arg, "auth_connect_host", st->auth_connect_host, sizeof(st->auth_connect_host));
	strip_brackets(st->auth_connect_host);

	char emails_buf[2048] = "";
	const char *env_em = getenv("ALMOND_DEV_EMAILS");
	if (env_em) trim_copy(env_em, strlen(env_em), emails_buf, sizeof(emails_buf));
	parse_arg_kv(arg, "emails", emails_buf, sizeof(emails_buf));
	parse_csv_list(emails_buf, &st->dev_emails[0][0], sizeof(st->dev_emails[0]), AP_MAX_ALLOW_LIST,
	               &st->dev_email_count, 1);

	char uids_buf[2048] = "";
	const char *env_ui = getenv("ALMOND_DEV_USER_IDS");
	if (env_ui) trim_copy(env_ui, strlen(env_ui), uids_buf, sizeof(uids_buf));
	parse_arg_kv(arg, "user_ids", uids_buf, sizeof(uids_buf));
	parse_csv_list(uids_buf, &st->dev_user_ids[0][0], sizeof(st->dev_user_ids[0]), AP_MAX_ALLOW_LIST,
	               &st->dev_user_id_count, 0);

	char priv_buf[16] = "";
	const char *env_priv = getenv("ALLOW_PRIVATE_TARGETS");
	if (env_priv) trim_copy(env_priv, strlen(env_priv), priv_buf, sizeof(priv_buf));
	parse_arg_kv(arg, "allow_private", priv_buf, sizeof(priv_buf));
	st->allow_private_targets = (strcmp(priv_buf, "1") == 0);

	/* Fail closed if no auth mechanism is configured. */
	if (st->static_token_len == 0 && st->dev_email_count == 0 && st->dev_user_id_count == 0) {
		pthread_mutex_destroy(&st->cache_mu);
		free(st);
		if (err && err_cap) {
			snprintf(err, err_cap,
			         "Refusing to start without auth configured. Set ALMOND_VPN_TOKEN and/or ALMOND_DEV_EMAILS / "
			         "ALMOND_DEV_USER_IDS.");
		}
		return NULL;
	}

	if (host) {
		st->now_ms_fn = host->now_ms;
		st->wall_sec_fn = host->wall_sec;
		st->clock_ud = host->clock_ud;
	}
	st->started_ms = ap_now_ms(st);
	atomic_init(&st->requests_total, 0);
	atomic_init(&st->connect_total, 0);
	atomic_init(&st->ws_tunnel_total, 0);
	atomic_init(&st->auth_cache_hits, 0);
	atomic_init(&st->auth_cache_misses, 0);
	atomic_init(&st->ssrf_blocked_total, 0);
	atomic_init(&st->auth_denied_total, 0);
	return st;
}

static void ap_destroy(void *state) {
	ap_state *st = (ap_state *)state;
	if (!st) return;
	pthread_mutex_destroy(&st->cache_mu);
	free(st);
}

static const hw_app_module k_almond_proxy_mod = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "almond_proxy",
    .default_mounts = {NULL},
    .default_mount_count = 0,
    .init = ap_init,
    .on_http = ap_on_http,
    .on_ws = ap_on_ws,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = ap_destroy,
};

const hw_app_module *hw_app_almond_proxy_v1(void) {
	return &k_almond_proxy_mod;
}
