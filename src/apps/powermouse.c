/*
 * apps/powermouse.c - First-party in-process C11 powerMouse / STomp backend module
 * (`use powermouse [wisp_url];`), implementing HW_APP_ABI_VERSION 1 (include/holywisp/app.h).
 *
 * Replaces Node/Express demo/server.js, demo/commits.js, and demo/torSnapshot.js in pure C11:
 *   - GET/HEAD /config.js                 (window.BROWSER_CONFIG, Cache-Control: no-store)
 *   - GET/HEAD /api/status                (uptime, version, engine, cached build info)
 *   - GET/HEAD /api/tor                   ({"state":"client"})
 *   - GET/HEAD /api/commits               (GitHub ETag/rate-limit poller + local git merge + Redis fallback)
 *   - GET      /api/commits/stream        (Server-Sent Events wire format, 404 when polling is off)
 *   - GET/HEAD /api/commits/avatars/:name (neutral SHA-256 hashed avatar proxy & cache)
 *   - GET/HEAD /tor-client/bootstrap.zip  (pre-compressed .br/.gz snapshot with validUntil & ETag)
 *   - GET/HEAD /webtransport.json         (proxies local holyWisp /webtransport.json, injects url)
 */
#include "holywisp/app.h"
#include "holywisp/hw.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>

#ifdef HW_HAVE_OPENSSL
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#endif

#define PM_MAX_COMMITS         30
#define PM_LOCAL_HISTORY       1000
#define PM_RESERVE             5
#define PM_MAX_BACKOFF_MS      (15 * 60 * 1000)
#define PM_AVATAR_SIZE         48
#define PM_AVATAR_TTL_MS       (24LL * 3600LL * 1000LL)
#define PM_AVATAR_RETRY        (10LL * 60LL * 1000LL)
#define PM_AVATAR_MAX          256
#define PM_AVATAR_SRC_MAX      1024
#define PM_AVATAR_BYTES        (256u * 1024u)
#define PM_SNAP_MAX_BYTES      (64u * 1024u * 1024u)
#define PM_HTTP_MAX_BYTES      (4u * 1024u * 1024u)
#define PM_INSTALL_MAX_BYTES   (1024u * 1024u)
#define PM_UA_FALLBACK_VERSION "158.0.0.0"
#define PM_UA_DEFAULT_API      "https://versionhistory.googleapis.com/v1/chrome/platforms"
#define PM_UA_TTL_MS           (60LL * 60LL * 1000LL)
#define PM_UA_TIMEOUT_MS       5000

/* ---- Growable byte buffer ---- */

typedef struct pm_sb {
	char *data;
	size_t len;
	size_t cap;
	int err;
} pm_sb;

static void pm_sb_free(pm_sb *sb) {
	free(sb->data);
	sb->data = NULL;
	sb->len = 0;
	sb->cap = 0;
	sb->err = 0;
}

static int pm_sb_append(pm_sb *sb, const void *src, size_t n, size_t limit) {
	if (sb->err) return -1;
	if (n == 0) return 0;
	if (n > limit || sb->len > limit - n) {
		sb->err = 1;
		return -1;
	}
	size_t need = sb->len + n + 1;
	if (need > sb->cap) {
		size_t ncap = sb->cap ? sb->cap * 2 : 1024;
		while (ncap < need) ncap *= 2;
		if (ncap > limit + 1) ncap = limit + 1;
		char *nb = realloc(sb->data, ncap);
		if (!nb) {
			sb->err = 1;
			return -1;
		}
		sb->data = nb;
		sb->cap = ncap;
	}
	memcpy(sb->data + sb->len, src, n);
	sb->len += n;
	sb->data[sb->len] = '\0';
	return 0;
}

static int pm_sb_str(pm_sb *sb, const char *s, size_t limit) {
	return pm_sb_append(sb, s, strlen(s), limit);
}

static int pm_sb_json_str(pm_sb *sb, const char *s, size_t limit) {
	if (pm_sb_append(sb, "\"", 1, limit) != 0) return -1;
	const unsigned char *p = (const unsigned char *)s;
	const unsigned char *start = p;
	for (; *p; p++) {
		unsigned char c = *p;
		const char *esc = NULL;
		size_t elen = 0;
		char ubuf[7];
		switch (c) {
		case '"':
			esc = "\\\"";
			elen = 2;
			break;
		case '\\':
			esc = "\\\\";
			elen = 2;
			break;
		case '\n':
			esc = "\\n";
			elen = 2;
			break;
		case '\r':
			esc = "\\r";
			elen = 2;
			break;
		case '\t':
			esc = "\\t";
			elen = 2;
			break;
		default:
			if (c < 0x20) {
				static const char hex[] = "0123456789abcdef";
				ubuf[0] = '\\';
				ubuf[1] = 'u';
				ubuf[2] = '0';
				ubuf[3] = '0';
				ubuf[4] = hex[c >> 4];
				ubuf[5] = hex[c & 0x0f];
				esc = ubuf;
				elen = 6;
			}
			break;
		}
		if (esc) {
			if (p > start && pm_sb_append(sb, start, (size_t)(p - start), limit) != 0) return -1;
			if (pm_sb_append(sb, esc, elen, limit) != 0) return -1;
			start = p + 1;
		}
	}
	if (p > start && pm_sb_append(sb, start, (size_t)(p - start), limit) != 0) return -1;
	return pm_sb_append(sb, "\"", 1, limit);
}

/* ---- Structs ---- */

typedef struct pm_commit {
	char sha[64];
	char url[256];
	char message[512];
	char author[128];
	char email[192];
	char avatar[256];
	char date[64];
	char committed[64];
	int64_t committed_ms;
} pm_commit;

typedef struct pm_avatar_src {
	char name[17];
	char url[512];
	int used;
} pm_avatar_src;

typedef struct pm_avatar_entry {
	char name[17];
	char content_type[128];
	uint8_t *body;
	size_t body_len;
	int64_t at_ms;
	int used;
} pm_avatar_entry;

typedef struct pm_email_avatar {
	char email[192];
	char url[256];
} pm_email_avatar;

typedef struct pm_tor_snap {
	int loaded;
	int64_t meta_mtime_sec;
	int64_t meta_mtime_nsec;
	int64_t meta_size;
	int64_t valid_until_ms;
	size_t raw_bytes;
	char etag[64];
	uint8_t *raw;
	size_t raw_len;
	uint8_t *gz;
	size_t gz_len;
	uint8_t *br;
	size_t br_len;
} pm_tor_snap;

typedef struct pm_sse_sub {
	hw_app_sse_stream *stream;
	int sending_init;
	struct pm_sse_sub *next;
} pm_sse_sub;

typedef struct pm_state {
	uint64_t boot_ms;
	uint64_t (*now_ms)(void *ud);
	int64_t (*wall_sec)(void *ud);
	void *clock_ud;
	hw_app_redis *redis;
	char relay_url[256];

	// Commits configuration
	int polling;
	char repo[128];
	char token[256];
	char api_base[256];
	char avatar_host[272];
	char checkout[512];
	char state_file[512];
	int64_t interval_ms;

	// Tor bootstrap snapshot
	char tor_dir[512];
	pm_tor_snap snap;

	// Configured public root for /install.sh and /install.ps1
	char public_root[512];

	// Telemetry counters
	_Atomic uint64_t requests_total;
	_Atomic size_t sse_subscribers;
	size_t commits_count;

	// WebTransport discovery upstream
	char wt_upstream[256];
	uint16_t wt_port;

	// Protected commits & avatar state
	pthread_mutex_t mu;
	int64_t checked_at_ms;
	int64_t retry_at_ms;
	int64_t last_asked_ms;
	int64_t local_at_ms;
	int failures;
	int has_remaining;
	int remaining;
	int64_t reset_ms;
	char etag[128];
	char last_error[192];

	pm_commit gh_commits[PM_MAX_COMMITS];
	size_t gh_count;
	pm_email_avatar email_avatars[PM_MAX_COMMITS * 4];
	size_t email_avatar_count;

	pm_commit local_commits[PM_MAX_COMMITS];
	size_t local_count;
	char local_history[PM_LOCAL_HISTORY][41];
	size_t local_history_count;

	char *answer_json;
	size_t answer_len;
	uint64_t answer_gen;

	pm_sse_sub *sse_subs;

	pm_avatar_src avatar_sources[PM_AVATAR_SRC_MAX];
	size_t avatar_src_next;
	pm_avatar_entry avatars[PM_AVATAR_MAX];
	size_t avatar_next;

	// Background poller thread
	int poller_started;
	_Atomic int stop;
	pthread_t poller_thread;
	pthread_cond_t cond;

	// Chrome user-agent cache (demo/userAgent.js)
	int ua_enabled;
	int ua_has_fixed;
	int ua_fixed_mobile;
	char ua_override[512];
	char ua_fixed_version[64];
	char ua_api[256];
	char ua_linux[64];
	char ua_android[64];
	int64_t ua_checked_at_ms;
	int ua_refreshing;
	int ua_thread_started;
	pthread_t ua_thread;
} pm_state;

static uint64_t pm_now(const pm_state *st) {
	if (st && st->now_ms) return st->now_ms(st->clock_ud);
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static int64_t pm_wall_ms(const pm_state *st) {
	if (st && st->wall_sec) return st->wall_sec(st->clock_ud) * 1000LL;
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (int64_t)ts.tv_sec * 1000LL + (int64_t)ts.tv_nsec / 1000000LL;
}

static int safe_js_str(const char *s) {
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p < 0x20 || *p >= 0x7f || *p == '"' || *p == '\\' || *p == '<' || *p == '>') return 0;
	}
	return 1;
}

static void pm_add_hdr(hw_app_http_resp *resp, const char *line) {
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		size_t n = strlen(line);
		if (n >= HW_APP_MAX_HDR_LINE) n = HW_APP_MAX_HDR_LINE - 1;
		char *dst = resp->extra_headers[resp->extra_header_count++];
		memcpy(dst, line, n);
		dst[n] = '\0';
	}
}

static const char *pm_req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) return req->headers[i].value;
	}
	return NULL;
}

static void pm_set_no_store(hw_app_http_resp *resp) {
	pm_add_hdr(resp, "Cache-Control: no-store");
}

static void pm_sha256_hex(const void *data, size_t len, char out_hex[65]) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(data, len, digest);
	static const char hex[] = "0123456789abcdef";
	for (int i = 0; i < HW_SHA256_LEN; i++) {
		out_hex[i * 2] = hex[(digest[i] >> 4) & 0x0f];
		out_hex[i * 2 + 1] = hex[digest[i] & 0x0f];
	}
	out_hex[64] = '\0';
}

/* ---- Minimal HTTP/1.1 GET helper (for GitHub API, avatars, webtransport.json) ---- */

typedef struct pm_http_resp {
	int status;
	char content_type[128];
	char etag[128];
	int has_remaining;
	int remaining;
	int64_t reset_ms;
	int64_t retry_after_ms;
	uint8_t *body;
	size_t body_len;
} pm_http_resp;

#ifdef HW_HAVE_OPENSSL
static int pm_is_ip_literal(const char *host) {
	struct in_addr a4;
	struct in6_addr a6;
	return inet_pton(AF_INET, host, &a4) == 1 || inet_pton(AF_INET6, host, &a6) == 1;
}
#endif

static int pm_parse_url_parts(const char *url, int *secure, char *host, size_t host_cap, uint16_t *port, char *path,
                              size_t path_cap) {
	const char *p = url;
	if (strncasecmp(p, "https://", 8) == 0) {
		*secure = 1;
		*port = 443;
		p += 8;
	} else if (strncasecmp(p, "http://", 7) == 0) {
		*secure = 0;
		*port = 80;
		p += 7;
	} else {
		return -1;
	}
	const char *end = p;
	while (*end && *end != '/' && *end != '?' && *end != '#') end++;
	const char *colon = NULL;
	if (*p == '[') {
		const char *rb = memchr(p, ']', (size_t)(end - p));
		if (!rb) return -1;
		size_t hl = (size_t)(rb - (p + 1));
		if (hl == 0 || hl >= host_cap) return -1;
		memcpy(host, p + 1, hl);
		host[hl] = '\0';
		if (rb + 1 < end && rb[1] == ':') colon = rb + 1;
	} else {
		colon = memchr(p, ':', (size_t)(end - p));
		size_t hl = colon ? (size_t)(colon - p) : (size_t)(end - p);
		if (hl == 0 || hl >= host_cap) return -1;
		memcpy(host, p, hl);
		host[hl] = '\0';
	}
	if (colon) {
		long pv = strtol(colon + 1, NULL, 10);
		if (pv <= 0 || pv > 65535) return -1;
		*port = (uint16_t)pv;
	}
	if (*end == '\0' || *end == '#') {
		snprintf(path, path_cap, "/");
	} else {
		const char *hash = strchr(end, '#');
		size_t pl = hash ? (size_t)(hash - end) : strlen(end);
		if (pl >= path_cap) return -1;
		memcpy(path, end, pl);
		path[pl] = '\0';
	}
	return 0;
}

static int pm_http_get_cancel(const char *url, const char *extra_hdrs, int timeout_ms, size_t max_bytes,
                              const _Atomic int *stop, pm_http_resp *out) {
	memset(out, 0, sizeof(*out));
	int secure = 0;
	char host[256];
	uint16_t port = 80;
	char path[1024];
	if (pm_parse_url_parts(url, &secure, host, sizeof(host), &port, path, sizeof(path)) != 0) return -1;
	if (stop && atomic_load_explicit(stop, memory_order_relaxed)) return -1;

	char pstr[8];
	snprintf(pstr, sizeof(pstr), "%u", (unsigned)port);
	struct addrinfo hints, *res = NULL;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, pstr, &hints, &res) != 0 || !res) return -1;

	struct timespec ts0;
	clock_gettime(CLOCK_MONOTONIC, &ts0);
	int64_t deadline = (int64_t)ts0.tv_sec * 1000 + ts0.tv_nsec / 1000000 + timeout_ms;

	int fd = -1;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		if (stop && atomic_load_explicit(stop, memory_order_relaxed)) break;
		fd = hw_sys_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol, 1);
		if (fd < 0) continue;
		if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
		if (errno == EINPROGRESS) {
			while (!(stop && atomic_load_explicit(stop, memory_order_relaxed))) {
				struct timespec now;
				clock_gettime(CLOCK_MONOTONIC, &now);
				int64_t rem = deadline - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
				if (rem <= 0) break;
				int slice = (stop && rem > 100) ? 100 : (int)rem;
				struct pollfd pfd = {.fd = fd, .events = POLLOUT};
				int pr = poll(&pfd, 1, slice);
				if (pr > 0) {
					int so_err = 0;
					socklen_t sl = sizeof(so_err);
					if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &sl) == 0 && so_err == 0) goto connected;
					break;
				}
				if (pr < 0 && errno != EINTR) break;
			}
		}
		close(fd);
		fd = -1;
	}
connected:
	freeaddrinfo(res);
	if (fd < 0) return -1;

#ifdef HW_HAVE_OPENSSL
	SSL_CTX *ctx = NULL;
	SSL *ssl = NULL;
	if (secure) {
		ctx = SSL_CTX_new(TLS_client_method());
		if (!ctx || SSL_CTX_set_default_verify_paths(ctx) != 1) {
			if (ctx) SSL_CTX_free(ctx);
			close(fd);
			return -1;
		}
		SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
		ssl = SSL_new(ctx);
		if (!ssl) {
			SSL_CTX_free(ctx);
			close(fd);
			return -1;
		}
		if (!pm_is_ip_literal(host)) {
			(void)SSL_set_tlsext_host_name(ssl, host);
			X509_VERIFY_PARAM *vp = SSL_get0_param(ssl);
			if (vp) X509_VERIFY_PARAM_set1_host(vp, host, strlen(host));
		}
		SSL_set_fd(ssl, fd);
		for (;;) {
			if (stop && atomic_load_explicit(stop, memory_order_relaxed)) {
				SSL_free(ssl);
				SSL_CTX_free(ctx);
				close(fd);
				return -1;
			}
			int hr = SSL_connect(ssl);
			if (hr == 1) break;
			int se = SSL_get_error(ssl, hr);
			struct timespec now;
			clock_gettime(CLOCK_MONOTONIC, &now);
			int64_t rem = deadline - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
			if (rem <= 0 || (se != SSL_ERROR_WANT_READ && se != SSL_ERROR_WANT_WRITE)) {
				SSL_free(ssl);
				SSL_CTX_free(ctx);
				close(fd);
				return -1;
			}
			int slice = (stop && rem > 100) ? 100 : (int)rem;
			struct pollfd pfd = {.fd = fd, .events = (se == SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT};
			int pr = poll(&pfd, 1, slice);
			if (pr < 0 && errno != EINTR) {
				SSL_free(ssl);
				SSL_CTX_free(ctx);
				close(fd);
				return -1;
			}
		}
	}
#else
	if (secure) {
		close(fd);
		return -1;
	}
#endif

	char reqbuf[2048];
	int rlen = snprintf(reqbuf, sizeof(reqbuf), "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n%s\r\n", path,
	                    host, extra_hdrs ? extra_hdrs : "");
	if (rlen <= 0 || (size_t)rlen >= sizeof(reqbuf)) goto fail;

	size_t off = 0;
	while (off < (size_t)rlen) {
		if (stop && atomic_load_explicit(stop, memory_order_relaxed)) goto fail;
		ssize_t n;
#ifdef HW_HAVE_OPENSSL
		if (ssl) {
			int wr = SSL_write(ssl, reqbuf + off, (int)((size_t)rlen - off));
			if (wr > 0) {
				off += (size_t)wr;
				continue;
			}
			int se = SSL_get_error(ssl, wr);
			if (se != SSL_ERROR_WANT_READ && se != SSL_ERROR_WANT_WRITE) goto fail;
			struct timespec now;
			clock_gettime(CLOCK_MONOTONIC, &now);
			int64_t rem = deadline - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
			if (rem <= 0) goto fail;
			int slice = (stop && rem > 100) ? 100 : (int)rem;
			struct pollfd pfd = {.fd = fd, .events = (se == SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT};
			if (poll(&pfd, 1, slice) < 0 && errno != EINTR) goto fail;
			continue;
		}
#endif
		n = send(fd, reqbuf + off, (size_t)rlen - off, MSG_NOSIGNAL);
		if (n > 0) {
			off += (size_t)n;
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
			struct timespec now;
			clock_gettime(CLOCK_MONOTONIC, &now);
			int64_t rem = deadline - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
			if (rem <= 0) goto fail;
			int slice = (stop && rem > 100) ? 100 : (int)rem;
			struct pollfd pfd = {.fd = fd, .events = POLLOUT};
			if (poll(&pfd, 1, slice) < 0 && errno != EINTR) goto fail;
			continue;
		}
		goto fail;
	}

	pm_sb raw = {0};
	uint8_t tmp[8192];
	for (;;) {
		if (stop && atomic_load_explicit(stop, memory_order_relaxed)) goto fail_raw;
		ssize_t n;
#ifdef HW_HAVE_OPENSSL
		if (ssl) {
			int rd = SSL_read(ssl, tmp, (int)sizeof(tmp));
			if (rd > 0) {
				n = rd;
			} else {
				int se = SSL_get_error(ssl, rd);
				if (se == SSL_ERROR_ZERO_RETURN) break;
				if (se != SSL_ERROR_WANT_READ && se != SSL_ERROR_WANT_WRITE) goto fail_raw;
				struct timespec now;
				clock_gettime(CLOCK_MONOTONIC, &now);
				int64_t rem = deadline - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
				if (rem <= 0) goto fail_raw;
				int slice = (stop && rem > 100) ? 100 : (int)rem;
				struct pollfd pfd = {.fd = fd, .events = (se == SSL_ERROR_WANT_READ) ? POLLIN : POLLOUT};
				if (poll(&pfd, 1, slice) < 0 && errno != EINTR) goto fail_raw;
				continue;
			}
		} else
#endif
		{
			n = recv(fd, tmp, sizeof(tmp), 0);
			if (n == 0) break;
			if (n < 0) {
				if (errno == EINTR) continue;
				if (errno == EAGAIN || errno == EWOULDBLOCK) {
					struct timespec now;
					clock_gettime(CLOCK_MONOTONIC, &now);
					int64_t rem = deadline - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
					if (rem <= 0) goto fail_raw;
					int slice = (stop && rem > 100) ? 100 : (int)rem;
					struct pollfd pfd = {.fd = fd, .events = POLLIN};
					if (poll(&pfd, 1, slice) < 0 && errno != EINTR) goto fail_raw;
					continue;
				}
				goto fail_raw;
			}
		}
		if (pm_sb_append(&raw, tmp, (size_t)n, max_bytes + 65536) != 0) goto fail_raw;
	}

#ifdef HW_HAVE_OPENSSL
	if (ssl) SSL_free(ssl);
	if (ctx) SSL_CTX_free(ctx);
#endif
	close(fd);

	// Split headers & body
	const char *sep = NULL;
	for (size_t i = 0; i + 3 < raw.len; i++) {
		if (raw.data[i] == '\r' && raw.data[i + 1] == '\n' && raw.data[i + 2] == '\r' && raw.data[i + 3] == '\n') {
			sep = raw.data + i;
			break;
		}
	}
	if (!sep) {
		pm_sb_free(&raw);
		return -1;
	}
	const char *sp = memchr(raw.data, ' ', (size_t)(sep - raw.data));
	if (!sp) {
		pm_sb_free(&raw);
		return -1;
	}
	out->status = (int)strtol(sp + 1, NULL, 10);
	const char *hp = memchr(raw.data, '\n', (size_t)(sep - raw.data));
	if (hp) hp++;
	while (hp && hp < sep) {
		const char *le = memchr(hp, '\n', (size_t)(sep - hp));
		size_t ll = le ? (size_t)(le - hp) : (size_t)(sep - hp);
		if (ll > 0 && hp[ll - 1] == '\r') ll--;
		const char *col = memchr(hp, ':', ll);
		if (col) {
			size_t nl = (size_t)(col - hp);
			const char *vs = col + 1;
			size_t vl = ll - (size_t)(vs - hp);
			while (vl > 0 && (*vs == ' ' || *vs == '\t')) {
				vs++;
				vl--;
			}
			char val[256];
			size_t vc = vl < sizeof(val) - 1 ? vl : sizeof(val) - 1;
			memcpy(val, vs, vc);
			val[vc] = '\0';
			if (nl == 12 && strncasecmp(hp, "content-type", 12) == 0) {
				char *semi = strchr(val, ';');
				if (semi) *semi = '\0';
				size_t cl = strlen(val);
				while (cl > 0 && (val[cl - 1] == ' ' || val[cl - 1] == '\t')) val[--cl] = '\0';
				for (size_t i = 0; val[i]; i++) val[i] = (char)tolower((unsigned char)val[i]);
				size_t cc = cl < sizeof(out->content_type) - 1 ? cl : sizeof(out->content_type) - 1;
				memcpy(out->content_type, val, cc);
				out->content_type[cc] = '\0';
			} else if (nl == 4 && strncasecmp(hp, "etag", 4) == 0) {
				size_t ec = vc < sizeof(out->etag) - 1 ? vc : sizeof(out->etag) - 1;
				memcpy(out->etag, val, ec);
				out->etag[ec] = '\0';
			} else if (nl == 21 && strncasecmp(hp, "x-ratelimit-remaining", 21) == 0) {
				out->has_remaining = 1;
				out->remaining = (int)strtol(val, NULL, 10);
			} else if (nl == 17 && strncasecmp(hp, "x-ratelimit-reset", 17) == 0) {
				out->reset_ms = (int64_t)strtoll(val, NULL, 10) * 1000LL;
			} else if (nl == 11 && strncasecmp(hp, "retry-after", 11) == 0) {
				out->retry_after_ms = (int64_t)strtoll(val, NULL, 10) * 1000LL;
			}
		}
		hp = le ? le + 1 : sep;
	}
	const uint8_t *bstart = (const uint8_t *)(sep + 4);
	size_t blen = raw.len - (size_t)((const char *)bstart - raw.data);
	if (blen > max_bytes) {
		pm_sb_free(&raw);
		return -1;
	}
	if (blen > 0) {
		out->body = malloc(blen + 1);
		if (!out->body) {
			pm_sb_free(&raw);
			return -1;
		}
		memcpy(out->body, bstart, blen);
		out->body[blen] = '\0';
		out->body_len = blen;
	}
	pm_sb_free(&raw);
	return 0;

fail_raw:
	pm_sb_free(&raw);
fail:
#ifdef HW_HAVE_OPENSSL
	if (ssl) SSL_free(ssl);
	if (ctx) SSL_CTX_free(ctx);
#endif
	close(fd);
	return -1;
}

static int pm_http_get(const char *url, const char *extra_hdrs, int timeout_ms, size_t max_bytes, pm_http_resp *out) {
	return pm_http_get_cancel(url, extra_hdrs, timeout_ms, max_bytes, NULL, out);
}

/* ---- Minimal JSON helpers for GitHub commits & bootstrap.json ---- */

static void pm_jws(const char **pp, const char *end) {
	while (*pp < end && (**pp == ' ' || **pp == '\t' || **pp == '\r' || **pp == '\n')) (*pp)++;
}

static int pm_jstr(const char **pp, const char *end, char *out, size_t cap) {
	pm_jws(pp, end);
	const char *p = *pp;
	if (p >= end || *p != '"') return -1;
	p++;
	size_t n = 0;
	while (p < end && *p != '"') {
		char c = *p++;
		if (c == '\\') {
			if (p >= end) return -1;
			char e = *p++;
			if (e == 'n')
				c = '\n';
			else if (e == 'r')
				c = '\r';
			else if (e == 't')
				c = '\t';
			else if (e == 'u' && end - p >= 4) {
				p += 4;
				c = '?';
			} else
				c = e;
		}
		if (n + 1 < cap) out[n++] = c;
	}
	if (p >= end || *p != '"') return -1;
	if (cap) out[n] = '\0';
	*pp = p + 1;
	return 0;
}

static int pm_jskip(const char **pp, const char *end, int depth) {
	if (depth > 24) return -1;
	pm_jws(pp, end);
	const char *p = *pp;
	if (p >= end) return -1;
	if (*p == '"') {
		char tmp[4];
		return pm_jstr(pp, end, tmp, sizeof(tmp));
	}
	if (*p == '{' || *p == '[') {
		char close_ch = (*p == '{') ? '}' : ']';
		p++;
		pm_jws(&p, end);
		if (p < end && *p == close_ch) {
			*pp = p + 1;
			return 0;
		}
		for (;;) {
			if (close_ch == '}') {
				char tmp[4];
				if (pm_jstr(&p, end, tmp, sizeof(tmp)) != 0) return -1;
				pm_jws(&p, end);
				if (p >= end || *p != ':') return -1;
				p++;
			}
			if (pm_jskip(&p, end, depth + 1) != 0) return -1;
			pm_jws(&p, end);
			if (p >= end) return -1;
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p == close_ch) {
				*pp = p + 1;
				return 0;
			}
			return -1;
		}
	}
	while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
	*pp = p;
	return 0;
}

static int pm_json_find_str(const char *json, size_t len, const char *key, char *out, size_t cap) {
	const char *p = json;
	const char *end = json + len;
	pm_jws(&p, end);
	if (p >= end || *p != '{') return 0;
	p++;
	for (;;) {
		pm_jws(&p, end);
		if (p >= end || *p == '}') return 0;
		char k[64];
		if (pm_jstr(&p, end, k, sizeof(k)) != 0) return 0;
		pm_jws(&p, end);
		if (p >= end || *p != ':') return 0;
		p++;
		pm_jws(&p, end);
		if (strcmp(k, key) == 0 && p < end && *p == '"') {
			return pm_jstr(&p, end, out, cap) == 0;
		}
		if (pm_jskip(&p, end, 1) != 0) return 0;
		pm_jws(&p, end);
		if (p < end && *p == ',') p++;
	}
}

static int pm_json_find_i64(const char *json, size_t len, const char *key, int64_t *out) {
	const char *p = json;
	const char *end = json + len;
	pm_jws(&p, end);
	if (p >= end || *p != '{') return 0;
	p++;
	for (;;) {
		pm_jws(&p, end);
		if (p >= end || *p == '}') return 0;
		char k[64];
		if (pm_jstr(&p, end, k, sizeof(k)) != 0) return 0;
		pm_jws(&p, end);
		if (p >= end || *p != ':') return 0;
		p++;
		pm_jws(&p, end);
		if (strcmp(k, key) == 0 && p < end && (*p == '-' || isdigit((unsigned char)*p))) {
			*out = (int64_t)strtoll(p, NULL, 10);
			return 1;
		}
		if (pm_jskip(&p, end, 1) != 0) return 0;
		pm_jws(&p, end);
		if (p < end && *p == ',') p++;
	}
}

static int pm_parse_dig2(const char *s, int *out) {
	if ((unsigned)(s[0] - '0') > 9u || (unsigned)(s[1] - '0') > 9u) return -1;
	*out = (s[0] - '0') * 10 + (s[1] - '0');
	return 0;
}

static int64_t parse_iso8601_ms(const char *s) {
	if (!s || strlen(s) < 19 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':') return 0;
	int yh = 0, yl = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
	if (pm_parse_dig2(s, &yh) != 0 || pm_parse_dig2(s + 2, &yl) != 0 || pm_parse_dig2(s + 5, &mo) != 0 ||
	    pm_parse_dig2(s + 8, &d) != 0 || pm_parse_dig2(s + 11, &h) != 0 || pm_parse_dig2(s + 14, &mi) != 0 ||
	    pm_parse_dig2(s + 17, &se) != 0) {
		return 0;
	}
	int y = yh * 100 + yl;
	struct tm t;
	memset(&t, 0, sizeof(t));
	t.tm_year = y - 1900;
	t.tm_mon = mo - 1;
	t.tm_mday = d;
	t.tm_hour = h;
	t.tm_min = mi;
	t.tm_sec = se;
	time_t sec = timegm(&t);
	return (int64_t)sec * 1000LL;
}

static void parse_gh_commits_json(pm_state *st, const char *json, size_t len) {
	const char *p = json;
	const char *end = json + len;
	pm_jws(&p, end);
	if (p >= end || *p != '[') return;
	p++;
	size_t count = 0;
	pm_commit list[PM_MAX_COMMITS];
	memset(list, 0, sizeof(list));

	while (count < PM_MAX_COMMITS) {
		pm_jws(&p, end);
		if (p >= end || *p == ']') break;
		if (*p != '{') break;
		p++;
		pm_commit *cm = &list[count];
		char comm_author_name[128] = "";
		char comm_author_email[192] = "";
		char comm_author_date[64] = "";
		char comm_committer_date[64] = "";
		char login[128] = "";
		char avatar_url[256] = "";
		for (;;) {
			pm_jws(&p, end);
			if (p >= end || *p == '}') {
				if (p < end) p++;
				break;
			}
			char k[64];
			if (pm_jstr(&p, end, k, sizeof(k)) != 0) break;
			pm_jws(&p, end);
			if (p >= end || *p != ':') break;
			p++;
			pm_jws(&p, end);
			if (strcmp(k, "sha") == 0 && *p == '"') {
				(void)pm_jstr(&p, end, cm->sha, sizeof(cm->sha));
			} else if (strcmp(k, "html_url") == 0 && *p == '"') {
				(void)pm_jstr(&p, end, cm->url, sizeof(cm->url));
			} else if (strcmp(k, "author") == 0 && *p == '{') {
				p++;
				for (;;) {
					pm_jws(&p, end);
					if (p >= end || *p == '}') {
						if (p < end) p++;
						break;
					}
					char ak[64];
					if (pm_jstr(&p, end, ak, sizeof(ak)) != 0) break;
					pm_jws(&p, end);
					if (p >= end || *p != ':') break;
					p++;
					pm_jws(&p, end);
					if (strcmp(ak, "login") == 0 && *p == '"')
						(void)pm_jstr(&p, end, login, sizeof(login));
					else if (strcmp(ak, "avatar_url") == 0 && *p == '"')
						(void)pm_jstr(&p, end, avatar_url, sizeof(avatar_url));
					else
						(void)pm_jskip(&p, end, 2);
					pm_jws(&p, end);
					if (p < end && *p == ',') p++;
				}
			} else if (strcmp(k, "commit") == 0 && *p == '{') {
				p++;
				for (;;) {
					pm_jws(&p, end);
					if (p >= end || *p == '}') {
						if (p < end) p++;
						break;
					}
					char ck[64];
					if (pm_jstr(&p, end, ck, sizeof(ck)) != 0) break;
					pm_jws(&p, end);
					if (p >= end || *p != ':') break;
					p++;
					pm_jws(&p, end);
					if (strcmp(ck, "message") == 0 && *p == '"') {
						(void)pm_jstr(&p, end, cm->message, sizeof(cm->message));
						char *nl = strchr(cm->message, '\n');
						if (nl) *nl = '\0';
					} else if (strcmp(ck, "author") == 0 && *p == '{') {
						p++;
						for (;;) {
							pm_jws(&p, end);
							if (p >= end || *p == '}') {
								if (p < end) p++;
								break;
							}
							char wk[64];
							if (pm_jstr(&p, end, wk, sizeof(wk)) != 0) break;
							pm_jws(&p, end);
							if (p >= end || *p != ':') break;
							p++;
							pm_jws(&p, end);
							if (strcmp(wk, "name") == 0 && *p == '"')
								(void)pm_jstr(&p, end, comm_author_name, sizeof(comm_author_name));
							else if (strcmp(wk, "email") == 0 && *p == '"')
								(void)pm_jstr(&p, end, comm_author_email, sizeof(comm_author_email));
							else if (strcmp(wk, "date") == 0 && *p == '"')
								(void)pm_jstr(&p, end, comm_author_date, sizeof(comm_author_date));
							else
								(void)pm_jskip(&p, end, 3);
							pm_jws(&p, end);
							if (p < end && *p == ',') p++;
						}
					} else if (strcmp(ck, "committer") == 0 && *p == '{') {
						p++;
						for (;;) {
							pm_jws(&p, end);
							if (p >= end || *p == '}') {
								if (p < end) p++;
								break;
							}
							char wk[64];
							if (pm_jstr(&p, end, wk, sizeof(wk)) != 0) break;
							pm_jws(&p, end);
							if (p >= end || *p != ':') break;
							p++;
							pm_jws(&p, end);
							if (strcmp(wk, "date") == 0 && *p == '"')
								(void)pm_jstr(&p, end, comm_committer_date, sizeof(comm_committer_date));
							else
								(void)pm_jskip(&p, end, 3);
							pm_jws(&p, end);
							if (p < end && *p == ',') p++;
						}
					} else {
						(void)pm_jskip(&p, end, 2);
					}
					pm_jws(&p, end);
					if (p < end && *p == ',') p++;
				}
			} else {
				(void)pm_jskip(&p, end, 1);
			}
			pm_jws(&p, end);
			if (p < end && *p == ',') p++;
		}
		if (cm->sha[0]) {
			snprintf(cm->author, sizeof(cm->author), "%s",
			         comm_author_name[0] ? comm_author_name : (login[0] ? login : "unknown"));
			snprintf(cm->email, sizeof(cm->email), "%s", comm_author_email);
			snprintf(cm->avatar, sizeof(cm->avatar), "%s", avatar_url);
			snprintf(cm->date, sizeof(cm->date), "%s", comm_author_date);
			snprintf(cm->committed, sizeof(cm->committed), "%s",
			         comm_committer_date[0] ? comm_committer_date : comm_author_date);
			cm->committed_ms = parse_iso8601_ms(cm->committed);
			if (comm_author_email[0] && avatar_url[0]) {
				int found = 0;
				for (size_t i = 0; i < st->email_avatar_count; i++) {
					if (strcmp(st->email_avatars[i].email, comm_author_email) == 0) {
						snprintf(st->email_avatars[i].url, sizeof(st->email_avatars[i].url), "%s", avatar_url);
						found = 1;
						break;
					}
				}
				if (!found && st->email_avatar_count < PM_MAX_COMMITS * 4) {
					snprintf(st->email_avatars[st->email_avatar_count].email, sizeof(st->email_avatars[0].email), "%s",
					         comm_author_email);
					snprintf(st->email_avatars[st->email_avatar_count].url, sizeof(st->email_avatars[0].url), "%s",
					         avatar_url);
					st->email_avatar_count++;
				}
			}
			count++;
		}
		pm_jws(&p, end);
		if (p < end && *p == ',') p++;
	}
	memcpy(st->gh_commits, list, sizeof(list));
	st->gh_count = count;
}

/* ---- Avatar hashing & cache ---- */

static int pm_avatar_url_allowed(const pm_state *st, const char *url) {
	if (!st->avatar_host[0] || !url || !*url) return 0;
	size_t ah = strlen(st->avatar_host);
	if (strncmp(url, st->avatar_host, ah) == 0 && (url[ah] == '/' || url[ah] == '?' || url[ah] == '\0')) return 1;
	size_t ab = strlen(st->api_base);
	if (strncmp(url, st->api_base, ab) == 0 && (url[ab] == '/' || url[ab] == '?' || url[ab] == '\0')) return 1;
	return 0;
}

static void pm_register_avatar_locked(pm_state *st, const char *raw_url, char out_path[64]) {
	out_path[0] = '\0';
	if (!pm_avatar_url_allowed(st, raw_url)) return;
	char sized[512];
	const char *q = strchr(raw_url, '?');
	if (q) {
		snprintf(sized, sizeof(sized), "%s&s=%d", raw_url, PM_AVATAR_SIZE);
	} else {
		snprintf(sized, sizeof(sized), "%s?s=%d", raw_url, PM_AVATAR_SIZE);
	}
	char hex[65];
	pm_sha256_hex(sized, strlen(sized), hex);
	char name[17];
	memcpy(name, hex, 16);
	name[16] = '\0';

	int found = 0;
	for (size_t i = 0; i < PM_AVATAR_SRC_MAX; i++) {
		if (st->avatar_sources[i].used && strcmp(st->avatar_sources[i].name, name) == 0) {
			found = 1;
			break;
		}
	}
	if (!found) {
		pm_avatar_src *slot = &st->avatar_sources[st->avatar_src_next % PM_AVATAR_SRC_MAX];
		st->avatar_src_next++;
		slot->used = 1;
		snprintf(slot->name, sizeof(slot->name), "%s", name);
		snprintf(slot->url, sizeof(slot->url), "%s", sized);
	}
	snprintf(out_path, 64, "/api/commits/avatars/%s", name);
}

static void pm_avatar_of_locked(const pm_state *st, const char *email, char out[256]) {
	out[0] = '\0';
	if (!st->avatar_host[0] || !email || !*email) return;
	for (size_t i = 0; i < st->email_avatar_count; i++) {
		if (strcmp(st->email_avatars[i].email, email) == 0) {
			snprintf(out, 256, "%s", st->email_avatars[i].url);
			return;
		}
	}
	// Check GitHub noreply email: <id>+<name>@users.noreply.github.com
	const char *plus = strchr(email, '+');
	if (plus && plus > email && strcasestr(plus, "@users.noreply.github.com") != NULL) {
		int digits = 1;
		for (const char *q = email; q < plus; q++) {
			if (!isdigit((unsigned char)*q)) {
				digits = 0;
				break;
			}
		}
		if (digits) {
			size_t idlen = (size_t)(plus - email);
			if (idlen > 32) idlen = 32;
			int n = snprintf(out, 256, "%s/u/%.*s?v=4", st->avatar_host, (int)idlen, email);
			if (n < 0 || n >= 256) out[0] = '\0';
			return;
		}
	}
	int n = snprintf(out, 256, "%s/u/e?email=%.128s", st->avatar_host, email);
	if (n < 0 || n >= 256) out[0] = '\0';
}

/* ---- Local git checkout reading (safe fork + execvp, no shell) ---- */

static char *pm_run_git(const char *checkout, const char *const argv[], size_t max_bytes, size_t *out_len) {
	*out_len = 0;
	if (!checkout || !checkout[0]) return NULL;
	int pfd[2];
	if (pipe(pfd) != 0) return NULL;
	(void)fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
	(void)fcntl(pfd[1], F_SETFD, FD_CLOEXEC);
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return NULL;
	}
	if (pid == 0) {
		dup2(pfd[1], STDOUT_FILENO);
		int devnull = open("/dev/null", O_WRONLY);
		if (devnull >= 0) {
			dup2(devnull, STDERR_FILENO);
			close(devnull);
		}
		close(pfd[0]);
		close(pfd[1]);
		execvp("git", (char *const *)argv);
		_exit(127);
	}
	close(pfd[1]);
	pm_sb sb = {0};
	char tmp[4096];
	for (;;) {
		ssize_t n = read(pfd[0], tmp, sizeof(tmp));
		if (n > 0) {
			if (pm_sb_append(&sb, tmp, (size_t)n, max_bytes) != 0) break;
		} else if (n == 0) {
			break;
		} else if (errno == EINTR) {
			continue;
		} else {
			break;
		}
	}
	close(pfd[0]);
	int status = 0;
	(void)waitpid(pid, &status, 0);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		pm_sb_free(&sb);
		return NULL;
	}
	*out_len = sb.len;
	return sb.data;
}

static void pm_read_local_locked(pm_state *st) {
	st->local_at_ms = pm_wall_ms(st);
	if (!st->checkout[0]) return;

	const char *log_args[] = {
	    "git", "-C", st->checkout, "log", "-30", "--format=%H%x1f%an%x1f%ae%x1f%aI%x1f%cI%x1f%s%x1e", NULL};
	size_t log_len = 0;
	char *log_out = pm_run_git(st->checkout, log_args, 256 * 1024, &log_len);
	st->local_count = 0;
	if (log_out) {
		char *p = log_out;
		while (*p && st->local_count < PM_MAX_COMMITS) {
			char *rec_end = strchr(p, '\x1e');
			if (rec_end) *rec_end = '\0';
			while (*p == '\n' || *p == '\r' || *p == ' ') p++;
			if (*p) {
				char *f[6] = {0};
				f[0] = p;
				int fi = 1;
				for (char *q = p; *q && fi < 6; q++) {
					if (*q == '\x1f') {
						*q = '\0';
						f[fi++] = q + 1;
					}
				}
				if (fi == 6 && strlen(f[0]) >= 7) {
					pm_commit *cm = &st->local_commits[st->local_count++];
					memset(cm, 0, sizeof(*cm));
					snprintf(cm->sha, sizeof(cm->sha), "%s", f[0]);
					snprintf(cm->author, sizeof(cm->author), "%s", f[1]);
					snprintf(cm->email, sizeof(cm->email), "%s", f[2]);
					snprintf(cm->date, sizeof(cm->date), "%s", f[3]);
					snprintf(cm->committed, sizeof(cm->committed), "%s", f[4]);
					snprintf(cm->message, sizeof(cm->message), "%s", f[5]);
					char url_buf[256];
					snprintf(url_buf, sizeof(url_buf), "https://github.com/%s/commit/%s", st->repo, cm->sha);
					memcpy(cm->url, url_buf, sizeof(cm->url));
					cm->committed_ms = parse_iso8601_ms(cm->committed);
				}
			}
			if (!rec_end) break;
			p = rec_end + 1;
		}
		free(log_out);
	}

	const char *rev_args[] = {"git", "-C", st->checkout, "rev-list", "-1000", "HEAD", NULL};
	size_t rev_len = 0;
	char *rev_out = pm_run_git(st->checkout, rev_args, 1024 * 1024, &rev_len);
	st->local_history_count = 0;
	if (rev_out) {
		char *p = rev_out;
		while (*p && st->local_history_count < PM_LOCAL_HISTORY) {
			char *nl = strchr(p, '\n');
			if (nl) *nl = '\0';
			if (strlen(p) == 40) {
				snprintf(st->local_history[st->local_history_count++], 41, "%s", p);
			}
			if (!nl) break;
			p = nl + 1;
		}
		free(rev_out);
	}
}

static int pm_is_deployed_locked(const pm_state *st, const char *sha) {
	for (size_t i = 0; i < st->local_history_count; i++) {
		if (strcmp(st->local_history[i], sha) == 0) return 1;
	}
	return 0;
}

typedef struct pm_merged_row {
	pm_commit cm;
	int deployed;
	char avatar_path[64];
} pm_merged_row;

static int cmp_merged_desc(const void *a, const void *b) {
	const pm_merged_row *ra = a;
	const pm_merged_row *rb = b;
	if (rb->cm.committed_ms > ra->cm.committed_ms) return 1;
	if (rb->cm.committed_ms < ra->cm.committed_ms) return -1;
	return 0;
}

static void pm_rebuild_answer_locked(pm_state *st) {
	if (!st->gh_count && !st->local_count) return;
	int known = (st->local_count > 0);
	pm_merged_row rows[PM_MAX_COMMITS * 2];
	size_t nrows = 0;

	for (size_t i = 0; i < st->gh_count; i++) {
		pm_merged_row *r = &rows[nrows++];
		memset(r, 0, sizeof(*r));
		r->cm = st->gh_commits[i];
		r->deployed = known ? pm_is_deployed_locked(st, r->cm.sha) : -1;
		char raw_av[256];
		if (r->cm.avatar[0]) {
			snprintf(raw_av, sizeof(raw_av), "%s", r->cm.avatar);
		} else {
			pm_avatar_of_locked(st, r->cm.email, raw_av);
		}
		if (raw_av[0]) pm_register_avatar_locked(st, raw_av, r->avatar_path);
	}
	for (size_t i = 0; i < st->local_count; i++) {
		const pm_commit *lc = &st->local_commits[i];
		size_t idx = nrows;
		for (size_t j = 0; j < nrows; j++) {
			if (strcmp(rows[j].cm.sha, lc->sha) == 0) {
				idx = j;
				break;
			}
		}
		if (idx == nrows) nrows++;
		pm_merged_row *r = &rows[idx];
		memset(r, 0, sizeof(*r));
		r->cm = *lc;
		r->deployed = 1;
		char raw_av[256];
		pm_avatar_of_locked(st, r->cm.email, raw_av);
		if (raw_av[0]) pm_register_avatar_locked(st, raw_av, r->avatar_path);
	}

	qsort(rows, nrows, sizeof(rows[0]), cmp_merged_desc);
	if (nrows > PM_MAX_COMMITS) nrows = PM_MAX_COMMITS;

	pm_sb sb = {0};
	(void)pm_sb_str(&sb, "{\"repo\":", PM_HTTP_MAX_BYTES);
	(void)pm_sb_json_str(&sb, st->repo, PM_HTTP_MAX_BYTES);
	(void)pm_sb_str(&sb, ",\"url\":\"https://github.com/", PM_HTTP_MAX_BYTES);
	(void)pm_sb_str(&sb, st->repo, PM_HTTP_MAX_BYTES);
	(void)pm_sb_str(&sb, "\",\"commits\":[", PM_HTTP_MAX_BYTES);
	for (size_t i = 0; i < nrows; i++) {
		const pm_merged_row *r = &rows[i];
		char short_sha[8];
		snprintf(short_sha, sizeof(short_sha), "%.7s", r->cm.sha);
		if (i > 0) (void)pm_sb_append(&sb, ",", 1, PM_HTTP_MAX_BYTES);
		(void)pm_sb_str(&sb, "{\"sha\":", PM_HTTP_MAX_BYTES);
		(void)pm_sb_json_str(&sb, short_sha, PM_HTTP_MAX_BYTES);
		(void)pm_sb_str(&sb, ",\"url\":", PM_HTTP_MAX_BYTES);
		(void)pm_sb_json_str(&sb, r->cm.url, PM_HTTP_MAX_BYTES);
		(void)pm_sb_str(&sb, ",\"message\":", PM_HTTP_MAX_BYTES);
		(void)pm_sb_json_str(&sb, r->cm.message, PM_HTTP_MAX_BYTES);
		(void)pm_sb_str(&sb, ",\"author\":", PM_HTTP_MAX_BYTES);
		(void)pm_sb_json_str(&sb, r->cm.author, PM_HTTP_MAX_BYTES);
		(void)pm_sb_str(&sb, ",\"avatar\":", PM_HTTP_MAX_BYTES);
		if (r->avatar_path[0])
			(void)pm_sb_json_str(&sb, r->avatar_path, PM_HTTP_MAX_BYTES);
		else
			(void)pm_sb_str(&sb, "null", PM_HTTP_MAX_BYTES);
		(void)pm_sb_str(&sb, ",\"date\":", PM_HTTP_MAX_BYTES);
		(void)pm_sb_json_str(&sb, r->cm.date, PM_HTTP_MAX_BYTES);
		if (known) {
			(void)pm_sb_str(&sb, r->deployed == 1 ? ",\"deployed\":true" : ",\"deployed\":false", PM_HTTP_MAX_BYTES);
		}
		(void)pm_sb_append(&sb, "}", 1, PM_HTTP_MAX_BYTES);
	}
	(void)pm_sb_append(&sb, "]", 1, PM_HTTP_MAX_BYTES);
	if (st->polling) {
		char live[128];
		snprintf(live, sizeof(live), ",\"live\":{\"stream\":\"/api/commits/stream\",\"interval\":%lld}",
		         (long long)st->interval_ms);
		(void)pm_sb_str(&sb, live, PM_HTTP_MAX_BYTES);
	}
	(void)pm_sb_str(&sb, "}\n", PM_HTTP_MAX_BYTES);

	if (!sb.err && sb.data) {
		st->commits_count = nrows;
		int changed = (!st->answer_json || st->answer_len != sb.len || memcmp(st->answer_json, sb.data, sb.len) != 0);
		free(st->answer_json);
		st->answer_json = sb.data;
		st->answer_len = sb.len;
		if (changed) st->answer_gen++;
		if (changed && st->sse_subs) {
			pm_sb frame = {0};
			size_t alen = st->answer_len;
			while (alen > 0 && st->answer_json[alen - 1] == '\n') alen--;
			(void)pm_sb_str(&frame, "event: commits\ndata: ", PM_HTTP_MAX_BYTES);
			(void)pm_sb_append(&frame, st->answer_json, alen, PM_HTTP_MAX_BYTES);
			(void)pm_sb_str(&frame, "\n\n", PM_HTTP_MAX_BYTES);
			if (!frame.err && frame.data && frame.len > 0) {
				for (pm_sse_sub *sub = st->sse_subs; sub; sub = sub->next) {
					if (!sub->sending_init && sub->stream && sub->stream->send) {
						(void)sub->stream->send(sub->stream, frame.data, frame.len);
					}
				}
			}
			pm_sb_free(&frame);
		}
	} else {
		pm_sb_free(&sb);
	}
}

static void pm_poll_once(pm_state *st) {
	char url[512];
	char hdrs[768];
	pthread_mutex_lock(&st->mu);
	snprintf(url, sizeof(url), "%s/repos/%s/commits?per_page=%d", st->api_base, st->repo, PM_MAX_COMMITS);
	int n = snprintf(hdrs, sizeof(hdrs), "User-Agent: stomp-demo\r\nAccept: application/vnd.github+json\r\n");
	if (st->etag[0] && n > 0 && (size_t)n < sizeof(hdrs)) {
		n += snprintf(hdrs + n, sizeof(hdrs) - (size_t)n, "If-None-Match: %s\r\n", st->etag);
	}
	if (st->token[0] && n > 0 && (size_t)n < sizeof(hdrs)) {
		n += snprintf(hdrs + n, sizeof(hdrs) - (size_t)n, "Authorization: Bearer %s\r\n", st->token);
	}
	st->last_asked_ms = pm_wall_ms(st);
	pthread_mutex_unlock(&st->mu);

	pm_http_resp resp;
	int rc = pm_http_get(url, hdrs, 8000, PM_HTTP_MAX_BYTES, &resp);
	int64_t now = pm_wall_ms(st);

	pthread_mutex_lock(&st->mu);
	st->checked_at_ms = now;
	if (rc != 0) {
		st->failures++;
		snprintf(st->last_error, sizeof(st->last_error), "network error");
	} else {
		if (resp.has_remaining) {
			st->has_remaining = 1;
			st->remaining = resp.remaining;
		}
		if (resp.reset_ms > 0) st->reset_ms = resp.reset_ms;
		if (resp.status == 304) {
			st->last_error[0] = '\0';
			st->failures = 0;
		} else if (resp.status >= 200 && resp.status < 300 && resp.body) {
			parse_gh_commits_json(st, (const char *)resp.body, resp.body_len);
			if (resp.etag[0]) snprintf(st->etag, sizeof(st->etag), "%s", resp.etag);
			st->last_error[0] = '\0';
			st->failures = 0;
		} else {
			st->failures++;
			int64_t backoff = st->interval_ms * (1LL << (st->failures > 10 ? 10 : st->failures));
			if (backoff > PM_MAX_BACKOFF_MS) backoff = PM_MAX_BACKOFF_MS;
			if (backoff < 60000) backoff = 60000;
			if (resp.retry_after_ms > 0)
				st->retry_at_ms = now + resp.retry_after_ms;
			else if (st->has_remaining && st->remaining == 0 && st->reset_ms > now)
				st->retry_at_ms = st->reset_ms;
			else
				st->retry_at_ms = now + backoff;
			snprintf(st->last_error, sizeof(st->last_error), "GitHub answered %d", resp.status);
		}
	}
	if (now - st->local_at_ms > 30000) pm_read_local_locked(st);
	pm_rebuild_answer_locked(st);
	pthread_mutex_unlock(&st->mu);
	free(resp.body);
}

static int64_t pm_next_poll_ms_locked(const pm_state *st, int64_t now) {
	int64_t at = st->checked_at_ms + st->interval_ms;
	if (st->failures > 0) {
		int64_t bo = st->interval_ms * (1LL << (st->failures > 10 ? 10 : st->failures));
		if (bo > PM_MAX_BACKOFF_MS) bo = PM_MAX_BACKOFF_MS;
		if (st->checked_at_ms + bo > at) at = st->checked_at_ms + bo;
	}
	if (st->has_remaining && st->reset_ms > now) {
		int spare = st->remaining - (st->token[0] ? 0 : PM_RESERVE);
		int64_t budget_at = spare > 0 ? st->checked_at_ms + (st->reset_ms - st->checked_at_ms) / spare
		                              : st->reset_ms + 1000;
		if (budget_at > at) at = budget_at;
	}
	if (st->retry_at_ms > at) at = st->retry_at_ms;
	return at;
}

static void *pm_poller_main(void *arg) {
	pm_state *st = arg;
	while (!atomic_load_explicit(&st->stop, memory_order_relaxed)) {
		pm_poll_once(st);
		if (atomic_load_explicit(&st->stop, memory_order_relaxed)) break;
		pthread_mutex_lock(&st->mu);
		int64_t now = pm_wall_ms(st);
		int64_t target = pm_next_poll_ms_locked(st, now);
		int64_t wait_ms = target > now ? target - now : 1000;
		if (wait_ms > 60000) wait_ms = 60000;
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_sec += wait_ms / 1000;
		ts.tv_nsec += (wait_ms % 1000) * 1000000L;
		if (ts.tv_nsec >= 1000000000L) {
			ts.tv_sec++;
			ts.tv_nsec -= 1000000000L;
		}
		if (!atomic_load_explicit(&st->stop, memory_order_relaxed)) pthread_cond_timedwait(&st->cond, &st->mu, &ts);
		pthread_mutex_unlock(&st->mu);
	}
	return NULL;
}

static void pm_ensure_poller(pm_state *st) {
	pthread_mutex_lock(&st->mu);
	if (st->polling && !st->poller_started && !atomic_load_explicit(&st->stop, memory_order_relaxed)) {
		st->poller_started = 1;
		if (pthread_create(&st->poller_thread, NULL, pm_poller_main, st) != 0) {
			st->poller_started = 0;
		}
	}
	pthread_mutex_unlock(&st->mu);
}

/* ---- Tor snapshot loader (demo/torSnapshot.js) ---- */

static uint8_t *pm_read_file(const char *path, size_t max_bytes, size_t *out_len) {
	*out_len = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (size_t)st.st_size > max_bytes) {
		close(fd);
		return NULL;
	}
	size_t sz = (size_t)st.st_size;
	uint8_t *buf = malloc(sz ? sz + 1 : 1);
	if (!buf) {
		close(fd);
		return NULL;
	}
	size_t got = 0;
	while (got < sz) {
		ssize_t n = read(fd, buf + got, sz - got);
		if (n > 0) {
			got += (size_t)n;
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else {
			free(buf);
			close(fd);
			return NULL;
		}
	}
	close(fd);
	buf[got] = '\0';
	*out_len = got;
	return buf;
}

static void pm_tor_snap_clear(pm_tor_snap *sn) {
	free(sn->raw);
	free(sn->gz);
	free(sn->br);
	memset(sn, 0, sizeof(*sn));
}

static void pm_join_path(char *dst, size_t cap, const char *dir, size_t dlen, const char *name, size_t nlen) {
	if (dlen + 1 + nlen >= cap) {
		dst[0] = '\0';
		return;
	}
	memcpy(dst, dir, dlen);
	dst[dlen] = '/';
	memcpy(dst + dlen + 1, name, nlen + 1);
}

static int pm_tor_snap_refresh_locked(pm_state *st) {
	if (!st->tor_dir[0]) return 0;
	size_t dlen = strlen(st->tor_dir);
	char meta_path[600];
	pm_join_path(meta_path, sizeof(meta_path), st->tor_dir, dlen, "bootstrap.json", 14);
	if (!meta_path[0]) return 0;
	struct stat mst;
	if (stat(meta_path, &mst) != 0) {
		pm_tor_snap_clear(&st->snap);
		return 0;
	}
	if (st->snap.loaded && st->snap.meta_mtime_sec == (int64_t)mst.st_mtime &&
	    st->snap.meta_size == (int64_t)mst.st_size) {
		return 1;
	}
	pm_tor_snap_clear(&st->snap);
	size_t mlen = 0;
	uint8_t *mbuf = pm_read_file(meta_path, 65536, &mlen);
	if (!mbuf) return 0;

	int64_t bytes = 0, valid_until = 0;
	char sha256[128] = "";
	int ok = pm_json_find_i64((const char *)mbuf, mlen, "bytes", &bytes) &&
	         pm_json_find_i64((const char *)mbuf, mlen, "validUntil", &valid_until) &&
	         pm_json_find_str((const char *)mbuf, mlen, "sha256", sha256, sizeof(sha256)) && strlen(sha256) >= 32;
	free(mbuf);
	if (!ok || bytes < 0) return 0;

	char p_raw[600], p_gz[600], p_br[600];
	pm_join_path(p_raw, sizeof(p_raw), st->tor_dir, dlen, "bootstrap.zip", 13);
	pm_join_path(p_gz, sizeof(p_gz), st->tor_dir, dlen, "bootstrap.zip.gz", 16);
	pm_join_path(p_br, sizeof(p_br), st->tor_dir, dlen, "bootstrap.zip.br", 16);

	size_t rlen = 0;
	uint8_t *raw = pm_read_file(p_raw, PM_SNAP_MAX_BYTES, &rlen);
	if (!raw || rlen != (size_t)bytes) {
		free(raw);
		return 0;
	}
	st->snap.raw = raw;
	st->snap.raw_len = rlen;
	st->snap.raw_bytes = (size_t)bytes;
	st->snap.gz = pm_read_file(p_gz, PM_SNAP_MAX_BYTES, &st->snap.gz_len);
	st->snap.br = pm_read_file(p_br, PM_SNAP_MAX_BYTES, &st->snap.br_len);
	st->snap.valid_until_ms = valid_until;
	snprintf(st->snap.etag, sizeof(st->snap.etag), "\"%.32s\"", sha256);
	st->snap.meta_mtime_sec = (int64_t)mst.st_mtime;
	st->snap.meta_mtime_nsec = 0;
	st->snap.meta_size = (int64_t)mst.st_size;
	st->snap.loaded = 1;
	return 1;
}

static int pm_accepts_encoding(const char *hdr, const char *enc) {
	if (!hdr || !*hdr) return 0;
	size_t elen = strlen(enc);
	const char *p = hdr;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *part_end = strchr(p, ',');
		if (!part_end) part_end = p + strlen(p);
		const char *semi = memchr(p, ';', (size_t)(part_end - p));
		const char *name_end = semi ? semi : part_end;
		while (name_end > p && (name_end[-1] == ' ' || name_end[-1] == '\t')) name_end--;
		if ((size_t)(name_end - p) == elen && strncasecmp(p, enc, elen) == 0) {
			// Check for q=0 refusal
			int refused = 0;
			if (semi) {
				const char *q = semi + 1;
				while (q < part_end) {
					while (q < part_end && (*q == ' ' || *q == '\t' || *q == ';')) q++;
					if (q + 3 <= part_end && (q[0] == 'q' || q[0] == 'Q') && q[1] == '=' && q[2] == '0') {
						const char *v = q + 3;
						if (v < part_end && *v == '.') {
							v++;
							while (v < part_end && *v == '0') v++;
						}
						if (v >= part_end || *v == ';' || *v == ' ' || *v == '\t') refused = 1;
					}
					const char *next_s = memchr(q, ';', (size_t)(part_end - q));
					if (!next_s) break;
					q = next_s + 1;
				}
			}
			return !refused;
		}
		p = *part_end ? part_end + 1 : part_end;
	}
	return 0;
}

/* ---- Chrome user-agent cache (demo/userAgent.js) ---- */

static int pm_ua_is_valid_version(const char *s) {
	if (!s || !*s) return 0;
	const char *p = s;
	for (int part = 0; part < 4; part++) {
		if (!isdigit((unsigned char)*p)) return 0;
		while (isdigit((unsigned char)*p)) p++;
		if (part < 3) {
			if (*p != '.') return 0;
			p++;
		}
	}
	return *p == '\0';
}

static int pm_ua_extract_chrome_version(const char *ua, char *out, size_t cap) {
	if (!ua || !*ua || cap < 8) return 0;
	const char *p = ua;
	while ((p = strstr(p, "Chrome/")) != NULL) {
		const char *s = p + 7;
		const char *q = s;
		int ok = 1;
		for (int part = 0; part < 4; part++) {
			if (!isdigit((unsigned char)*q)) {
				ok = 0;
				break;
			}
			while (isdigit((unsigned char)*q)) q++;
			if (part < 3) {
				if (*q != '.') {
					ok = 0;
					break;
				}
				q++;
			}
		}
		if (ok) {
			size_t len = (size_t)(q - s);
			if (len >= cap) return 0;
			memcpy(out, s, len);
			out[len] = '\0';
			return 1;
		}
		p += 7;
	}
	return 0;
}

static int pm_ua_is_word_ch(unsigned char c) {
	return isalnum(c) || c == '_';
}

static int pm_ua_has_android_word(const char *ua) {
	if (!ua) return 0;
	const char *p = ua;
	while ((p = strstr(p, "Android")) != NULL) {
		int left_ok = (p == ua) || !pm_ua_is_word_ch((unsigned char)p[-1]);
		int right_ok = (p[7] == '\0') || !pm_ua_is_word_ch((unsigned char)p[7]);
		if (left_ok && right_ok) return 1;
		p += 7;
	}
	return 0;
}

static void pm_ua_format(int is_mobile, const char *version, char *out, size_t cap) {
	if (is_mobile) {
		snprintf(out, cap,
		         "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/%s Mobile "
		         "Safari/537.36",
		         version);
	} else {
		snprintf(out, cap,
		         "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/%s Safari/537.36",
		         version);
	}
}

static int pm_ua_parse_version_json(const char *json, size_t len, char *out, size_t cap) {
	const char *p = json;
	const char *end = json + len;
	pm_jws(&p, end);
	if (p >= end || *p != '{') return 0;
	p++;
	for (;;) {
		pm_jws(&p, end);
		if (p >= end || *p == '}') return 0;
		char k[64];
		if (pm_jstr(&p, end, k, sizeof(k)) != 0) return 0;
		pm_jws(&p, end);
		if (p >= end || *p != ':') return 0;
		p++;
		pm_jws(&p, end);
		if (strcmp(k, "versions") == 0 && p < end && *p == '[') {
			p++;
			pm_jws(&p, end);
			if (p >= end || *p != '{') return 0;
			p++;
			for (;;) {
				pm_jws(&p, end);
				if (p >= end || *p == '}') return 0;
				char vk[64];
				if (pm_jstr(&p, end, vk, sizeof(vk)) != 0) return 0;
				pm_jws(&p, end);
				if (p >= end || *p != ':') return 0;
				p++;
				pm_jws(&p, end);
				if (strcmp(vk, "version") == 0 && p < end && *p == '"') {
					char ver[64] = "";
					if (pm_jstr(&p, end, ver, sizeof(ver)) == 0 && pm_ua_is_valid_version(ver)) {
						snprintf(out, cap, "%s", ver);
						return 1;
					}
					return 0;
				}
				if (pm_jskip(&p, end, 2) != 0) return 0;
				pm_jws(&p, end);
				if (p < end && *p == ',') p++;
			}
		}
		if (pm_jskip(&p, end, 1) != 0) return 0;
		pm_jws(&p, end);
		if (p < end && *p == ',') p++;
	}
}

static void *pm_ua_refresh_main(void *arg) {
	pm_state *st = arg;
	char base[256];
	pthread_mutex_lock(&st->mu);
	snprintf(base, sizeof(base), "%s", st->ua_api);
	pthread_mutex_unlock(&st->mu);

	static const char *const platforms[2] = {"linux", "android"};
	char fetched[2][64] = {"", ""};
	int ok[2] = {0, 0};

	for (int i = 0; i < 2; i++) {
		if (atomic_load_explicit(&st->stop, memory_order_relaxed)) break;
		char url[512];
		snprintf(url, sizeof(url), "%s/%s/channels/stable/versions?page_size=1", base, platforms[i]);
		pm_http_resp resp;
		if (pm_http_get_cancel(url, "Accept: application/json\r\n", PM_UA_TIMEOUT_MS, 256u * 1024u, &st->stop, &resp) ==
		    0) {
			if (resp.status >= 200 && resp.status < 300 && resp.body && resp.body_len > 0) {
				ok[i] = pm_ua_parse_version_json((const char *)resp.body, resp.body_len, fetched[i],
				                                 sizeof(fetched[i]));
			}
			free(resp.body);
		}
	}

	pthread_mutex_lock(&st->mu);
	if (ok[0]) snprintf(st->ua_linux, sizeof(st->ua_linux), "%s", fetched[0]);
	if (ok[1]) snprintf(st->ua_android, sizeof(st->ua_android), "%s", fetched[1]);
	// A failed attempt is cached too, so visitors cannot stampede it.
	st->ua_checked_at_ms = pm_wall_ms(st);
	st->ua_refreshing = 0;
	pthread_mutex_unlock(&st->mu);
	return NULL;
}

static void pm_ua_maybe_refresh_locked(pm_state *st) {
	if (!st->ua_enabled || st->ua_has_fixed || st->ua_refreshing || atomic_load_explicit(&st->stop, memory_order_relaxed)) return;
	int64_t now = pm_wall_ms(st);
	if (st->ua_checked_at_ms != 0 && (now - st->ua_checked_at_ms) < PM_UA_TTL_MS) return;
	if (st->ua_thread_started) {
		pthread_t old = st->ua_thread;
		st->ua_thread_started = 0;
		pthread_mutex_unlock(&st->mu);
		pthread_join(old, NULL);
		pthread_mutex_lock(&st->mu);
		if (!st->ua_enabled || st->ua_has_fixed || st->ua_refreshing || atomic_load_explicit(&st->stop, memory_order_relaxed)) return;
		now = pm_wall_ms(st);
		if (st->ua_checked_at_ms != 0 && (now - st->ua_checked_at_ms) < PM_UA_TTL_MS) return;
	}
	st->ua_refreshing = 1;
	st->ua_thread_started = 1;
	if (pthread_create(&st->ua_thread, NULL, pm_ua_refresh_main, st) != 0) {
		st->ua_refreshing = 0;
		st->ua_thread_started = 0;
		st->ua_checked_at_ms = now;
	}
}

/* ---- Module lifecycle ---- */

static void *pm_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	pm_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	pthread_mutex_init(&st->mu, NULL);
	pthread_cond_init(&st->cond, NULL);
	atomic_init(&st->stop, 0);
	atomic_init(&st->requests_total, 0);
	atomic_init(&st->sse_subscribers, 0);
	if (host) {
		st->now_ms = host->now_ms;
		st->wall_sec = host->wall_sec;
		st->clock_ud = host->clock_ud;
		st->redis = host->redis;
		if (host->arg && host->arg[0] && safe_js_str(host->arg)) {
			snprintf(st->relay_url, sizeof(st->relay_url), "%s", host->arg);
		}
	}
	st->boot_ms = pm_now(st);

	// Chrome user-agent config (demo/userAgent.js + demo/server.js)
	const char *env_live_ua = getenv("STOMP_LIVE_USER_AGENT");
	st->ua_enabled = !(env_live_ua && strcmp(env_live_ua, "0") == 0);
	snprintf(st->ua_linux, sizeof(st->ua_linux), "%s", PM_UA_FALLBACK_VERSION);
	snprintf(st->ua_android, sizeof(st->ua_android), "%s", PM_UA_FALLBACK_VERSION);
	const char *env_ua_api = getenv("STOMP_CHROME_VERSION_API");
	snprintf(st->ua_api, sizeof(st->ua_api), "%s", (env_ua_api && env_ua_api[0]) ? env_ua_api : PM_UA_DEFAULT_API);
	size_t ual = strlen(st->ua_api);
	while (ual > 0 && st->ua_api[ual - 1] == '/') st->ua_api[--ual] = '\0';

	if (st->ua_enabled) {
		const char *env_ua = getenv("STOMP_USER_AGENT");
		if (env_ua && env_ua[0]) {
			if (!pm_ua_extract_chrome_version(env_ua, st->ua_fixed_version, sizeof(st->ua_fixed_version))) {
				if (err && err_cap) {
					snprintf(err, err_cap, "STOMP_USER_AGENT must contain Chrome/<full version>");
				}
				pthread_cond_destroy(&st->cond);
				pthread_mutex_destroy(&st->mu);
				free(st);
				return NULL;
			}
			st->ua_has_fixed = 1;
			st->ua_fixed_mobile = pm_ua_has_android_word(env_ua);
			snprintf(st->ua_override, sizeof(st->ua_override), "%s", env_ua);
		}
	}

	// Repo & GitHub API config (matching demo/server.js + demo/commits.js)
	const char *env_repo = getenv("STOMP_REPO");
	snprintf(st->repo, sizeof(st->repo), "%s", (env_repo && env_repo[0]) ? env_repo : "Fracital/powerMouse");
	const char *env_tok = getenv("GITHUB_TOKEN");
	if (env_tok && env_tok[0]) snprintf(st->token, sizeof(st->token), "%s", env_tok);
	const char *env_api = getenv("STOMP_GITHUB_API");
	if (env_api && strcmp(env_api, "off") == 0) {
		st->polling = 0;
	} else if (env_api && env_api[0]) {
		st->polling = 1;
		snprintf(st->api_base, sizeof(st->api_base), "%s", env_api);
	} else {
		// Default off until explicitly configured so unit tests / offline runs never hit GitHub.
		st->polling = 0;
		snprintf(st->api_base, sizeof(st->api_base), "https://api.github.com");
	}
	// Strip trailing slashes from api_base
	size_t abl = strlen(st->api_base);
	while (abl > 0 && st->api_base[abl - 1] == '/') st->api_base[--abl] = '\0';

	if (st->polling) {
		if (strcmp(st->api_base, "https://api.github.com") == 0) {
			snprintf(st->avatar_host, sizeof(st->avatar_host), "https://avatars.githubusercontent.com");
		} else {
			snprintf(st->avatar_host, sizeof(st->avatar_host), "%s/avatars", st->api_base);
		}
	}

	const char *env_poll = getenv("STOMP_GITHUB_POLL_MS");
	int64_t poll_ms = env_poll ? (int64_t)strtoll(env_poll, NULL, 10) : 60000;
	st->interval_ms = poll_ms >= 500 ? poll_ms : 60000;

	const char *env_co = getenv("STOMP_CHECKOUT");
	if (env_co && env_co[0]) snprintf(st->checkout, sizeof(st->checkout), "%s", env_co);

	const char *env_pub = getenv("STOMP_PUBLIC_DIR");
	if (!env_pub || !env_pub[0]) env_pub = getenv("STOMP_PUBLIC_ROOT");
	if (!env_pub || !env_pub[0]) env_pub = env_co;
	if (env_pub && env_pub[0]) snprintf(st->public_root, sizeof(st->public_root), "%s", env_pub);

	const char *env_tor = getenv("STOMP_TOR_BOOTSTRAP");
	if (env_tor && env_tor[0] && strcmp(env_tor, "0") != 0) {
		snprintf(st->tor_dir, sizeof(st->tor_dir), "%s", env_tor);
	}

	const char *env_wt = getenv("STOMP_WT_UPSTREAM");
	if (env_wt && env_wt[0]) snprintf(st->wt_upstream, sizeof(st->wt_upstream), "%s", env_wt);
	const char *env_wp = getenv("STOMP_WISP_PORT");
	if (env_wp && env_wp[0]) {
		long pv = strtol(env_wp, NULL, 10);
		if (pv > 0 && pv <= 65535) st->wt_port = (uint16_t)pv;
	}

	pthread_mutex_lock(&st->mu);
	if (st->checkout[0]) {
		pm_read_local_locked(st);
		pm_rebuild_answer_locked(st);
	}
	// Warm the UA cache immediately only when explicitly configured (API override or STOMP_LIVE_USER_AGENT=1).
	if (st->ua_enabled && !st->ua_has_fixed &&
	    ((env_ua_api && env_ua_api[0]) || (env_live_ua && strcmp(env_live_ua, "1") == 0))) {
		pm_ua_maybe_refresh_locked(st);
	}
	pthread_mutex_unlock(&st->mu);
	return st;
}

static int pm_sse_open(void *app_ud, hw_app_sse_stream *stream) {
	pm_state *st = app_ud;
	if (!st || !stream) return -1;
	pm_sse_sub *sub = calloc(1, sizeof(*sub));
	if (!sub) return -1;
	sub->stream = stream;
	sub->sending_init = 1;
	pthread_mutex_lock(&st->mu);
	if (atomic_load_explicit(&st->stop, memory_order_relaxed)) {
		pthread_mutex_unlock(&st->mu);
		free(sub);
		return -1;
	}
	sub->next = st->sse_subs;
	st->sse_subs = sub;
	atomic_fetch_add_explicit(&st->sse_subscribers, 1, memory_order_relaxed);
	pm_sb frame = {0};
	uint64_t init_gen = st->answer_gen;
	if (st->answer_json && st->answer_len > 0) {
		size_t alen = st->answer_len;
		while (alen > 0 && st->answer_json[alen - 1] == '\n') alen--;
		(void)pm_sb_str(&frame, "event: commits\ndata: ", PM_HTTP_MAX_BYTES);
		(void)pm_sb_append(&frame, st->answer_json, alen, PM_HTTP_MAX_BYTES);
		(void)pm_sb_str(&frame, "\n\n", PM_HTTP_MAX_BYTES);
	}
	pthread_mutex_unlock(&st->mu);
	if (!frame.err && frame.data && frame.len > 0 && stream->send) {
		(void)stream->send(stream, frame.data, frame.len);
	}
	pm_sb_free(&frame);
	pm_sb catchup = {0};
	pthread_mutex_lock(&st->mu);
	if (st->answer_gen != init_gen && st->answer_json && st->answer_len > 0) {
		size_t alen = st->answer_len;
		while (alen > 0 && st->answer_json[alen - 1] == '\n') alen--;
		(void)pm_sb_str(&catchup, "event: commits\ndata: ", PM_HTTP_MAX_BYTES);
		(void)pm_sb_append(&catchup, st->answer_json, alen, PM_HTTP_MAX_BYTES);
		(void)pm_sb_str(&catchup, "\n\n", PM_HTTP_MAX_BYTES);
	}
	sub->sending_init = 0;
	pthread_mutex_unlock(&st->mu);
	if (!catchup.err && catchup.data && catchup.len > 0 && stream->send) {
		(void)stream->send(stream, catchup.data, catchup.len);
	}
	pm_sb_free(&catchup);
	return 0;
}

static void pm_sse_close(void *app_ud, hw_app_sse_stream *stream) {
	pm_state *st = app_ud;
	if (!st || !stream) return;
	pm_sse_sub *dead = NULL;
	pthread_mutex_lock(&st->mu);
	pm_sse_sub **pp = &st->sse_subs;
	while (*pp) {
		if ((*pp)->stream == stream) {
			dead = *pp;
			*pp = dead->next;
			atomic_fetch_sub_explicit(&st->sse_subscribers, 1, memory_order_relaxed);
			break;
		}
		pp = &(*pp)->next;
	}
	pthread_mutex_unlock(&st->mu);
	free(dead);
}

static int pm_serve_install_script(pm_state *st, const char *filename, const hw_app_http_req *req,
                                   hw_app_http_resp *resp) {
	if (!st->public_root[0]) {
		resp->status = 404;
		pm_set_no_store(resp);
		return 1;
	}
	char root_real[4096];
	if (!realpath(st->public_root, root_real)) {
		resp->status = 404;
		pm_set_no_store(resp);
		return 1;
	}
	char candidate[4096];
	int cn = snprintf(candidate, sizeof(candidate), "%s/%s", root_real, filename);
	if (cn <= 0 || (size_t)cn >= sizeof(candidate)) {
		resp->status = 404;
		pm_set_no_store(resp);
		return 1;
	}
	char file_real[4096];
	if (!realpath(candidate, file_real)) {
		resp->status = 404;
		pm_set_no_store(resp);
		return 1;
	}
	size_t rlen = strlen(root_real);
	int inside = (rlen == 1 && root_real[0] == '/')
	                 ? (file_real[0] == '/' && strchr(file_real + 1, '/') == NULL)
	                 : (strncmp(file_real, root_real, rlen) == 0 && file_real[rlen] == '/' &&
	                    strcmp(file_real + rlen + 1, filename) == 0);
	if (!inside) {
		resp->status = 404;
		pm_set_no_store(resp);
		return 1;
	}
	int fd = open(file_real, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) {
		resp->status = 404;
		pm_set_no_store(resp);
		return 1;
	}
	struct stat sb;
	if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0 || (uint64_t)sb.st_size > PM_INSTALL_MAX_BYTES) {
		close(fd);
		resp->status = 404;
		pm_set_no_store(resp);
		return 1;
	}
	resp->status = 200;
	memcpy(resp->content_type, "text/plain; charset=utf-8", sizeof("text/plain; charset=utf-8"));
	pm_add_hdr(resp, "Cache-Control: no-cache");
	pm_add_hdr(resp, "X-Content-Type-Options: nosniff");
	if (strcmp(req->method, "HEAD") == 0) {
		resp->has_head_len = 1;
		resp->head_content_length = (uint64_t)sb.st_size;
		close(fd);
		return 1;
	}
	size_t fsz = (size_t)sb.st_size;
	uint8_t *buf = fsz > 0 ? malloc(fsz) : NULL;
	if (fsz > 0 && !buf) {
		close(fd);
		return -1;
	}
	size_t off = 0;
	while (off < fsz) {
		ssize_t n = read(fd, buf + off, fsz - off);
		if (n <= 0) {
			if (n < 0 && errno == EINTR) continue;
			free(buf);
			close(fd);
			return -1;
		}
		off += (size_t)n;
	}
	close(fd);
	int rc = hw_app_http_resp_set_body(resp, buf ? buf : (const uint8_t *)"", fsz);
	free(buf);
	return rc == 0 ? 1 : -1;
}

/* ---- HTTP handler ---- */

static int pm_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	pm_state *st = state;
	if (!st || !req || !req->path || !resp) return 0;
	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) return 0;

	if (strcmp(req->path, "/config.js") == 0) {
		atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed);
		pm_sb js = {0};
		(void)pm_sb_str(&js, "window.BROWSER_CONFIG = {\"http3\":true,\"webTransport\":true,\"shieldsDefaults\":true",
		                65536);
		if (st->relay_url[0]) {
			(void)pm_sb_str(&js, ",\"relay\":", 65536);
			(void)pm_sb_json_str(&js, st->relay_url, 65536);
		}
		pthread_mutex_lock(&st->mu);
		if (st->ua_enabled) {
			char desktop_ua[640];
			char mobile_ua[640];
			if (st->ua_has_fixed) {
				if (st->ua_fixed_mobile) {
					pm_ua_format(0, st->ua_fixed_version, desktop_ua, sizeof(desktop_ua));
					snprintf(mobile_ua, sizeof(mobile_ua), "%s", st->ua_override);
				} else {
					snprintf(desktop_ua, sizeof(desktop_ua), "%s", st->ua_override);
					pm_ua_format(1, st->ua_fixed_version, mobile_ua, sizeof(mobile_ua));
				}
			} else {
				pm_ua_maybe_refresh_locked(st);
				pm_ua_format(0, st->ua_linux, desktop_ua, sizeof(desktop_ua));
				pm_ua_format(1, st->ua_android, mobile_ua, sizeof(mobile_ua));
			}
			(void)pm_sb_str(&js, ",\"userAgent\":{\"desktop\":", 65536);
			(void)pm_sb_json_str(&js, desktop_ua, 65536);
			(void)pm_sb_str(&js, ",\"mobile\":", 65536);
			(void)pm_sb_json_str(&js, mobile_ua, 65536);
			(void)pm_sb_str(&js, "}", 65536);
		}
		pthread_mutex_unlock(&st->mu);
		(void)pm_sb_str(
		    &js,
		    ",\"transports\":{\"primary\":\"/transport/\",\"secondary\":\"/fallback/\",\"holywisp\":\"/holywisp/\"}};\n",
		    65536);
		if (js.err || !js.data) {
			pm_sb_free(&js);
			return -1;
		}
		resp->status = 200;
		memcpy(resp->content_type, "application/javascript; charset=utf-8",
		       sizeof("application/javascript; charset=utf-8"));
		pm_set_no_store(resp);
		int rc = hw_app_http_resp_set_body(resp, js.data, js.len);
		pm_sb_free(&js);
		return rc == 0 ? 1 : -1;
	}

	if (strcmp(req->path, "/install.sh") == 0) {
		atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed);
		return pm_serve_install_script(st, "install.sh", req, resp);
	}

	if (strcmp(req->path, "/install.ps1") == 0) {
		atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed);
		return pm_serve_install_script(st, "install.ps1", req, resp);
	}

	if (strcmp(req->path, "/api/status") == 0) {
		uint64_t reqs = atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed) + 1;
		size_t subs = atomic_load_explicit(&st->sse_subscribers, memory_order_relaxed);
		uint64_t now = pm_now(st);
		uint64_t up_s = now >= st->boot_ms ? (now - st->boot_ms) / 1000ULL : 0;
		size_t commits = 0;
		int ua_on = 0;
		char ua_desk[64] = "";
		char ua_mob[64] = "";
		pthread_mutex_lock(&st->mu);
		commits = st->commits_count;
		ua_on = st->ua_enabled;
		if (ua_on) {
			if (st->ua_has_fixed) {
				snprintf(ua_desk, sizeof(ua_desk), "%s", st->ua_fixed_version);
				snprintf(ua_mob, sizeof(ua_mob), "%s", st->ua_fixed_version);
			} else {
				snprintf(ua_desk, sizeof(ua_desk), "%s", st->ua_linux);
				snprintf(ua_mob, sizeof(ua_mob), "%s", st->ua_android);
			}
		}
		pthread_mutex_unlock(&st->mu);
		pm_sb js = {0};
		char head[320];
		snprintf(head, sizeof(head),
		         "{\"uptime\":%llu,\"version\":\"4.2.0\",\"engine\":\"holywisp-c11\",\"build\":null,"
		         "\"requests_total\":%llu,\"sse_subscribers\":%zu,\"commits_count\":%zu,\"ua_desktop\":",
		         (unsigned long long)up_s, (unsigned long long)reqs, subs, commits);
		(void)pm_sb_str(&js, head, 4096);
		if (ua_on)
			(void)pm_sb_json_str(&js, ua_desk, 4096);
		else
			(void)pm_sb_str(&js, "null", 4096);
		(void)pm_sb_str(&js, ",\"ua_mobile\":", 4096);
		if (ua_on)
			(void)pm_sb_json_str(&js, ua_mob, 4096);
		else
			(void)pm_sb_str(&js, "null", 4096);
		(void)pm_sb_str(&js, "}\n", 4096);
		if (js.err || !js.data) {
			pm_sb_free(&js);
			return -1;
		}
		pm_set_no_store(resp);
		int rc = hw_app_http_resp_set_json(resp, 200, js.data);
		pm_sb_free(&js);
		return rc == 0 ? 1 : -1;
	}

	if (strcmp(req->path, "/api/tor") == 0) {
		atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed);
		pm_set_no_store(resp);
		if (hw_app_http_resp_set_json(resp, 200, "{\"state\":\"client\"}\n") != 0) return -1;
		return 1;
	}

	// GET /api/commits/stream (Server-Sent Events)
	if (strcmp(req->path, "/api/commits/stream") == 0) {
		atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed);
		if (!st->polling) {
			resp->status = 404;
			pm_set_no_store(resp);
			return 1;
		}
		pm_ensure_poller(st);
		pm_sb sse = {0};
		(void)pm_sb_str(&sse, "retry: 5000\n\n", PM_HTTP_MAX_BYTES);
		resp->status = 200;
		memcpy(resp->content_type, "text/event-stream; charset=utf-8", sizeof("text/event-stream; charset=utf-8"));
		pm_add_hdr(resp, "Cache-Control: no-cache, no-store, no-transform");
		pm_add_hdr(resp, "X-Accel-Buffering: no");
		resp->sse_open = pm_sse_open;
		resp->sse_close = pm_sse_close;
		resp->sse_ud = st;
		resp->sse_keepalive_ms = 15000u;
		int rc = hw_app_http_resp_set_body(resp, sse.data ? sse.data : "", sse.len);
		pm_sb_free(&sse);
		return rc == 0 ? 1 : -1;
	}

	// GET /api/commits/avatars/:name
	if (strncmp(req->path, "/api/commits/avatars/", 21) == 0) {
		atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed);
		const char *name = req->path + 21;
		if (strlen(name) != 16) {
			resp->status = 404;
			pm_set_no_store(resp);
			return 1;
		}
		char source_url[512] = "";
		int64_t now = pm_wall_ms(st);
		pthread_mutex_lock(&st->mu);
		for (size_t i = 0; i < PM_AVATAR_SRC_MAX; i++) {
			if (st->avatar_sources[i].used && strcmp(st->avatar_sources[i].name, name) == 0) {
				snprintf(source_url, sizeof(source_url), "%s", st->avatar_sources[i].url);
				break;
			}
		}
		if (!source_url[0]) {
			pthread_mutex_unlock(&st->mu);
			resp->status = 404;
			pm_set_no_store(resp);
			return 1;
		}
		for (size_t i = 0; i < PM_AVATAR_MAX; i++) {
			pm_avatar_entry *e = &st->avatars[i];
			if (e->used && strcmp(e->name, name) == 0) {
				int64_t ttl = e->body ? PM_AVATAR_TTL_MS : PM_AVATAR_RETRY;
				if (now - e->at_ms < ttl) {
					if (!e->body) {
						pthread_mutex_unlock(&st->mu);
						resp->status = 404;
						pm_set_no_store(resp);
						return 1;
					}
					resp->status = 200;
					snprintf(resp->content_type, sizeof(resp->content_type), "%s", e->content_type);
					pm_add_hdr(resp, "Cache-Control: public, max-age=86400");
					pm_add_hdr(resp, "X-Content-Type-Options: nosniff");
					int rc = hw_app_http_resp_set_body(resp, e->body, e->body_len);
					pthread_mutex_unlock(&st->mu);
					return rc == 0 ? 1 : -1;
				}
				break;
			}
		}
		pthread_mutex_unlock(&st->mu);

		pm_http_resp av;
		int ok = 0;
		if (pm_http_get(source_url, "Accept: image/*\r\n", 10000, PM_AVATAR_BYTES, &av) == 0 && av.status == 200 &&
		    av.body && av.body_len > 0 && av.body_len <= PM_AVATAR_BYTES) {
			if (strcmp(av.content_type, "image/png") == 0 || strcmp(av.content_type, "image/jpeg") == 0 ||
			    strcmp(av.content_type, "image/gif") == 0 || strcmp(av.content_type, "image/webp") == 0) {
				ok = 1;
			}
		}
		pthread_mutex_lock(&st->mu);
		pm_avatar_entry *slot = NULL;
		for (size_t i = 0; i < PM_AVATAR_MAX; i++) {
			if (st->avatars[i].used && strcmp(st->avatars[i].name, name) == 0) {
				slot = &st->avatars[i];
				break;
			}
		}
		if (!slot) {
			slot = &st->avatars[st->avatar_next % PM_AVATAR_MAX];
			st->avatar_next++;
		}
		free(slot->body);
		memset(slot, 0, sizeof(*slot));
		slot->used = 1;
		snprintf(slot->name, sizeof(slot->name), "%s", name);
		slot->at_ms = pm_wall_ms(st);
		if (ok) {
			snprintf(slot->content_type, sizeof(slot->content_type), "%s", av.content_type);
			slot->body = av.body;
			slot->body_len = av.body_len;
			av.body = NULL;
			resp->status = 200;
			snprintf(resp->content_type, sizeof(resp->content_type), "%s", slot->content_type);
			pm_add_hdr(resp, "Cache-Control: public, max-age=86400");
			pm_add_hdr(resp, "X-Content-Type-Options: nosniff");
			int rc = hw_app_http_resp_set_body(resp, slot->body, slot->body_len);
			pthread_mutex_unlock(&st->mu);
			return rc == 0 ? 1 : -1;
		}
		pthread_mutex_unlock(&st->mu);
		free(av.body);
		resp->status = 404;
		pm_set_no_store(resp);
		return 1;
	}

	// GET /api/commits
	if (strcmp(req->path, "/api/commits") == 0) {
		atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed);
		if (st->polling) {
			pm_ensure_poller(st);
			// If we have no answer yet and polling is pointed at a configured endpoint, do one synchronous fetch.
			pthread_mutex_lock(&st->mu);
			int need_first = (st->answer_json == NULL && st->checked_at_ms == 0);
			pthread_mutex_unlock(&st->mu);
			if (need_first) pm_poll_once(st);
		}
		pthread_mutex_lock(&st->mu);
		if (st->checkout[0] && pm_wall_ms(st) - st->local_at_ms > 30000) {
			pm_read_local_locked(st);
			pm_rebuild_answer_locked(st);
		}
		if (st->answer_json && st->answer_len > 0) {
			pm_add_hdr(resp, "Cache-Control: public, max-age=60");
			resp->status = 200;
			memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
			int rc = hw_app_http_resp_set_body(resp, st->answer_json, st->answer_len);
			pthread_mutex_unlock(&st->mu);
			return rc == 0 ? 1 : -1;
		}
		pthread_mutex_unlock(&st->mu);

		pm_set_no_store(resp);
		if (st->redis && st->redis->ops && st->redis->ops->get) {
			char *val = NULL;
			size_t vlen = 0;
			if (st->redis->ops->get(st->redis->impl, "powermouse:commits", &val, &vlen) == 1 && val) {
				resp->status = 200;
				memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
				int rc = hw_app_http_resp_set_body(resp, val, vlen);
				free(val);
				return rc == 0 ? 1 : -1;
			}
			free(val);
		}
		if (hw_app_http_resp_set_json(resp, 200, "{\"commits\":[]}\n") != 0) return -1;
		return 1;
	}

	// GET/HEAD /tor-client/bootstrap.zip (demo/torSnapshot.js)
	if (strcmp(req->path, "/tor-client/bootstrap.zip") == 0) {
		atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed);
		pthread_mutex_lock(&st->mu);
		int has = pm_tor_snap_refresh_locked(st);
		int64_t now_ms = pm_wall_ms(st);
		if (!has || !(now_ms < st->snap.valid_until_ms)) {
			pthread_mutex_unlock(&st->mu);
			pm_set_no_store(resp);
			resp->status = 404;
			return 1;
		}
		pm_add_hdr(resp, "Cache-Control: no-cache");
		char etag_hdr[128];
		snprintf(etag_hdr, sizeof(etag_hdr), "ETag: %s", st->snap.etag);
		pm_add_hdr(resp, etag_hdr);
		pm_add_hdr(resp, "Vary: Accept-Encoding");
		pm_add_hdr(resp, "X-Content-Type-Options: nosniff");
		memcpy(resp->content_type, "application/zip", sizeof("application/zip"));

		const char *inm = pm_req_hdr(req, "If-None-Match");
		if (inm && strcmp(inm, st->snap.etag) == 0) {
			pthread_mutex_unlock(&st->mu);
			resp->status = 304;
			return 1;
		}

		const char *ae = pm_req_hdr(req, "Accept-Encoding");
		const uint8_t *body = st->snap.raw;
		size_t blen = st->snap.raw_len;
		if (st->snap.br && pm_accepts_encoding(ae, "br")) {
			pm_add_hdr(resp, "Content-Encoding: br");
			body = st->snap.br;
			blen = st->snap.br_len;
		} else if (st->snap.gz && pm_accepts_encoding(ae, "gzip")) {
			pm_add_hdr(resp, "Content-Encoding: gzip");
			body = st->snap.gz;
			blen = st->snap.gz_len;
		}
		resp->status = 200;
		if (strcmp(req->method, "HEAD") == 0) {
			resp->has_head_len = 1;
			resp->head_content_length = blen;
			pthread_mutex_unlock(&st->mu);
			return 1;
		}
		int rc = hw_app_http_resp_set_body(resp, body, blen);
		pthread_mutex_unlock(&st->mu);
		return rc == 0 ? 1 : -1;
	}

	// GET/HEAD /webtransport.json parity (demo/server.js)
	if (strcmp(req->path, "/webtransport.json") == 0) {
		atomic_fetch_add_explicit(&st->requests_total, 1, memory_order_relaxed);
		pm_set_no_store(resp);
		pm_add_hdr(resp, "Access-Control-Allow-Origin: *");
		char up_url[320];
		char fallback_wt_url[320] = "";
		if (st->wt_upstream[0]) {
			snprintf(up_url, sizeof(up_url), "%s", st->wt_upstream);
			int sec = 0;
			char h[256], p[64];
			uint16_t pt = 443;
			if (pm_parse_url_parts(up_url, &sec, h, sizeof(h), &pt, p, sizeof(p)) == 0) {
				snprintf(fallback_wt_url, sizeof(fallback_wt_url), "https://%s:%u/", h, (unsigned)pt);
			}
		} else if (st->wt_port > 0) {
			snprintf(up_url, sizeof(up_url), "http://127.0.0.1:%u/webtransport.json", (unsigned)st->wt_port);
			snprintf(fallback_wt_url, sizeof(fallback_wt_url), "https://127.0.0.1:%u/", (unsigned)st->wt_port);
		} else {
			resp->status = 404;
			return 1;
		}
		pm_http_resp wt;
		if (pm_http_get(up_url, "Accept: application/json\r\n", 5000, 65536, &wt) != 0) {
			resp->status = 502;
			return 1;
		}
		if (wt.status < 200 || wt.status >= 300 || !wt.body) {
			resp->status = wt.status > 0 ? wt.status : 502;
			free(wt.body);
			return 1;
		}
		char existing_url[256] = "";
		int has_url = pm_json_find_str((const char *)wt.body, wt.body_len, "url", existing_url, sizeof(existing_url)) &&
		              existing_url[0] != '\0';
		if (has_url || !fallback_wt_url[0]) {
			resp->status = 200;
			memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
			int rc = hw_app_http_resp_set_body(resp, wt.body, wt.body_len);
			free(wt.body);
			return rc == 0 ? 1 : -1;
		}
		// Inject "url":"https://127.0.0.1:<port>/" into the JSON object
		const char *brace = memchr(wt.body, '{', wt.body_len);
		if (!brace) {
			free(wt.body);
			resp->status = 502;
			return 1;
		}
		size_t after_off = (size_t)((const char *)brace - (const char *)wt.body) + 1;
		const char *rest = (const char *)wt.body + after_off;
		size_t rest_len = wt.body_len - after_off;
		while (rest_len > 0 && (*rest == ' ' || *rest == '\t' || *rest == '\r' || *rest == '\n')) {
			rest++;
			rest_len--;
		}
		pm_sb out = {0};
		(void)pm_sb_str(&out, "{\"url\":", 65536);
		(void)pm_sb_json_str(&out, fallback_wt_url, 65536);
		if (rest_len > 0 && *rest != '}') (void)pm_sb_append(&out, ",", 1, 65536);
		(void)pm_sb_append(&out, rest, rest_len, 65536);
		free(wt.body);
		resp->status = 200;
		memcpy(resp->content_type, "application/json; charset=utf-8", sizeof("application/json; charset=utf-8"));
		int rc = hw_app_http_resp_set_body(resp, out.data ? out.data : "", out.len);
		pm_sb_free(&out);
		return rc == 0 ? 1 : -1;
	}

	return 0;
}

static void pm_destroy(void *state) {
	pm_state *st = state;
	if (!st) return;
	atomic_store_explicit(&st->stop, 1, memory_order_release);
	pthread_mutex_lock(&st->mu);
	int joined = st->poller_started;
	int ua_joined = st->ua_thread_started;
	pthread_t ua_th = st->ua_thread;
	st->ua_thread_started = 0;
	pthread_cond_broadcast(&st->cond);
	pthread_mutex_unlock(&st->mu);
	if (joined) pthread_join(st->poller_thread, NULL);
	if (ua_joined) pthread_join(ua_th, NULL);
	pthread_mutex_lock(&st->mu);
	while (st->sse_subs) {
		pm_sse_sub *next = st->sse_subs->next;
		free(st->sse_subs);
		st->sse_subs = next;
	}
	pthread_mutex_unlock(&st->mu);
	free(st->answer_json);
	for (size_t i = 0; i < PM_AVATAR_MAX; i++) free(st->avatars[i].body);
	pm_tor_snap_clear(&st->snap);
	pthread_cond_destroy(&st->cond);
	pthread_mutex_destroy(&st->mu);
	free(st);
}

static const hw_app_module K_POWERMOUSE_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "powermouse",
    .default_mounts = {"/config.js", "/api/status", "/api/tor", "/api/commits", "/tor-client/bootstrap.zip",
                       "/webtransport.json", "/install.sh", "/install.ps1"},
    .default_mount_count = 8,
    .init = pm_init,
    .on_http = pm_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = pm_destroy,
};

const hw_app_module *hw_app_powermouse_v1(void) {
	return &K_POWERMOUSE_MODULE;
}
