/*
 * src/apps/roblox_fetch.c - Pure C11 resumable, rate-limited harvester for public,
 * unauthenticated Roblox catalog, toolbox, and developer-item API endpoints.
 *
 * Uses runtime dlopen(libcurl) via hw_sys_dlopen() to match src/mcp/hw_roblox_docs.c
 * and avoid any compile-time or link-time third-party dependency.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "roblox_fetch.h"

#include "holywisp/buf.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/socket.h>
#include <sys/stat.h>

#define RF_DEFAULT_OUT_DIR     "work/roblox-catalog"
#define RF_DEFAULT_UA          "holywisp-roblox-fetch/1.0 (+https://holywisp.fracit.al)"
#define RF_MIN_DELAY_MS        500
#define RF_DEFAULT_DELAY_MS    500
#define RF_DEFAULT_MAX_RETRIES 3
#define RF_DEFAULT_TIMEOUT_MS  15000
#define RF_MAX_RETRY_WAIT_MS   60000
#define RF_MAX_REDIRECTS       5
#define RF_MAX_RESP_BYTES      (16U * 1024U * 1024U)
#define RF_MAX_NAME_LEN        128
#define RF_MAX_URL_LEN         2048
#define RF_MAX_HOST_LEN        256
#define RF_MAX_ENTRIES         4096
#define RF_MAX_HOST_CLOCKS     1024

// ---- Runtime dlopen(libcurl) ABI (matches src/mcp/hw_roblox_docs.c) --------------------------

typedef void rf_curl;
typedef struct rf_curl_slist rf_curl_slist;

enum {
	RF_CURLOPT_WRITEDATA = 10001,
	RF_CURLOPT_URL = 10002,
	RF_CURLOPT_PROXY = 10004,
	RF_CURLOPT_POSTFIELDS = 10015,
	RF_CURLOPT_USERAGENT = 10018,
	RF_CURLOPT_HTTPHEADER = 10023,
	RF_CURLOPT_HEADERDATA = 10029,
	RF_CURLOPT_ACCEPT_ENCODING = 10102,
	RF_CURLOPT_NOPROXY = 10177,
	RF_CURLOPT_RESOLVE = 10203,
	RF_CURLOPT_PROTOCOLS_STR = 10318,
	RF_CURLOPT_SSLVERSION = 32,
	RF_CURLOPT_POST = 47,
	RF_CURLOPT_FOLLOWLOCATION = 52,
	RF_CURLOPT_POSTFIELDSIZE = 60,
	RF_CURLOPT_SSL_VERIFYPEER = 64,
	RF_CURLOPT_MAXREDIRS = 68,
	RF_CURLOPT_SSL_VERIFYHOST = 81,
	RF_CURLOPT_NOSIGNAL = 99,
	RF_CURLOPT_TIMEOUT_MS = 155,
	RF_CURLOPT_CONNECTTIMEOUT_MS = 156,
	RF_CURLOPT_PROTOCOLS = 181,
	RF_CURLOPT_WRITEFUNCTION = 20011,
	RF_CURLOPT_HEADERFUNCTION = 20079,
	RF_CURLINFO_RESPONSE_CODE = 0x200002,
	RF_CURLPROTO_HTTPS = 2,
	RF_CURL_SSLVERSION_TLSv1_2 = 6
};

typedef struct rf_curl_api {
	void *handle;
	int loaded; // 1 = ready, -1 = unavailable
	int (*global_init)(long flags);
	rf_curl *(*easy_init)(void);
	void (*easy_cleanup)(rf_curl *c);
	int (*easy_setopt)(rf_curl *c, int opt, ...);
	int (*easy_perform)(rf_curl *c);
	int (*easy_getinfo)(rf_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	rf_curl_slist *(*slist_append)(rf_curl_slist *list, const char *str);
	void (*slist_free_all)(rf_curl_slist *list);
} rf_curl_api;

static rf_curl_api g_rf_curl;
static pthread_once_t g_rf_curl_once = PTHREAD_ONCE_INIT;

static void rf_curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_rf_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                    \
	do {                                                        \
		void *p_ = hw_sys_dlsym(h, #sym);                       \
		if (!p_) {                                              \
			hw_sys_dlclose(h);                                  \
			g_rf_curl.loaded = -1;                              \
			return;                                             \
		}                                                       \
		memcpy(&g_rf_curl.field, &p_, sizeof(g_rf_curl.field)); \
	} while (0)
	LOAD_SYM(global_init, curl_global_init);
	LOAD_SYM(easy_init, curl_easy_init);
	LOAD_SYM(easy_cleanup, curl_easy_cleanup);
	LOAD_SYM(easy_setopt, curl_easy_setopt);
	LOAD_SYM(easy_perform, curl_easy_perform);
	LOAD_SYM(easy_getinfo, curl_easy_getinfo);
	LOAD_SYM(easy_strerror, curl_easy_strerror);
	LOAD_SYM(slist_append, curl_slist_append);
	LOAD_SYM(slist_free_all, curl_slist_free_all);
#undef LOAD_SYM
	if (g_rf_curl.global_init(3L) != 0) {
		hw_sys_dlclose(h);
		g_rf_curl.loaded = -1;
		return;
	}
	g_rf_curl.handle = h;
	g_rf_curl.loaded = 1;
}

static int rf_curl_ready(void) {
	pthread_once(&g_rf_curl_once, rf_curl_load_once);
	return g_rf_curl.loaded == 1;
}

// ---- Time and filesystem helpers -------------------------------------------------------------

static uint64_t now_mono_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void sleep_ms(uint64_t ms) {
	if (ms == 0) return;
	struct timespec req;
	req.tv_sec = (time_t)(ms / 1000ULL);
	req.tv_nsec = (long)((ms % 1000ULL) * 1000000ULL);
	while (nanosleep(&req, &req) == -1 && errno == EINTR) {
	}
}

static void iso8601_now(char *out, size_t cap) {
	time_t t = time(NULL);
	struct tm g;
	gmtime_r(&t, &g);
	strftime(out, cap, "%Y-%m-%dT%H:%M:%SZ", &g);
}

static int is_valid_calendar_date(int year, int mon_1based, int day) {
	static const int days_in_month[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (year < 1970 || year > 2100 || mon_1based < 1 || mon_1based > 12 || day < 1) return 0;
	int dim = days_in_month[mon_1based - 1];
	if (mon_1based == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) dim = 29;
	return day <= dim;
}

static int parse_iso8601_utc(const char *s, time_t *out) {
	if (!s || !out) return -1;
	int y = 0, mon = 0, d = 0, hh = 0, mm = 0, ss = 0;
	char z = '\0';
	if (sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d%c", &y, &mon, &d, &hh, &mm, &ss, &z) != 7 || z != 'Z') return -1;
	if (!is_valid_calendar_date(y, mon, d) || hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 60) return -1;
	struct tm tm_utc;
	memset(&tm_utc, 0, sizeof(tm_utc));
	tm_utc.tm_year = y - 1900;
	tm_utc.tm_mon = mon - 1;
	tm_utc.tm_mday = d;
	tm_utc.tm_hour = hh;
	tm_utc.tm_min = mm;
	tm_utc.tm_sec = ss;
	time_t t = timegm(&tm_utc);
	if (t == (time_t)-1) return -1;
	*out = t;
	return 0;
}

static int mkdir_p(const char *path) {
	char tmp[PATH_MAX];
	size_t n = strlen(path);
	if (n == 0 || n >= sizeof(tmp)) return -1;
	memcpy(tmp, path, n + 1);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	struct stat st;
	if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
		errno = ENOTDIR;
		return -1;
	}
	return 0;
}

static int write_file_atomic(const char *path, const void *data, size_t len) {
	static unsigned long tmp_seq = 0;
	char tmp[PATH_MAX];
	int fd = -1;
	for (int attempt = 0; attempt < 16; attempt++) {
		unsigned long seq = ++tmp_seq;
		int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld.%lu", path, (long)getpid(), seq);
		if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
		fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
		if (fd >= 0) break;
		if (errno != EEXIST) return -1;
	}
	if (fd < 0) return -1;
	const uint8_t *p = (const uint8_t *)data;
	size_t left = len;
	while (left > 0) {
		ssize_t w = write(fd, p, left);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			unlink(tmp);
			return -1;
		}
		p += (size_t)w;
		left -= (size_t)w;
	}
	if (fsync(fd) != 0 && errno != EINVAL) {
		close(fd);
		unlink(tmp);
		return -1;
	}
	if (close(fd) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	const char *slash = strrchr(path, '/');
	char dir_path[PATH_MAX];
	if (slash && slash > path) {
		size_t dlen = (size_t)(slash - path);
		if (dlen < sizeof(dir_path)) {
			memcpy(dir_path, path, dlen);
			dir_path[dlen] = '\0';
			int dfd = open(dir_path, O_RDONLY | O_DIRECTORY);
			if (dfd >= 0) {
				(void)fsync(dfd);
				close(dfd);
			}
		}
	} else if (slash == path) {
		int dfd = open("/", O_RDONLY | O_DIRECTORY);
		if (dfd >= 0) {
			(void)fsync(dfd);
			close(dfd);
		}
	} else {
		int dfd = open(".", O_RDONLY | O_DIRECTORY);
		if (dfd >= 0) {
			(void)fsync(dfd);
			close(dfd);
		}
	}
	return 0;
}

static void sha256_hex(const void *data, size_t len, char out[65]) {
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(data, len, digest);
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		out[i * 2] = hex[(digest[i] >> 4) & 0xFU];
		out[i * 2 + 1] = hex[digest[i] & 0xFU];
	}
	out[64] = '\0';
}

static int file_matches_cache(const char *path, size_t expected_bytes, const char *expected_sha256) {
	struct stat st;
	if (lstat(path, &st) != 0) return 0;
	if (!S_ISREG(st.st_mode) || st.st_size <= 0) return 0;
	if ((uint64_t)st.st_size > (uint64_t)RF_MAX_RESP_BYTES) return 0;
	if (expected_bytes > 0 && (uint64_t)st.st_size != (uint64_t)expected_bytes) return 0;
	if (!expected_sha256 || strlen(expected_sha256) != 64) return 1;

	int fd = open(path, O_RDONLY | O_NOFOLLOW);
	if (fd < 0) return 0;
	size_t flen = (size_t)st.st_size;
	uint8_t *buf = (uint8_t *)malloc(flen);
	if (!buf) {
		close(fd);
		return 0;
	}
	size_t got = 0;
	while (got < flen) {
		ssize_t r = read(fd, buf + got, flen - got);
		if (r < 0) {
			if (errno == EINTR) continue;
			free(buf);
			close(fd);
			return 0;
		}
		if (r == 0) break;
		got += (size_t)r;
	}
	close(fd);
	int ok = 0;
	if (got == flen) {
		char actual[65];
		sha256_hex(buf, flen, actual);
		ok = (strcasecmp(actual, expected_sha256) == 0);
	}
	free(buf);
	return ok;
}

static int is_safe_name(const char *name) {
	if (!name || !name[0]) return 0;
	size_t len = strlen(name);
	if (len >= RF_MAX_NAME_LEN) return 0;
	if (name[0] == '.' || name[0] == '-' || name[len - 1] == '.') return 0;
	if (strstr(name, "..") != NULL) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)name[i];
		if (!(isalnum(c) || c == '_' || c == '-' || c == '.')) return 0;
	}
	return 1;
}

static inline int host_matches_domain_l(const char *host, size_t hlen, const char *domain, size_t dlen) {
	if (hlen == dlen) return memcmp(host, domain, dlen) == 0;
	if (hlen > dlen + 1 && host[hlen - dlen - 1] == '.') {
		return memcmp(host + (hlen - dlen), domain, dlen) == 0;
	}
	return 0;
}

#define RF_MATCH_DOM(h, hl, lit) host_matches_domain_l((h), (hl), (lit), sizeof(lit) - 1u)

static int is_allowed_roblox_host(const char *host) {
	if (!host || !host[0]) return 0;
	size_t hlen = strlen(host);
	if (RF_MATCH_DOM(host, hlen, "localhost") || RF_MATCH_DOM(host, hlen, "local") ||
	    RF_MATCH_DOM(host, hlen, "internal") || RF_MATCH_DOM(host, hlen, "home.arpa")) {
		return 0;
	}
	return RF_MATCH_DOM(host, hlen, "roblox.com") || RF_MATCH_DOM(host, hlen, "rbxcdn.com") ||
	       RF_MATCH_DOM(host, hlen, "robloxlabs.com") || RF_MATCH_DOM(host, hlen, "rbx.com");
}

static int validate_hostname_syntax(const char *host) {
	size_t len = strlen(host);
	if (len == 0 || len > 253) return -1;
	if (host[0] == '.' || host[len - 1] == '.') return -1;

	size_t label_len = 0;
	const char *last_label = host;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)host[i];
		if (c == '.') {
			if (label_len == 0 || label_len > 63) return -1;
			if (host[i - 1] == '-') return -1;
			label_len = 0;
			last_label = host + i + 1;
		} else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') {
			if (label_len == 0 && c == '-') return -1;
			label_len++;
		} else {
			return -1;
		}
	}
	if (label_len == 0 || label_len > 63 || host[len - 1] == '-') return -1;
	// TLD must be >= 2 ASCII letters (blocks IPv4 dotted/decimal/hex/octal literals).
	if (label_len < 2) return -1;
	for (size_t i = 0; i < label_len; i++) {
		unsigned char c = (unsigned char)last_label[i];
		if (c < 'a' || c > 'z') return -1;
	}
	return 0;
}

static int extract_https_host(const char *url, char *host, size_t cap) {
	static const char prefix[] = "https://";
	if (!url || strncasecmp(url, prefix, sizeof(prefix) - 1) != 0) return -1;
	for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
		if (*p <= 0x20 || *p >= 0x7f || *p == '\\') return -1;
		if (*p == '%' && p[1] == '0' && p[2] == '0') return -1;
	}
	const char *start = url + (sizeof(prefix) - 1);
	const char *auth_end = start;
	while (*auth_end && *auth_end != '/' && *auth_end != '?' && *auth_end != '#') auth_end++;
	if (auth_end == start) return -1;

	// Reject userinfo ('@') and IPv6 literals ('[' / ']') in authority to prevent SSRF bypasses.
	const char *colon = NULL;
	for (const char *p = start; p < auth_end; p++) {
		if (*p == '@' || *p == '[' || *p == ']') return -1;
		if (*p == ':') {
			if (colon) return -1;
			colon = p;
		}
	}
	const char *host_end = colon ? colon : auth_end;
	if (colon) {
		const char *port_s = colon + 1;
		size_t port_len = (size_t)(auth_end - port_s);
		if (port_len == 0 || port_len > 5 || (port_len > 1 && port_s[0] == '0')) return -1;
		unsigned long port = 0;
		for (size_t i = 0; i < port_len; i++) {
			if (!isdigit((unsigned char)port_s[i])) return -1;
			port = port * 10UL + (unsigned long)(port_s[i] - '0');
		}
		if (port != 443UL) return -1;
	}

	size_t n = (size_t)(host_end - start);
	if (n == 0 || n >= cap) return -1;
	for (size_t i = 0; i < n; i++) host[i] = (char)tolower((unsigned char)start[i]);
	host[n] = '\0';
	if (validate_hostname_syntax(host) != 0) return -1;
	if (!is_allowed_roblox_host(host)) return -1;
	return 0;
}

static int is_private_or_reserved_ipv4(uint32_t ip_be) {
	uint32_t ip = ntohl(ip_be);
	uint8_t a = (uint8_t)(ip >> 24);
	uint8_t b = (uint8_t)((ip >> 16) & 0xffU);
	uint8_t c = (uint8_t)((ip >> 8) & 0xffU);
	if (a == 0 || a == 10 || a == 127) return 1;                   // 0.0.0.0/8, 10/8, 127/8
	if (a == 100 && (b >= 64 && b <= 127)) return 1;              // 100.64.0.0/10 CGNAT
	if (a == 169 && b == 254) return 1;                           // 169.254.0.0/16 link-local / IMDS
	if (a == 172 && (b >= 16 && b <= 31)) return 1;               // 172.16.0.0/12
	if (a == 192 && b == 168) return 1;                           // 192.168.0.0/16
	if (a == 192 && b == 0 && (c == 0 || c == 2)) return 1;       // 192.0.0.0/24, 192.0.2.0/24
	if (a == 198 && (b == 18 || b == 19)) return 1;               // 198.18.0.0/15 benchmark
	if (a == 198 && b == 51 && c == 100) return 1;                // 198.51.100.0/24 TEST-NET-2
	if (a == 203 && b == 0 && c == 113) return 1;                 // 203.0.113.0/24 TEST-NET-3
	if (a >= 224) return 1;                                       // multicast + reserved
	return 0;
}

static int is_private_or_reserved_ipv6(const uint8_t ip[16]) {
	int all_zero = 1;
	for (int i = 0; i < 15; i++) {
		if (ip[i] != 0) {
			all_zero = 0;
			break;
		}
	}
	if (all_zero && (ip[15] == 0 || ip[15] == 1)) return 1; // :: and ::1
	if ((ip[0] & 0xfeU) == 0xfcU) return 1;                 // fc00::/7 ULA
	if (ip[0] == 0xfeU && (ip[1] & 0xc0U) == 0x80U) return 1; // fe80::/10 link-local
	if (ip[0] == 0xfeU && (ip[1] & 0xc0U) == 0xc0U) return 1; // fec0::/10 deprecated site-local
	if (ip[0] == 0xffU) return 1;                           // ff00::/8 multicast
	// 100::/64 discard-only (RFC 6666)
	static const uint8_t discard_pfx[8] = {0x01, 0x00, 0, 0, 0, 0, 0, 0};
	if (memcmp(ip, discard_pfx, 8) == 0) return 1;
	// 2001:db8::/32 documentation (RFC 3849)
	if (ip[0] == 0x20U && ip[1] == 0x01U && ip[2] == 0x0dU && ip[3] == 0xb8U) return 1;
	// 2002::/16 6to4 (embeds IPv4 at bytes 2..5)
	if (ip[0] == 0x20U && ip[1] == 0x02U) {
		uint32_t v4 = 0;
		memcpy(&v4, ip + 2, 4);
		return is_private_or_reserved_ipv4(v4);
	}
	// IPv4-mapped IPv6 ::ffff:a.b.c.d
	static const uint8_t v4map[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
	if (memcmp(ip, v4map, 12) == 0) {
		uint32_t v4 = 0;
		memcpy(&v4, ip + 12, 4);
		return is_private_or_reserved_ipv4(v4);
	}
	// NAT64 well-known prefix 64:ff9b::/96 (embeds IPv4 at bytes 12..15)
	static const uint8_t nat64[12] = {0x00, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0};
	if (memcmp(ip, nat64, 12) == 0) {
		uint32_t v4 = 0;
		memcpy(&v4, ip + 12, 4);
		return is_private_or_reserved_ipv4(v4);
	}
	return 0;
}

static int verify_host_public_dns(const char *host, char *resolve_entry, size_t resolve_cap) {
	if (resolve_entry && resolve_cap > 0) resolve_entry[0] = '\0';
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_family = AF_UNSPEC;
	struct addrinfo *res = NULL;
	int rc = getaddrinfo(host, "443", &hints, &res);
	if (rc != 0 || !res) return 0; // let libcurl report DNS errors naturally

	int blocked = 0;
	char pinned[512];
	size_t pos = 0;
	int ip_count = 0;
	int pfx = snprintf(pinned, sizeof(pinned), "%s:443:", host);
	if (pfx > 0 && (size_t)pfx < sizeof(pinned)) pos = (size_t)pfx;

	for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
		char ipbuf[INET6_ADDRSTRLEN];
		if (ai->ai_family == AF_INET) {
			const struct sockaddr_in *sin = (const struct sockaddr_in *)ai->ai_addr;
			if (is_private_or_reserved_ipv4(sin->sin_addr.s_addr)) {
				blocked = 1;
				break;
			}
			if (ip_count < 4 && pos > 0 && inet_ntop(AF_INET, &sin->sin_addr, ipbuf, sizeof(ipbuf))) {
				int n = snprintf(pinned + pos, sizeof(pinned) - pos, "%s%s", ip_count > 0 ? "," : "", ipbuf);
				if (n > 0 && pos + (size_t)n < sizeof(pinned)) {
					pos += (size_t)n;
					ip_count++;
				}
			}
		} else if (ai->ai_family == AF_INET6) {
			const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)ai->ai_addr;
			if (is_private_or_reserved_ipv6(sin6->sin6_addr.s6_addr)) {
				blocked = 1;
				break;
			}
			if (ip_count < 4 && pos > 0 && inet_ntop(AF_INET6, &sin6->sin6_addr, ipbuf, sizeof(ipbuf))) {
				int n = snprintf(pinned + pos, sizeof(pinned) - pos, "%s[%s]", ip_count > 0 ? "," : "", ipbuf);
				if (n > 0 && pos + (size_t)n < sizeof(pinned)) {
					pos += (size_t)n;
					ip_count++;
				}
			}
		}
	}
	freeaddrinfo(res);
	if (blocked) return -1;
	if (resolve_entry && resolve_cap > 0 && ip_count > 0 && pos < resolve_cap) {
		memcpy(resolve_entry, pinned, pos + 1);
	}
	return 0;
}

static int build_cdn_fallback_url(const char *url, int attempt, char *out, size_t cap) {
	if (!url || attempt <= 0) return -1;
	static const char prefix[] = "https://";
	if (strncasecmp(url, prefix, 8) != 0) return -1;
	const char *host_start = url + 8;
	const char *rest = host_start;
	while (*rest && *rest != '/' && *rest != '?' && *rest != '#' && *rest != ':') rest++;
	size_t hlen = (size_t)(rest - host_start);
	if (hlen == 0 || hlen >= RF_MAX_HOST_LEN) return -1;

	char host[RF_MAX_HOST_LEN];
	for (size_t i = 0; i < hlen; i++) host[i] = (char)tolower((unsigned char)host_start[i]);
	host[hlen] = '\0';

	if (strcmp(host, "assetgame.roblox.com") == 0 && attempt == 1) {
		static const char ag_pfx[] = "/asset/?id=";
		if (strncmp(rest, ag_pfx, sizeof(ag_pfx) - 1) == 0) {
			const char *id = rest + (sizeof(ag_pfx) - 1);
			const char *p = id;
			while (*p && isdigit((unsigned char)*p)) p++;
			if (p > id && (*p == '\0' || *p == '&')) {
				int n = snprintf(out, cap, "https://assetdelivery.roblox.com/v1/asset/?id=%.*s", (int)(p - id), id);
				if (n > 0 && (size_t)n < cap) {
					char chk[RF_MAX_HOST_LEN];
					return extract_https_host(out, chk, sizeof(chk));
				}
			}
		}
		return -1;
	}

	if (strcmp(host, "assetdelivery.roblox.com") == 0) {
		static const char v2_pfx[] = "/v2/assetId/";
		static const char v2_q_pfx[] = "/v2/asset/?id=";
		static const char v1_pfx[] = "/v1/assetId/";
		static const char v1_q_pfx[] = "/v1/asset/?id=";
		if (strncmp(rest, v2_pfx, sizeof(v2_pfx) - 1) == 0 && attempt == 1) {
			const char *id = rest + (sizeof(v2_pfx) - 1);
			const char *p = id;
			while (*p && isdigit((unsigned char)*p)) p++;
			if (p > id && (*p == '\0' || *p == '?')) {
				int n = snprintf(out, cap, "https://assetdelivery.roblox.com/v1/asset/?id=%.*s", (int)(p - id), id);
				if (n > 0 && (size_t)n < cap) {
					char chk[RF_MAX_HOST_LEN];
					return extract_https_host(out, chk, sizeof(chk));
				}
			}
		} else if (strncmp(rest, v2_q_pfx, sizeof(v2_q_pfx) - 1) == 0 && attempt == 1) {
			const char *id = rest + (sizeof(v2_q_pfx) - 1);
			const char *p = id;
			while (*p && isdigit((unsigned char)*p)) p++;
			if (p > id && (*p == '\0' || *p == '&')) {
				int n = snprintf(out, cap, "https://assetdelivery.roblox.com/v1/asset/?id=%.*s", (int)(p - id), id);
				if (n > 0 && (size_t)n < cap) {
					char chk[RF_MAX_HOST_LEN];
					return extract_https_host(out, chk, sizeof(chk));
				}
			}
		} else if (strncmp(rest, v1_pfx, sizeof(v1_pfx) - 1) == 0 && attempt == 1) {
			const char *id = rest + (sizeof(v1_pfx) - 1);
			const char *p = id;
			while (*p && isdigit((unsigned char)*p)) p++;
			if (p > id && (*p == '\0' || *p == '?')) {
				int n = snprintf(out, cap, "https://assetdelivery.roblox.com/v1/asset/?id=%.*s", (int)(p - id), id);
				if (n > 0 && (size_t)n < cap) {
					char chk[RF_MAX_HOST_LEN];
					return extract_https_host(out, chk, sizeof(chk));
				}
			}
		} else if (strncmp(rest, v1_q_pfx, sizeof(v1_q_pfx) - 1) == 0 && attempt == 2) {
			const char *id = rest + (sizeof(v1_q_pfx) - 1);
			const char *p = id;
			while (*p && isdigit((unsigned char)*p)) p++;
			if (p > id && (*p == '\0' || *p == '&')) {
				int n = snprintf(out, cap, "https://assetdelivery.roblox.com/v2/assetId/%.*s", (int)(p - id), id);
				if (n > 0 && (size_t)n < cap) {
					char chk[RF_MAX_HOST_LEN];
					return extract_https_host(out, chk, sizeof(chk));
				}
			}
		}
		return -1;
	}

	char new_host[RF_MAX_HOST_LEN];
	if (hlen == 13 && (host[0] == 't' || host[0] == 'c') && host[1] >= '0' && host[1] <= '7' &&
	    strcmp(host + 2, ".rbxcdn.com") == 0) {
		if (host[0] == 't' && attempt >= 3) {
			snprintf(new_host, sizeof(new_host), "tr.rbxcdn.com");
		} else {
			int next_shard = ((host[1] - '0') + attempt) % 8;
			snprintf(new_host, sizeof(new_host), "%c%d.rbxcdn.com", host[0], next_shard);
		}
	} else if (hlen == 14 && host[0] == 's' && host[1] == 'c' && host[2] >= '0' && host[2] <= '7' &&
	           strcmp(host + 3, ".rbxcdn.com") == 0) {
		int next_shard = ((host[2] - '0') + attempt) % 8;
		snprintf(new_host, sizeof(new_host), "sc%d.rbxcdn.com", next_shard);
	} else if (strcmp(host, "tr.rbxcdn.com") == 0) {
		int next_shard = (attempt - 1) % 8;
		snprintf(new_host, sizeof(new_host), "t%d.rbxcdn.com", next_shard);
	} else {
		return -1;
	}

	int n = snprintf(out, cap, "https://%s%s", new_host, rest);
	if (n <= 0 || (size_t)n >= cap) return -1;
	char chk[RF_MAX_HOST_LEN];
	return extract_https_host(out, chk, sizeof(chk));
}

static int has_crlf(const char *s) {
	if (!s) return 0;
	for (; *s; s++) {
		if (*s == '\r' || *s == '\n') return 1;
	}
	return 0;
}

static int normalize_url_path(const char *in, char *out, size_t cap) {
	// RFC 3986 section 5.2.4 remove_dot_segments on the path component only (preserving origin and query).
	const char *auth_start = in + 8;
	const char *path_start = auth_start;
	while (*path_start && *path_start != '/' && *path_start != '?') path_start++;
	const char *query = strchr(path_start, '?');
	size_t origin_len = (size_t)(path_start - in);
	size_t path_len = query ? (size_t)(query - path_start) : strlen(path_start);
	if (path_len == 0) {
		size_t total = strlen(in);
		if (total >= cap) return -1;
		memcpy(out, in, total + 1);
		return 0;
	}

	char norm[RF_MAX_URL_LEN];
	size_t out_len = 0;
	const char *p = path_start;
	const char *end = path_start + path_len;
	while (p < end) {
		if (*p == '/') p++;
		const char *seg = p;
		while (p < end && *p != '/') p++;
		size_t slen = (size_t)(p - seg);
		if (slen == 0) {
			if (p == end && (out_len == 0 || norm[out_len - 1] != '/')) {
				if (out_len + 1 >= sizeof(norm)) return -1;
				norm[out_len++] = '/';
			}
			continue;
		}
		if (slen == 1 && seg[0] == '.') {
			if (p == end && (out_len == 0 || norm[out_len - 1] != '/')) {
				if (out_len + 1 >= sizeof(norm)) return -1;
				norm[out_len++] = '/';
			}
			continue;
		}
		if (slen == 2 && seg[0] == '.' && seg[1] == '.') {
			while (out_len > 0 && norm[out_len - 1] == '/') out_len--;
			while (out_len > 0 && norm[out_len - 1] != '/') out_len--;
			if (out_len > 0 && norm[out_len - 1] == '/') out_len--;
			if (p == end && (out_len == 0 || norm[out_len - 1] != '/')) {
				if (out_len + 1 >= sizeof(norm)) return -1;
				norm[out_len++] = '/';
			}
			continue;
		}
		if (out_len + 1 + slen >= sizeof(norm)) return -1;
		norm[out_len++] = '/';
		memcpy(norm + out_len, seg, slen);
		out_len += slen;
		if (p < end && *p == '/' && p + 1 == end) {
			if (out_len + 1 >= sizeof(norm)) return -1;
			norm[out_len++] = '/';
		}
	}
	if (out_len == 0) norm[out_len++] = '/';
	norm[out_len] = '\0';

	int n = snprintf(out, cap, "%.*s%s%s", (int)origin_len, in, norm, query ? query : "");
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static int resolve_redirect_url(const char *base_url, const char *location, char *out, size_t cap) {
	if (!base_url || !location || !location[0]) return -1;
	// Strip RFC 3986 fragment (#...) from Location before resolving/requesting.
	const char *hash = strchr(location, '#');
	size_t loc_len = hash ? (size_t)(hash - location) : strlen(location);
	if (loc_len == 0 || loc_len >= RF_MAX_URL_LEN) return -1;
	char loc[RF_MAX_URL_LEN];
	memcpy(loc, location, loc_len);
	loc[loc_len] = '\0';

	char raw[RF_MAX_URL_LEN];
	if (strncasecmp(loc, "https://", 8) == 0) {
		if (loc_len >= sizeof(raw)) return -1;
		memcpy(raw, "https://", 8);
		memcpy(raw + 8, loc + 8, loc_len - 8 + 1);
		return normalize_url_path(raw, out, cap);
	}
	if (strncmp(loc, "//", 2) == 0) {
		int n = snprintf(raw, sizeof(raw), "https:%s", loc);
		if (n <= 0 || (size_t)n >= sizeof(raw)) return -1;
		return normalize_url_path(raw, out, cap);
	}
	// Reject any other explicit scheme (http:, file:, gopher:, ftp:, data:, javascript:, etc.).
	for (const char *p = loc; *p && *p != '/' && *p != '?'; p++) {
		if (*p == ':') return -1;
	}
	const char *auth_start = base_url + 8;
	const char *path_start = auth_start;
	while (*path_start && *path_start != '/' && *path_start != '?' && *path_start != '#') path_start++;
	size_t origin_len = (size_t)(path_start - base_url);
	if (loc[0] == '/') {
		int n = snprintf(raw, sizeof(raw), "%.*s%s", (int)origin_len, base_url, loc);
		if (n <= 0 || (size_t)n >= sizeof(raw)) return -1;
		return normalize_url_path(raw, out, cap);
	}
	const char *base_end = path_start;
	while (*base_end && *base_end != '?' && *base_end != '#') base_end++;
	if (loc[0] == '?') {
		int n = snprintf(raw, sizeof(raw), "%.*s%s", (int)(base_end - base_url), base_url, loc);
		if (n <= 0 || (size_t)n >= sizeof(raw)) return -1;
		return normalize_url_path(raw, out, cap);
	}
	// Relative path against base directory.
	const char *last_slash = base_end;
	while (last_slash > path_start && *(last_slash - 1) != '/') last_slash--;
	int n;
	if (last_slash == path_start) {
		n = snprintf(raw, sizeof(raw), "%.*s/%s", (int)origin_len, base_url, loc);
	} else {
		n = snprintf(raw, sizeof(raw), "%.*s%s", (int)(last_slash - base_url), base_url, loc);
	}
	if (n <= 0 || (size_t)n >= sizeof(raw)) return -1;
	return normalize_url_path(raw, out, cap);
}

// ---- JSON escaping ---------------------------------------------------------------------------

static int buf_append_json_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c < 0x20u || c == 0x7fu || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			if (hw_buf_append(b, esc, 2) != 0) return -1;
		} else if (c == '\b') {
			if (hw_buf_append(b, "\\b", 2) != 0) return -1;
		} else if (c == '\f') {
			if (hw_buf_append(b, "\\f", 2) != 0) return -1;
		} else if (c == '\n') {
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
		} else if (c == '\r') {
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
		} else if (c == '\t') {
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
		} else {
			char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
			if (hw_buf_append(b, esc, 6) != 0) return -1;
		}
	}
	return hw_buf_append_u8(b, '"');
}

static int buf_append_fmt(hw_buf *b, const char *fmt, ...) {
	char stack[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(stack, sizeof(stack), fmt, ap);
	va_end(ap);
	if (n < 0) return -1;
	if ((size_t)n < sizeof(stack)) return hw_buf_append(b, stack, (size_t)n);
	char *heap = (char *)malloc((size_t)n + 1);
	if (!heap) return -1;
	va_start(ap, fmt);
	int m = vsnprintf(heap, (size_t)n + 1, fmt, ap);
	va_end(ap);
	int rc = (m >= 0) ? hw_buf_append(b, heap, (size_t)m) : -1;
	free(heap);
	return rc;
}

// ---- Data structures -------------------------------------------------------------------------

typedef struct rf_manifest_item {
	char name[RF_MAX_NAME_LEN];
	char url[RF_MAX_URL_LEN];
	char host[RF_MAX_HOST_LEN];
} rf_manifest_item;

typedef struct rf_state_entry {
	char name[RF_MAX_NAME_LEN];
	char url[RF_MAX_URL_LEN];
	char final_url[RF_MAX_URL_LEN];
	size_t bytes;
	char sha256[65];
	long status;
	long max_age_s; // -1 if unknown/absent
	char fetched_at[32];
	char error[128];
	char content_type[128];
	char kind[32];
	char etag[128];
	char last_modified[64];
} rf_state_entry;

typedef struct rf_host_clock {
	char host[RF_MAX_HOST_LEN];
	uint64_t last_done_ms;
} rf_host_clock;

typedef struct rf_resp {
	hw_buf body;
	int overflow;
	int header_error;
	int chunked;
	long retry_after_s; // -1 if absent or unparseable
	int64_t content_length; // -1 if absent
	long cache_max_age_s; // -1 if absent
	long cache_age_s; // -1 if absent
	long expires_delta_s; // -1 if absent
	int cache_no_store;
	char content_type[128];
	char content_encoding[64];
	char etag[128];
	char last_modified[64];
	char location[RF_MAX_URL_LEN];
	char final_url[RF_MAX_URL_LEN];
	int redirect_count;
} rf_resp;

typedef struct rf_config {
	const char *manifest_path;
	const char *out_dir;
	const char *state_path;
	const char *user_agent;
	int delay_ms;
	int max_retries;
	int timeout_ms;
	int revalidate;
} rf_config;

// ---- Curl callbacks --------------------------------------------------------------------------

static size_t rf_write_cb(const char *ptr, size_t size, size_t nmemb, void *userdata) {
	rf_resp *r = (rf_resp *)userdata;
	if (size == 0 || nmemb == 0) return 0;
	if (size > SIZE_MAX / nmemb) {
		r->overflow = 1;
		return 0;
	}
	size_t total = size * nmemb;
	if (total > RF_MAX_RESP_BYTES || hw_buf_avail(&r->body) > RF_MAX_RESP_BYTES - total) {
		r->overflow = 1;
		return 0;
	}
	if (hw_buf_append(&r->body, ptr, total) != 0) {
		r->overflow = 1;
		return 0;
	}
	return total;
}

static const char *skip_ws(const char *s) {
	while (*s == ' ' || *s == '\t') s++;
	return s;
}

static long parse_http_date_delta_s(const char *s) {
	// Parse RFC 9110 IMF-fixdate: "Wed, 21 Oct 2026 07:28:00 GMT"
	static const char *const months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
	                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	const char *comma = strchr(s, ',');
	if (!comma) return -1;
	const char *p = skip_ws(comma + 1);
	int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
	char mon_s[4] = {0};
	char tz[4] = {0};
	if (sscanf(p, "%d %3s %d %d:%d:%d %3s", &day, mon_s, &year, &hh, &mm, &ss, tz) != 7) return -1;
	if (strcasecmp(tz, "GMT") != 0) return -1;
	if (day < 1 || day > 31 || year < 1970 || year > 2100 || hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 ||
	    ss > 60) {
		return -1;
	}
	int mon = -1;
	for (int i = 0; i < 12; i++) {
		if (strcasecmp(mon_s, months[i]) == 0) {
			mon = i;
			break;
		}
	}
	if (mon < 0 || !is_valid_calendar_date(year, mon + 1, day)) return -1;
	struct tm tm_utc;
	memset(&tm_utc, 0, sizeof(tm_utc));
	tm_utc.tm_mday = day;
	tm_utc.tm_mon = mon;
	tm_utc.tm_year = year - 1900;
	tm_utc.tm_hour = hh;
	tm_utc.tm_min = mm;
	tm_utc.tm_sec = ss;
	time_t target = timegm(&tm_utc);
	if (target == (time_t)-1) return -1;
	time_t now = time(NULL);
	if (target <= now) return 0;
	long diff = (long)(target - now);
	return diff > 3600L ? 3600L : diff;
}

static void rf_resp_reset_headers(rf_resp *r) {
	r->chunked = 0;
	r->retry_after_s = -1;
	r->content_length = -1;
	r->cache_max_age_s = -1;
	r->cache_age_s = -1;
	r->expires_delta_s = -1;
	r->cache_no_store = 0;
	r->content_type[0] = '\0';
	r->content_encoding[0] = '\0';
	r->etag[0] = '\0';
	r->last_modified[0] = '\0';
	r->location[0] = '\0';
}

static long rf_resp_effective_max_age(const rf_resp *r) {
	if (r->cache_no_store) return 0;
	long base = r->cache_max_age_s;
	if (base < 0) base = r->expires_delta_s;
	if (base < 0) return -1;
	if (r->cache_age_s > 0) {
		if (r->cache_age_s >= base) return 0;
		base -= r->cache_age_s;
	}
	return base;
}

static int header_has_token(const char *val, const char *want) {
	if (!val || !want) return 0;
	size_t wlen = strlen(want);
	const char *p = val;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *tok = p;
		while (*p && *p != ',') p++;
		size_t len = (size_t)(p - tok);
		while (len > 0 && (tok[len - 1] == ' ' || tok[len - 1] == '\t')) len--;
		if (len == wlen && strncasecmp(tok, want, wlen) == 0) return 1;
	}
	return 0;
}

static void parse_cache_control(const char *val, rf_resp *r) {
	if (!val) return;
	const char *p = val;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *tok = p;
		while (*p && *p != ',') p++;
		size_t len = (size_t)(p - tok);
		while (len > 0 && (tok[len - 1] == ' ' || tok[len - 1] == '\t')) len--;
		if (len == 8 && strncasecmp(tok, "no-store", 8) == 0) {
			r->cache_no_store = 1;
		} else if (len > 8 && strncasecmp(tok, "max-age=", 8) == 0) {
			const char *v = tok + 8;
			size_t vlen = len - 8;
			if (vlen >= 2 && v[0] == '"' && v[vlen - 1] == '"') {
				v++;
				vlen -= 2;
			}
			if (vlen > 0 && isdigit((unsigned char)*v)) {
				char num[32];
				size_t copy = vlen < sizeof(num) - 1 ? vlen : sizeof(num) - 1;
				memcpy(num, v, copy);
				num[copy] = '\0';
				errno = 0;
				char *end = NULL;
				long secs = strtol(num, &end, 10);
				if (end == num + copy && secs >= 0) {
					if (errno == ERANGE || secs > 2592000L) secs = 2592000L;
					r->cache_max_age_s = secs;
				}
			}
		}
	}
}

static void strip_ctl_chars(char *s, size_t len) {
	if (!s) return;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20 || c == 0x7f) s[i] = ' ';
	}
}

static size_t rf_header_cb(const char *ptr, size_t size, size_t nmemb, void *userdata) {
	rf_resp *r = (rf_resp *)userdata;
	if (size == 0 || nmemb == 0) return 0;
	if (size > SIZE_MAX / nmemb) return 0;
	size_t total = size * nmemb;
	if (total > 8192) return total;
	char line[RF_MAX_URL_LEN + 64];
	size_t n = total < sizeof(line) - 1 ? total : sizeof(line) - 1;
	memcpy(line, ptr, n);
	line[n] = '\0';
	while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n' || line[n - 1] == ' ' || line[n - 1] == '\t')) {
		line[--n] = '\0';
	}
	strip_ctl_chars(line, n);
	if (strncmp(line, "HTTP/", 5) == 0) {
		rf_resp_reset_headers(r);
		return total;
	}
	unsigned char h0 = (unsigned char)line[0];
	if (h0 >= 'A' && h0 <= 'Z') h0 = (unsigned char)(h0 + 32);
	if (h0 == 'r' && strncasecmp(line, "Retry-After:", 12) == 0) {
		const char *v = skip_ws(line + 12);
		if (isdigit((unsigned char)*v)) {
			errno = 0;
			char *end = NULL;
			long secs = strtol(v, &end, 10);
			if (end != v && *skip_ws(end) == '\0' && (errno == ERANGE || secs >= 0)) {
				if (errno == ERANGE || secs > 3600L) secs = 3600L;
				r->retry_after_s = secs;
			}
		} else {
			long secs = parse_http_date_delta_s(v);
			if (secs >= 0) r->retry_after_s = secs;
		}
	} else if (h0 == 'x' && strncasecmp(line, "X-RateLimit-Reset:", 18) == 0) {
		if (r->retry_after_s < 0) {
			const char *v = skip_ws(line + 18);
			if (isdigit((unsigned char)*v)) {
				errno = 0;
				char *end = NULL;
				long long val = strtoll(v, &end, 10);
				if (end != v && *skip_ws(end) == '\0' && (errno == ERANGE || val >= 0)) {
					if (errno == ERANGE) {
						r->retry_after_s = 3600L;
					} else if (val > 1000000000LL) {
						time_t now = time(NULL);
						long long delta = val - (long long)now;
						if (delta < 0) delta = 0;
						r->retry_after_s = (delta > 3600LL) ? 3600L : (long)delta;
					} else {
						r->retry_after_s = (val > 3600LL) ? 3600L : (long)val;
					}
				}
			}
		}
	} else if (h0 == 'c' && strncasecmp(line, "Content-Type:", 13) == 0) {
		const char *v = skip_ws(line + 13);
		snprintf(r->content_type, sizeof(r->content_type), "%.127s", v);
	} else if (h0 == 'c' && strncasecmp(line, "Content-Encoding:", 17) == 0) {
		const char *v = skip_ws(line + 17);
		snprintf(r->content_encoding, sizeof(r->content_encoding), "%.63s", v);
	} else if (h0 == 'e' && strncasecmp(line, "ETag:", 5) == 0) {
		const char *v = skip_ws(line + 5);
		snprintf(r->etag, sizeof(r->etag), "%.127s", v);
	} else if (h0 == 'l' && strncasecmp(line, "Last-Modified:", 14) == 0) {
		const char *v = skip_ws(line + 14);
		snprintf(r->last_modified, sizeof(r->last_modified), "%.63s", v);
	} else if (h0 == 'c' && strncasecmp(line, "Cache-Control:", 14) == 0) {
		parse_cache_control(skip_ws(line + 14), r);
	} else if (h0 == 'a' && strncasecmp(line, "Age:", 4) == 0) {
		const char *v = skip_ws(line + 4);
		if (isdigit((unsigned char)*v)) {
			errno = 0;
			char *end = NULL;
			long secs = strtol(v, &end, 10);
			if (end != v && *skip_ws(end) == '\0' && (errno == ERANGE || secs >= 0)) {
				if (errno == ERANGE || secs > 2592000L) secs = 2592000L;
				r->cache_age_s = secs;
			}
		}
	} else if (h0 == 'e' && strncasecmp(line, "Expires:", 8) == 0) {
		const char *v = skip_ws(line + 8);
		long secs = parse_http_date_delta_s(v);
		// RFC 9111 section 5.3: invalid Expires values (especially "0" or "-1") mean already expired.
		r->expires_delta_s = (secs >= 0) ? secs : 0;
	} else if (h0 == 't' && strncasecmp(line, "Transfer-Encoding:", 18) == 0) {
		if (header_has_token(skip_ws(line + 18), "chunked")) r->chunked = 1;
	} else if (h0 == 'l' && strncasecmp(line, "Location:", 9) == 0) {
		const char *v = skip_ws(line + 9);
		size_t vlen = strlen(v);
		if (vlen > 0 && vlen < sizeof(r->location)) {
			memcpy(r->location, v, vlen + 1);
		} else if (vlen >= sizeof(r->location)) {
			r->header_error = 1;
			return 0;
		}
	} else if (h0 == 'c' && strncasecmp(line, "Content-Length:", 15) == 0) {
		const char *v = skip_ws(line + 15);
		if (isdigit((unsigned char)*v)) {
			errno = 0;
			char *end = NULL;
			unsigned long long clen = strtoull(v, &end, 10);
			if (end != v && *skip_ws(end) == '\0') {
				if (errno == ERANGE || clen > (unsigned long long)RF_MAX_RESP_BYTES) {
					r->overflow = 1;
					return 0;
				}
				if (r->content_length >= 0 && (int64_t)clen != r->content_length) {
					r->header_error = 1;
					return 0;
				}
				r->content_length = (int64_t)clen;
			}
		}
	}
	return total;
}

// ---- Manifest and state I/O ------------------------------------------------------------------

static void trim_eol(char *line) {
	size_t n = strlen(line);
	while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) {
		line[--n] = '\0';
	}
}

static int load_manifest(const char *path, rf_manifest_item **out_items, size_t *out_count) {
	FILE *fp = fopen(path, "r");
	if (!fp) {
		fprintf(stderr, "roblox-fetch: failed to open manifest '%s': %s\n", path, strerror(errno));
		return -1;
	}
	rf_manifest_item *items = (rf_manifest_item *)calloc(RF_MAX_ENTRIES, sizeof(*items));
	if (!items) {
		fclose(fp);
		return -1;
	}
	size_t count = 0;
	char line[RF_MAX_NAME_LEN + RF_MAX_URL_LEN + 64];
	int lineno = 0;
	while (fgets(line, sizeof(line), fp) != NULL) {
		lineno++;
		size_t raw_len = strlen(line);
		if (raw_len == sizeof(line) - 1 && line[raw_len - 1] != '\n' && !feof(fp)) {
			fprintf(stderr, "roblox-fetch: %s:%d: line exceeds maximum length\n", path, lineno);
			free(items);
			fclose(fp);
			return -1;
		}
		trim_eol(line);
		char *line_start = line;
		if (lineno == 1 && (unsigned char)line_start[0] == 0xef && (unsigned char)line_start[1] == 0xbb &&
		    (unsigned char)line_start[2] == 0xbf) {
			line_start += 3;
		}
		const char *s = skip_ws(line_start);
		if (!*s || *s == '#') continue;
		const char *tab = strchr(s, '\t');
		if (!tab) {
			fprintf(stderr, "roblox-fetch: %s:%d: expected 'name<TAB>url'\n", path, lineno);
			free(items);
			fclose(fp);
			return -1;
		}
		size_t name_len = (size_t)(tab - s);
		if (name_len == 0 || name_len >= RF_MAX_NAME_LEN) {
			fprintf(stderr, "roblox-fetch: %s:%d: invalid name length\n", path, lineno);
			free(items);
			fclose(fp);
			return -1;
		}
		const char *url = skip_ws(tab + 1);
		if (strchr(url, '\t') != NULL) {
			fprintf(stderr, "roblox-fetch: %s:%d: unexpected extra tab column\n", path, lineno);
			free(items);
			fclose(fp);
			return -1;
		}
		size_t url_len = strlen(url);
		if (url_len == 0 || url_len >= RF_MAX_URL_LEN) {
			fprintf(stderr, "roblox-fetch: %s:%d: invalid url length\n", path, lineno);
			free(items);
			fclose(fp);
			return -1;
		}
		if (count >= RF_MAX_ENTRIES) {
			fprintf(stderr, "roblox-fetch: manifest exceeds max %d entries\n", RF_MAX_ENTRIES);
			free(items);
			fclose(fp);
			return -1;
		}
		rf_manifest_item *it = &items[count];
		memcpy(it->name, s, name_len);
		it->name[name_len] = '\0';
		if (!is_safe_name(it->name)) {
			fprintf(stderr, "roblox-fetch: %s:%d: unsafe name '%s'\n", path, lineno, it->name);
			free(items);
			fclose(fp);
			return -1;
		}
		for (size_t j = 0; j < count; j++) {
			if (strcmp(items[j].name, it->name) == 0) {
				fprintf(stderr, "roblox-fetch: %s:%d: duplicate entry name '%s'\n", path, lineno, it->name);
				free(items);
				fclose(fp);
				return -1;
			}
		}
		memcpy(it->url, url, url_len + 1);
		if (extract_https_host(it->url, it->host, sizeof(it->host)) != 0) {
			fprintf(stderr, "roblox-fetch: %s:%d: disallowed or invalid Roblox HTTPS URL ('%s')\n", path, lineno,
			        it->url);
			free(items);
			fclose(fp);
			return -1;
		}
		memcpy(it->url, "https://", 8);
		count++;
	}
	fclose(fp);
	*out_items = items;
	*out_count = count;
	return 0;
}

static rf_state_entry *find_state(rf_state_entry *entries, size_t count, const char *name) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(entries[i].name, name) == 0) return &entries[i];
	}
	return NULL;
}

static void upsert_state(rf_state_entry *entries, size_t *count, const rf_state_entry *src) {
	rf_state_entry *dst = find_state(entries, *count, src->name);
	if (!dst) {
		if (*count >= RF_MAX_ENTRIES) return;
		dst = &entries[(*count)++];
	}
	*dst = *src;
}

static void sanitize_tsv_field(char *s) {
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c < 0x20 || c == 0x7f) *s = ' ';
	}
}

static int load_state(const char *path, rf_state_entry *entries, size_t *count) {
	*count = 0;
	FILE *fp = fopen(path, "r");
	if (!fp) return 0; // no prior state yet
	char line[RF_MAX_NAME_LEN + (2 * RF_MAX_URL_LEN) + 1024];
	int lineno = 0;
	while (fgets(line, sizeof(line), fp) != NULL) {
		lineno++;
		size_t raw_len = strlen(line);
		if (raw_len == sizeof(line) - 1 && line[raw_len - 1] != '\n' && !feof(fp)) {
			int ch;
			while ((ch = fgetc(fp)) != EOF && ch != '\n') {
			}
			continue;
		}
		trim_eol(line);
		char *p = line;
		if (lineno == 1 && (unsigned char)p[0] == 0xef && (unsigned char)p[1] == 0xbb &&
		    (unsigned char)p[2] == 0xbf) {
			p += 3;
		}
		if (!p[0] || p[0] == '#') continue;
		// name\turl\tbytes\tsha256\tstatus\tfetched_at\terror[\tct\tkind\tetag\tlast_mod\tfinal_url\tmax_age]
		char *fields[13] = {0};
		int nf = 0;
		while (nf < 13) {
			fields[nf++] = p;
			char *tab = strchr(p, '\t');
			if (!tab) break;
			*tab = '\0';
			p = tab + 1;
		}
		if (nf < 6) continue;
		size_t name_len = strlen(fields[0]);
		size_t url_len = strlen(fields[1]);
		if (name_len == 0 || name_len >= sizeof(((rf_state_entry *)0)->name) || url_len == 0 ||
		    url_len >= sizeof(((rf_state_entry *)0)->url)) {
			continue;
		}
		rf_state_entry e;
		memset(&e, 0, sizeof(e));
		e.max_age_s = -1;
		memcpy(e.name, fields[0], name_len + 1);
		memcpy(e.url, fields[1], url_len + 1);
		char host_chk[RF_MAX_HOST_LEN];
		if (!is_safe_name(e.name) || extract_https_host(e.url, host_chk, sizeof(host_chk)) != 0) continue;
		memcpy(e.url, "https://", 8);
		e.bytes = (size_t)strtoull(fields[2], NULL, 10);
		snprintf(e.sha256, sizeof(e.sha256), "%.*s", (int)(sizeof(e.sha256) - 1), fields[3]);
		e.status = strtol(fields[4], NULL, 10);
		snprintf(e.fetched_at, sizeof(e.fetched_at), "%.*s", (int)(sizeof(e.fetched_at) - 1), fields[5]);
		if (nf >= 7) snprintf(e.error, sizeof(e.error), "%.*s", (int)(sizeof(e.error) - 1), fields[6]);
		if (nf >= 8) {
			snprintf(e.content_type, sizeof(e.content_type), "%.*s", (int)(sizeof(e.content_type) - 1), fields[7]);
		}
		if (nf >= 9) snprintf(e.kind, sizeof(e.kind), "%.*s", (int)(sizeof(e.kind) - 1), fields[8]);
		if (nf >= 10) snprintf(e.etag, sizeof(e.etag), "%.*s", (int)(sizeof(e.etag) - 1), fields[9]);
		if (nf >= 11) {
			snprintf(e.last_modified, sizeof(e.last_modified), "%.*s", (int)(sizeof(e.last_modified) - 1), fields[10]);
		}
		if (nf >= 12 && fields[11][0] && strlen(fields[11]) < sizeof(e.final_url) &&
		    extract_https_host(fields[11], host_chk, sizeof(host_chk)) == 0) {
			memcpy(e.final_url, fields[11], strlen(fields[11]) + 1);
			memcpy(e.final_url, "https://", 8);
		}
		if (nf >= 13 && fields[12][0]) {
			errno = 0;
			char *end = NULL;
			long ma = strtol(fields[12], &end, 10);
			if (errno == 0 && end != fields[12] && *end == '\0' && ma >= -1 && ma <= 2592000L) {
				e.max_age_s = ma;
			}
		}
		upsert_state(entries, count, &e);
	}
	fclose(fp);
	return 0;
}

static int save_state(const char *path, const rf_state_entry *entries, size_t count) {
	hw_buf b;
	hw_buf_init(&b);
	static const char hdr[] = "# name\turl\tbytes\tsha256\tstatus\tfetched_at\terror\t"
	                          "content_type\tkind\tetag\tlast_modified\tfinal_url\tmax_age_s\n";
	if (hw_buf_append(&b, hdr, sizeof(hdr) - 1) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	for (size_t i = 0; i < count; i++) {
		const rf_state_entry *e = &entries[i];
		if (buf_append_fmt(&b, "%s\t%s\t%zu\t%s\t%ld\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%ld\n", e->name, e->url, e->bytes,
		                   e->sha256, e->status, e->fetched_at, e->error, e->content_type, e->kind, e->etag,
		                   e->last_modified, e->final_url, e->max_age_s) != 0) {
			hw_buf_free(&b);
			return -1;
		}
	}
	int rc = write_file_atomic(path, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc;
}

static int save_manifest_json(const char *path, const rf_state_entry *entries, size_t count) {
	hw_buf b;
	hw_buf_init(&b);
	char ts[32];
	iso8601_now(ts, sizeof(ts));
	if (buf_append_fmt(&b, "{\n  \"generated_at\": \"%s\",\n  \"entries\": [\n", ts) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	for (size_t i = 0; i < count; i++) {
		const rf_state_entry *e = &entries[i];
		char rel[RF_MAX_NAME_LEN + 16];
		snprintf(rel, sizeof(rel), "raw/%s.json", e->name);
		if (hw_buf_append(&b, "    {\n      \"name\": ", 20) != 0 || buf_append_json_str(&b, e->name) != 0 ||
		    hw_buf_append(&b, ",\n      \"url\": ", 15) != 0 || buf_append_json_str(&b, e->url) != 0 ||
		    buf_append_fmt(&b, ",\n      \"bytes\": %zu,\n      \"sha256\": ", e->bytes) != 0 ||
		    buf_append_json_str(&b, e->sha256) != 0 ||
		    buf_append_fmt(&b, ",\n      \"status\": %ld,\n      \"fetched_at\": ", e->status) != 0 ||
		    buf_append_json_str(&b, e->fetched_at) != 0 || hw_buf_append(&b, ",\n      \"file\": ", 16) != 0 ||
		    buf_append_json_str(&b, rel) != 0) {
			hw_buf_free(&b);
			return -1;
		}
		if (e->content_type[0]) {
			if (hw_buf_append(&b, ",\n      \"content_type\": ", 24) != 0 ||
			    buf_append_json_str(&b, e->content_type) != 0) {
				hw_buf_free(&b);
				return -1;
			}
		}
		if (e->kind[0]) {
			if (hw_buf_append(&b, ",\n      \"kind\": ", 16) != 0 || buf_append_json_str(&b, e->kind) != 0) {
				hw_buf_free(&b);
				return -1;
			}
		}
		if (e->etag[0]) {
			if (hw_buf_append(&b, ",\n      \"etag\": ", 16) != 0 || buf_append_json_str(&b, e->etag) != 0) {
				hw_buf_free(&b);
				return -1;
			}
		}
		if (e->final_url[0] && strcmp(e->final_url, e->url) != 0) {
			if (hw_buf_append(&b, ",\n      \"final_url\": ", 21) != 0 ||
			    buf_append_json_str(&b, e->final_url) != 0) {
				hw_buf_free(&b);
				return -1;
			}
		}
		if (e->max_age_s >= 0) {
			if (buf_append_fmt(&b, ",\n      \"max_age_s\": %ld", e->max_age_s) != 0) {
				hw_buf_free(&b);
				return -1;
			}
		}
		if (e->error[0]) {
			if (hw_buf_append(&b, ",\n      \"error\": ", 17) != 0 || buf_append_json_str(&b, e->error) != 0) {
				hw_buf_free(&b);
				return -1;
			}
		}
		if (buf_append_fmt(&b, "\n    }%s\n", (i + 1 < count) ? "," : "") != 0) {
			hw_buf_free(&b);
			return -1;
		}
	}
	if (hw_buf_append(&b, "  ]\n}\n", 6) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = write_file_atomic(path, hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc;
}

// ---- Per-host and global rate limiting -------------------------------------------------------

static uint64_t get_host_last_done(rf_host_clock *clocks, size_t *count, const char *host) {
	for (size_t i = 0; i < *count; i++) {
		if (strcmp(clocks[i].host, host) == 0) return clocks[i].last_done_ms;
	}
	if (*count < RF_MAX_HOST_CLOCKS) {
		snprintf(clocks[*count].host, sizeof(clocks[*count].host), "%s", host);
		clocks[*count].last_done_ms = 0;
		(*count)++;
	} else {
		// Evict the oldest host clock so CDN fallback shards never drop rate limiting.
		size_t oldest = 0;
		for (size_t i = 1; i < *count; i++) {
			if (clocks[i].last_done_ms < clocks[oldest].last_done_ms) oldest = i;
		}
		snprintf(clocks[oldest].host, sizeof(clocks[oldest].host), "%s", host);
		clocks[oldest].last_done_ms = 0;
	}
	return 0;
}

static void set_host_last_done(rf_host_clock *clocks, size_t count, const char *host, uint64_t ms) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(clocks[i].host, host) == 0) {
			clocks[i].last_done_ms = ms;
			return;
		}
	}
}

// ---- Content-type sniffing and HTML block detection ------------------------------------------

static int sanitize_mime_type(const char *raw, char *out, size_t cap) {
	if (!raw || !raw[0] || cap < 4) return -1;
	const char *s = skip_ws(raw);
	const char *semi = strchr(s, ';');
	size_t n = semi ? (size_t)(semi - s) : strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1])) n--;
	if (n < 3 || n >= cap) return -1;
	int slashes = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '/') {
			if (i == 0 || i + 1 == n || slashes > 0) return -1;
			slashes++;
			out[i] = '/';
		} else if (isalnum(c) || c == '-' || c == '.' || c == '+') {
			out[i] = (char)tolower(c);
		} else {
			return -1;
		}
	}
	if (slashes != 1) return -1;
	out[n] = '\0';
	return 0;
}

static void sniff_content_type(const uint8_t *data, size_t len, const char *hdr_ct, char *out_ct, size_t ct_cap,
                               char *out_kind, size_t kind_cap) {
	const char *ct = "application/octet-stream";
	const char *kind = "binary";

	if (len >= 10 && data[0] == 0x1f && data[1] == 0x8b && data[2] == 0x08 && (data[3] & 0xe0U) == 0) {
		ct = "application/gzip";
		kind = "gzip";
	} else if (len >= 4 && data[0] == 0x28 && data[1] == 0xb5 && data[2] == 0x2f && data[3] == 0xfd) {
		ct = "application/zstd";
		kind = "zstd";
	} else if (len >= 4 && data[0] == 0x04 && data[1] == 0x22 && data[2] == 0x4d && data[3] == 0x18) {
		ct = "application/x-lz4";
		kind = "lz4";
	} else if (len >= 8 && memcmp(data, "<roblox!", 8) == 0) {
		ct = "application/x-roblox-rbxm";
		kind = "rbxm";
	} else if (len >= 8 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0) {
		ct = "image/png";
		kind = "png";
	} else if (len >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff) {
		ct = "image/jpeg";
		kind = "jpeg";
	} else if (len >= 6 && (memcmp(data, "GIF87a", 6) == 0 || memcmp(data, "GIF89a", 6) == 0)) {
		ct = "image/gif";
		kind = "gif";
	} else if (len >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0) {
		ct = "image/webp";
		kind = "webp";
	} else if (len >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WAVE", 4) == 0) {
		ct = "audio/wav";
		kind = "wav";
	} else if (len >= 12 && memcmp(data + 4, "ftyp", 4) == 0) {
		if (memcmp(data + 8, "avif", 4) == 0 || memcmp(data + 8, "avis", 4) == 0) {
			ct = "image/avif";
			kind = "avif";
		} else {
			ct = "video/mp4";
			kind = "mp4";
		}
	} else if (len >= 4 && data[0] == 0x1a && data[1] == 0x45 && data[2] == 0xdf && data[3] == 0xa3) {
		ct = "video/webm";
		kind = "webm";
	} else if (len >= 4 && memcmp(data, "OggS", 4) == 0) {
		ct = "audio/ogg";
		kind = "ogg";
	} else if (len >= 4 && memcmp(data, "fLaC", 4) == 0) {
		ct = "audio/flac";
		kind = "flac";
	} else if ((len >= 3 && memcmp(data, "ID3", 3) == 0) ||
	           (len >= 4 && data[0] == 0xff && (data[1] & 0xe0U) == 0xe0U && (data[1] & 0x18U) != 0x08U &&
	            (data[1] & 0x06U) == 0x02U && (data[2] & 0xf0U) != 0xf0U && (data[2] & 0xf0U) != 0x00U &&
	            (data[2] & 0x0cU) != 0x0cU)) {
		ct = "audio/mpeg";
		kind = "mp3";
	} else if (len >= 4 && memcmp(data, "DDS ", 4) == 0) {
		ct = "image/vnd-ms.dds";
		kind = "dds";
	} else if (len >= 12 && data[0] == 0xab && memcmp(data + 1, "KTX ", 4) == 0) {
		ct = "image/ktx";
		kind = "ktx";
	} else if (len >= 11 && memcmp(data, "#?RADIANCE\n", 11) == 0) {
		ct = "image/vnd.radiance";
		kind = "hdr";
	} else if (len >= 4 && memcmp(data, "wOF2", 4) == 0) {
		ct = "font/woff2";
		kind = "woff2";
	} else if (len >= 4 && memcmp(data, "wOFF", 4) == 0) {
		ct = "font/woff";
		kind = "woff";
	} else if (len >= 4 && memcmp(data, "OTTO", 4) == 0) {
		ct = "font/otf";
		kind = "otf";
	} else if (len >= 4 && data[0] == 0x00 && data[1] == 0x01 && data[2] == 0x00 && data[3] == 0x00) {
		ct = "font/ttf";
		kind = "ttf";
	} else if (len >= 21 && memcmp(data, "Kaydara FBX Binary  \0", 21) == 0) {
		ct = "application/octet-stream";
		kind = "fbx";
	} else if (len >= 4 && memcmp(data, "glTF", 4) == 0) {
		ct = "model/gltf-binary";
		kind = "glb";
	} else if (len >= 12 && memcmp(data, "version ", 8) == 0 && isdigit(data[8]) && data[9] == '.' &&
	           isdigit(data[10]) && isdigit(data[11])) {
		ct = "application/x-roblox-mesh";
		kind = "mesh";
	} else if (len >= 8 && memcmp(data, "ROBLOX\x00\x00", 8) == 0) {
		ct = "application/x-roblox-animation";
		kind = "anim";
	} else if (len >= 8 && memcmp(data, "RBXH", 4) == 0) {
		ct = "application/x-roblox-asset";
		kind = "rbxh";
	} else if (hdr_ct && header_has_token(hdr_ct, "br")) {
		ct = "application/brotli";
		kind = "brotli";
	} else {
		const uint8_t *p = data;
		size_t avail = len;
		if (avail >= 3 && p[0] == 0xef && p[1] == 0xbb && p[2] == 0xbf) {
			p += 3;
			avail -= 3;
		}
		while (avail > 0 && isspace(*p)) {
			p++;
			avail--;
		}
		if (avail > 0 && (*p == '{' || *p == '[')) {
			ct = "application/json";
			kind = "json";
		} else if (avail >= 7 && (strncasecmp((const char *)p, "<roblox", 7) == 0 ||
		                          (avail >= 5 && strncasecmp((const char *)p, "<?xml", 5) == 0))) {
			ct = "application/xml";
			kind = "rbxmx";
		} else if (avail >= 4 && strncasecmp((const char *)p, "<svg", 4) == 0) {
			ct = "image/svg+xml";
			kind = "svg";
		} else if ((avail >= 9 && strncasecmp((const char *)p, "<!doctype", 9) == 0) ||
		           (avail >= 5 && strncasecmp((const char *)p, "<html", 5) == 0)) {
			ct = "text/html";
			kind = "html";
		} else if (sanitize_mime_type(hdr_ct, out_ct, ct_cap) == 0) {
			snprintf(out_kind, kind_cap, "%s",
			         strcasestr(out_ct, "json") ? "json" : (strcasestr(out_ct, "text/") ? "text" : "binary"));
			return;
		}
	}
	snprintf(out_ct, ct_cap, "%s", ct);
	snprintf(out_kind, kind_cap, "%s", kind);
}

static int is_valid_json_structure(const uint8_t *data, size_t len) {
	if (!data || len == 0) return 0;
	size_t i = 0;
	if (len >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf) i = 3;
	while (i < len && isspace(data[i])) i++;
	if (i >= len || (data[i] != '{' && data[i] != '[')) return 0;

	char stack[256];
	size_t depth = 0;
	int in_str = 0;
	int esc = 0;
	int root_done = 0;

	for (; i < len; i++) {
		uint8_t c = data[i];
		if (root_done) {
			if (!isspace(c)) return 0;
			continue;
		}
		if (in_str) {
			if (esc) {
				esc = 0;
			} else if (c == '\\') {
				esc = 1;
			} else if (c == '"') {
				in_str = 0;
			} else if (c < 0x20) {
				return 0;
			}
			continue;
		}
		if (c == '"') {
			in_str = 1;
		} else if (c == '{' || c == '[') {
			if (depth >= sizeof(stack)) return 0;
			stack[depth++] = (c == '{') ? '}' : ']';
		} else if (c == '}' || c == ']') {
			if (depth == 0 || stack[depth - 1] != (char)c) return 0;
			depth--;
			if (depth == 0) root_done = 1;
		}
	}
	return (!in_str && !esc && depth == 0 && root_done) ? 1 : 0;
}

static int extract_json_location(const uint8_t *data, size_t len, char *out, size_t cap) {
	if (!data || len == 0 || !out || cap == 0) return -1;
	static const char key[] = "\"location\"";
	const size_t klen = sizeof(key) - 1;
	const uint8_t *p = data;
	const uint8_t *end = data + len;
	while ((size_t)(end - p) > klen) {
		if (memcmp(p, key, klen) == 0) {
			// Require '{' or ',' (with optional whitespace) immediately before "location" to ensure it's a key.
			const uint8_t *b = p;
			while (b > data && isspace(*(b - 1))) b--;
			if (b == data || (*(b - 1) != '{' && *(b - 1) != ',')) {
				p++;
				continue;
			}
			const uint8_t *q = p + klen;
			while (q < end && isspace(*q)) q++;
			if (q < end && *q == ':') {
				q++;
				while (q < end && isspace(*q)) q++;
				if (q < end && *q == '"') {
					q++;
					size_t o = 0;
					while (q < end && *q != '"') {
						unsigned char c = *q++;
						if (c == '\\' && q < end) {
							unsigned char e = *q++;
							if (e == '/' || e == '"' || e == '\\') {
								c = e;
							} else if (e == 'u' && (size_t)(end - q) >= 4 && q[0] == '0' && q[1] == '0' &&
							           q[2] == '2' && (q[3] == 'f' || q[3] == 'F')) {
								c = '/';
								q += 4;
							} else if (e == 'u' && (size_t)(end - q) >= 4 && q[0] == '0' && q[1] == '0' &&
							           q[2] == '3' && (q[3] == 'd' || q[3] == 'D')) {
								c = '=';
								q += 4;
							} else if (e == 'u' && (size_t)(end - q) >= 4 && q[0] == '0' && q[1] == '0' &&
							           q[2] == '2' && q[3] == '6') {
								c = '&';
								q += 4;
							} else {
								return -1;
							}
						}
						if (c < 0x20 || c >= 0x7f || o + 1 >= cap) return -1;
						out[o++] = (char)c;
					}
					if (q < end && *q == '"' && o > 0) {
						out[o] = '\0';
						char chk[RF_MAX_HOST_LEN];
						if (extract_https_host(out, chk, sizeof(chk)) != 0) return -1;
						memcpy(out, "https://", 8);
						return 0;
					}
					return -1;
				}
			}
		}
		p++;
	}
	return -1;
}

static int looks_like_html_block(const rf_resp *r) {
	if (r->content_type[0] && strcasestr(r->content_type, "text/html") != NULL) return 1;
	size_t avail = hw_buf_avail(&r->body);
	if (avail == 0) return 0;
	const uint8_t *p = hw_buf_head(&r->body);
	if (avail >= 3 && p[0] == 0xef && p[1] == 0xbb && p[2] == 0xbf) {
		p += 3;
		avail -= 3;
	}
	while (avail > 0 && isspace(*p)) {
		p++;
		avail--;
	}
	if (avail == 0 || p[0] != '<') return 0;
	if (avail >= 7 && strncasecmp((const char *)p, "<roblox", 7) == 0) return 0;
	if (avail >= 5 && strncasecmp((const char *)p, "<?xml", 5) == 0) return 0;
	if (avail >= 9 && strncasecmp((const char *)p, "<!doctype", 9) == 0) return 1;
	if (avail >= 5 && strncasecmp((const char *)p, "<html", 5) == 0) return 1;
	if (avail >= 5 && strncasecmp((const char *)p, "<head", 5) == 0) return 1;
	if (avail >= 6 && strncasecmp((const char *)p, "<title", 6) == 0) return 1;
	return 0;
}

static int perform_single_get(const char *url, const rf_config *cfg, const char *if_none_match,
                              const char *if_modified_since, const char *resolve_entry, rf_resp *resp,
                              long *http_status, char *err, size_t err_cap) {
	hw_buf_clear(&resp->body);
	resp->overflow = 0;
	resp->header_error = 0;
	rf_resp_reset_headers(resp);
	*http_status = 0;
	err[0] = '\0';

	rf_curl *c = g_rf_curl.easy_init();
	if (!c) {
		snprintf(err, err_cap, "curl_easy_init failed");
		return -1;
	}
	rf_curl_slist *hdrs = NULL;
	rf_curl_slist *resolve_list = NULL;
	hdrs = g_rf_curl.slist_append(hdrs, "Accept: application/json, application/octet-stream;q=0.9, */*;q=0.5");
	if (if_none_match && if_none_match[0] && !has_crlf(if_none_match)) {
		char hbuf[160];
		int hn = snprintf(hbuf, sizeof(hbuf), "If-None-Match: %s", if_none_match);
		if (hn > 0 && (size_t)hn < sizeof(hbuf)) hdrs = g_rf_curl.slist_append(hdrs, hbuf);
	}
	if (if_modified_since && if_modified_since[0] && !has_crlf(if_modified_since)) {
		char hbuf[128];
		int hn = snprintf(hbuf, sizeof(hbuf), "If-Modified-Since: %s", if_modified_since);
		if (hn > 0 && (size_t)hn < sizeof(hbuf)) hdrs = g_rf_curl.slist_append(hdrs, hbuf);
	}
	if (resolve_entry && resolve_entry[0]) {
		resolve_list = g_rf_curl.slist_append(resolve_list, resolve_entry);
		g_rf_curl.easy_setopt(c, RF_CURLOPT_RESOLVE, resolve_list);
	}

	g_rf_curl.easy_setopt(c, RF_CURLOPT_URL, url);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_PROXY, "");
	g_rf_curl.easy_setopt(c, RF_CURLOPT_NOPROXY, "*");
	if (g_rf_curl.easy_setopt(c, RF_CURLOPT_PROTOCOLS_STR, "https") != 0) {
		(void)g_rf_curl.easy_setopt(c, RF_CURLOPT_PROTOCOLS, (long)RF_CURLPROTO_HTTPS);
	}
	g_rf_curl.easy_setopt(c, RF_CURLOPT_USERAGENT, cfg->user_agent);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_HTTPHEADER, hdrs);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_ACCEPT_ENCODING, "");
	g_rf_curl.easy_setopt(c, RF_CURLOPT_FOLLOWLOCATION, 0L);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_SSLVERSION, (long)RF_CURL_SSLVERSION_TLSv1_2);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_SSL_VERIFYPEER, 1L);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_SSL_VERIFYHOST, 2L);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_NOSIGNAL, 1L);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_CONNECTTIMEOUT_MS, (long)cfg->timeout_ms);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_TIMEOUT_MS, (long)cfg->timeout_ms);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_WRITEFUNCTION, rf_write_cb);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_WRITEDATA, resp);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_HEADERFUNCTION, rf_header_cb);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_HEADERDATA, resp);

	int rc = g_rf_curl.easy_perform(c);
	if (rc == 0) {
		(void)g_rf_curl.easy_getinfo(c, RF_CURLINFO_RESPONSE_CODE, http_status);
	} else {
		const char *msg = g_rf_curl.easy_strerror(rc);
		snprintf(err, err_cap, "curl(%d): %s", rc, msg ? msg : "unknown");
		if (resp->overflow) snprintf(err, err_cap, "response exceeded %u bytes", RF_MAX_RESP_BYTES);
		if (resp->header_error) snprintf(err, err_cap, "invalid_or_conflicting_header");
	}
	if (resolve_list) g_rf_curl.slist_free_all(resolve_list);
	g_rf_curl.slist_free_all(hdrs);
	g_rf_curl.easy_cleanup(c);
	return (rc == 0) ? 0 : -1;
}

static int perform_get(const char *url, const rf_config *cfg, const char *if_none_match, const char *if_modified_since,
                       rf_resp *resp, long *http_status, char *err, size_t err_cap) {
	memset(resp, 0, sizeof(*resp));
	hw_buf_init(&resp->body);
	rf_resp_reset_headers(resp);

	char cur_url[RF_MAX_URL_LEN];
	char visited[RF_MAX_REDIRECTS + 1][RF_MAX_URL_LEN];
	int visited_count = 0;
	char host[RF_MAX_HOST_LEN];
	if (strlen(url) >= sizeof(cur_url) || extract_https_host(url, host, sizeof(host)) != 0) {
		snprintf(err, err_cap, "blocked_url_ssrf");
		*http_status = 0;
		return -1;
	}
	snprintf(cur_url, sizeof(cur_url), "%s", url);

	for (int hop = 0; hop <= RF_MAX_REDIRECTS; hop++) {
		for (int v = 0; v < visited_count; v++) {
			if (strcmp(visited[v], cur_url) == 0) {
				snprintf(err, err_cap, "redirect_loop");
				*http_status = 0;
				return -1;
			}
		}
		snprintf(visited[visited_count++], sizeof(visited[0]), "%s", cur_url);

		char resolve_entry[512];
		if (verify_host_public_dns(host, resolve_entry, sizeof(resolve_entry)) != 0) {
			snprintf(err, err_cap, "blocked_private_ip_ssrf");
			*http_status = 0;
			return -1;
		}
		snprintf(resp->final_url, sizeof(resp->final_url), "%s", cur_url);
		resp->redirect_count = hop;
		// Only send conditional cache headers on hop 0 to avoid leaking validators across redirects.
		const char *inm = (hop == 0) ? if_none_match : NULL;
		const char *ims = (hop == 0) ? if_modified_since : NULL;
		int rc = perform_single_get(cur_url, cfg, inm, ims, resolve_entry, resp, http_status, err, err_cap);
		if (rc != 0) return -1;

		long st = *http_status;
		if (st == 200 &&
		    (strstr(cur_url, "assetdelivery.roblox.com/v2/assetId/") != NULL ||
		     strstr(cur_url, "assetdelivery.roblox.com/v2/asset/?") != NULL) &&
		    hop < RF_MAX_REDIRECTS) {
			const uint8_t *bp = hw_buf_head(&resp->body);
			size_t bl = hw_buf_avail(&resp->body);
			size_t bi = 0;
			if (bl >= 3 && bp[0] == 0xef && bp[1] == 0xbb && bp[2] == 0xbf) bi = 3;
			while (bi < bl && isspace(bp[bi])) bi++;
			if (bi < bl && bp[bi] == '{') {
				char cdn_url[RF_MAX_URL_LEN];
				if (extract_json_location(bp + bi, bl - bi, cdn_url, sizeof(cdn_url)) == 0) {
					snprintf(cur_url, sizeof(cur_url), "%s", cdn_url);
					extract_https_host(cur_url, host, sizeof(host));
					continue;
				}
			}
		}
		if (st != 301 && st != 302 && st != 303 && st != 307 && st != 308) {
			// Detect truncated identity responses where Content-Length mismatches actual body size.
			// Per RFC 9112 section 6.3, Transfer-Encoding: chunked overrides Content-Length.
			int is_identity = (!resp->content_encoding[0] || strcasecmp(resp->content_encoding, "identity") == 0);
			if (st == 200 && !resp->chunked && resp->content_length >= 0 && is_identity &&
			    hw_buf_avail(&resp->body) != (size_t)resp->content_length) {
				snprintf(err, err_cap, "truncated_body (%zu/%lld)", hw_buf_avail(&resp->body),
				         (long long)resp->content_length);
				return -1;
			}
			return 0;
		}

		if (hop == RF_MAX_REDIRECTS) {
			snprintf(err, err_cap, "too_many_redirects");
			return -1;
		}
		if (!resp->location[0]) {
			snprintf(err, err_cap, "redirect_missing_location");
			return -1;
		}
		char next_url[RF_MAX_URL_LEN];
		if (resolve_redirect_url(cur_url, resp->location, next_url, sizeof(next_url)) != 0 ||
		    extract_https_host(next_url, host, sizeof(host)) != 0) {
			snprintf(err, err_cap, "blocked_redirect_ssrf");
			return -1;
		}
		snprintf(cur_url, sizeof(cur_url), "%s", next_url);
	}
	return -1;
}

static uint64_t compute_backoff_ms(int delay_ms, int attempt, long retry_after_s) {
	if (retry_after_s > 0) {
		uint64_t ra_ms = ((uint64_t)retry_after_s > (UINT64_MAX / 1000ULL))
		                     ? RF_MAX_RETRY_WAIT_MS
		                     : (uint64_t)retry_after_s * 1000ULL;
		return (ra_ms > RF_MAX_RETRY_WAIT_MS) ? RF_MAX_RETRY_WAIT_MS : ra_ms;
	}
	uint64_t base = (uint64_t)(delay_ms > 1000 ? delay_ms : 1000);
	uint64_t shift = (attempt >= 0 && attempt < 6) ? (uint64_t)attempt : 5ULL;
	uint64_t ms = base << shift;
	// Add 0..25% jitter derived from monotonic clock to avoid synchronized retry bursts.
	uint64_t jitter = (ms / 4ULL) > 0 ? (now_mono_ms() % (ms / 4ULL)) : 0;
	ms += jitter;
	return (ms > RF_MAX_RETRY_WAIT_MS) ? RF_MAX_RETRY_WAIT_MS : ms;
}

static int run_harvest(const rf_config *cfg) {
	if (!rf_curl_ready()) {
		fprintf(stderr, "roblox-fetch: libcurl could not be loaded via dlopen\n");
		return 1;
	}
	rf_manifest_item *items = NULL;
	size_t item_count = 0;
	if (load_manifest(cfg->manifest_path, &items, &item_count) != 0) return 1;

	char raw_dir[PATH_MAX];
	char manifest_out[PATH_MAX];
	char state_buf[PATH_MAX];
	int rdn = snprintf(raw_dir, sizeof(raw_dir), "%s/raw", cfg->out_dir);
	int mon = snprintf(manifest_out, sizeof(manifest_out), "%s/manifest.json", cfg->out_dir);
	if (rdn < 0 || (size_t)rdn >= sizeof(raw_dir) || mon < 0 || (size_t)mon >= sizeof(manifest_out)) {
		fprintf(stderr, "roblox-fetch: output path too long: '%s'\n", cfg->out_dir);
		free(items);
		return 1;
	}
	const char *state_path = cfg->state_path;
	if (!state_path) {
		int sbn = snprintf(state_buf, sizeof(state_buf), "%s/state.tsv", cfg->out_dir);
		if (sbn < 0 || (size_t)sbn >= sizeof(state_buf)) {
			fprintf(stderr, "roblox-fetch: state path too long\n");
			free(items);
			return 1;
		}
		state_path = state_buf;
	}
	if (mkdir_p(raw_dir) != 0) {
		fprintf(stderr, "roblox-fetch: failed to create output directory '%s': %s\n", raw_dir, strerror(errno));
		free(items);
		return 1;
	}
	if (cfg->state_path) {
		const char *slash = strrchr(cfg->state_path, '/');
		if (slash && slash > cfg->state_path) {
			char state_dir[PATH_MAX];
			size_t dlen = (size_t)(slash - cfg->state_path);
			if (dlen >= sizeof(state_dir) ||
			    (memcpy(state_dir, cfg->state_path, dlen), state_dir[dlen] = '\0', mkdir_p(state_dir) != 0)) {
				fprintf(stderr, "roblox-fetch: failed to create state directory for '%s': %s\n", cfg->state_path,
				        strerror(errno));
				free(items);
				return 1;
			}
		}
	}
	struct stat state_st;
	if (lstat(state_path, &state_st) == 0 && !S_ISREG(state_st.st_mode)) {
		fprintf(stderr, "roblox-fetch: state path '%s' is not a regular file\n", state_path);
		free(items);
		return 1;
	}
	struct stat man_st;
	if (lstat(manifest_out, &man_st) == 0 && !S_ISREG(man_st.st_mode)) {
		fprintf(stderr, "roblox-fetch: manifest output path '%s' is not a regular file\n", manifest_out);
		free(items);
		return 1;
	}
	struct stat raw_st;
	if (lstat(raw_dir, &raw_st) != 0 || !S_ISDIR(raw_st.st_mode)) {
		fprintf(stderr, "roblox-fetch: output directory '%s' is not a real directory\n", raw_dir);
		free(items);
		return 1;
	}

	rf_state_entry *states = (rf_state_entry *)calloc(RF_MAX_ENTRIES, sizeof(*states));
	rf_host_clock *clocks = (rf_host_clock *)calloc(RF_MAX_HOST_CLOCKS, sizeof(*clocks));
	if (!states || !clocks) {
		free(items);
		free(states);
		free(clocks);
		return 1;
	}
	size_t state_count = 0;
	size_t clock_count = 0;
	(void)load_state(state_path, states, &state_count);

	uint64_t run_start_ms = now_mono_ms();
	uint64_t last_global_done_ms = 0;
	size_t n_ok = 0, n_skipped = 0, n_auth = 0, n_failed = 0;
	uint64_t total_bytes = 0;

	for (size_t i = 0; i < item_count; i++) {
		const rf_manifest_item *it = &items[i];
		char raw_path[PATH_MAX];
		int rpn = snprintf(raw_path, sizeof(raw_path), "%s/%s.json", raw_dir, it->name);
		if (rpn < 0 || (size_t)rpn >= sizeof(raw_path)) {
			fprintf(stderr, "roblox-fetch: path too long for '%s'\n", it->name);
			n_failed++;
			continue;
		}

		rf_state_entry *prev = find_state(states, state_count, it->name);
		int has_valid_cache = (prev && prev->status >= 200 && prev->status < 300 && strcmp(prev->url, it->url) == 0 &&
		                       file_matches_cache(raw_path, prev->bytes, prev->sha256));
		if (has_valid_cache && !cfg->revalidate) {
			n_skipped++;
			total_bytes += prev->bytes;
			printf("name=%s status=%ld bytes=%zu ms=0 skipped=resume\n", it->name, prev->status, prev->bytes);
			fflush(stdout);
			continue;
		}
		if (has_valid_cache && cfg->revalidate && prev->max_age_s > 0) {
			time_t fetched_t = 0;
			time_t now_t = time(NULL);
			if (parse_iso8601_utc(prev->fetched_at, &fetched_t) == 0 && now_t >= fetched_t &&
			    (now_t - fetched_t) < (time_t)prev->max_age_s) {
				n_skipped++;
				total_bytes += prev->bytes;
				printf("name=%s status=%ld bytes=%zu ms=0 skipped=fresh\n", it->name, prev->status, prev->bytes);
				fflush(stdout);
				continue;
			}
		}
		const char *inm = (has_valid_cache && cfg->revalidate && prev->etag[0]) ? prev->etag : NULL;
		const char *ims = (has_valid_cache && cfg->revalidate && prev->last_modified[0]) ? prev->last_modified : NULL;

		uint64_t entry_start_ms = now_mono_ms();
		long status = 0;
		int succeeded = 0;
		int not_modified = 0;
		int auth_skipped = 0;
		char err[128] = {0};
		rf_resp resp;
		memset(&resp, 0, sizeof(resp));
		hw_buf_init(&resp.body);

		for (int attempt = 0; attempt <= cfg->max_retries; attempt++) {
			char attempt_url[RF_MAX_URL_LEN];
			char attempt_host[RF_MAX_HOST_LEN];
			const char *req_url = it->url;
			const char *req_host = it->host;
			if (attempt > 0 && build_cdn_fallback_url(it->url, attempt, attempt_url, sizeof(attempt_url)) == 0 &&
			    extract_https_host(attempt_url, attempt_host, sizeof(attempt_host)) == 0) {
				req_url = attempt_url;
				req_host = attempt_host;
			}

			uint64_t now = now_mono_ms();
			uint64_t wait_ms = 0;
			if (last_global_done_ms > 0) {
				uint64_t elapsed = now - last_global_done_ms;
				if (elapsed < (uint64_t)cfg->delay_ms) wait_ms = (uint64_t)cfg->delay_ms - elapsed;
			}
			uint64_t host_last = get_host_last_done(clocks, &clock_count, req_host);
			if (host_last > 0) {
				uint64_t elapsed = now - host_last;
				if (elapsed < (uint64_t)cfg->delay_ms) {
					uint64_t hw = (uint64_t)cfg->delay_ms - elapsed;
					if (hw > wait_ms) wait_ms = hw;
				}
			}
			sleep_ms(wait_ms);

			hw_buf_free(&resp.body);
			int curl_rc = perform_get(req_url, cfg, inm, ims, &resp, &status, err, sizeof(err));
			uint64_t done_ms = now_mono_ms();
			last_global_done_ms = done_ms;
			set_host_last_done(clocks, clock_count, req_host, done_ms);

			if (curl_rc == 0 && status == 304 && has_valid_cache) {
				not_modified = 1;
				break;
			}
			if (curl_rc == 0 && status >= 200 && status < 300) {
				if (status == 200 && hw_buf_avail(&resp.body) == 0) {
					snprintf(err, sizeof(err), "empty_response");
					if (attempt >= cfg->max_retries) break;
					uint64_t backoff_ms = compute_backoff_ms(cfg->delay_ms, attempt, -1);
					sleep_ms(backoff_ms);
					continue;
				}
				if (looks_like_html_block(&resp)) {
					snprintf(err, sizeof(err), "html_block_page (content-type: %.80s)",
					         resp.content_type[0] ? resp.content_type : "unknown");
					break;
				}
				char chk_ct[128], chk_kind[32];
				sniff_content_type(hw_buf_head(&resp.body), hw_buf_avail(&resp.body), resp.content_type, chk_ct,
				                   sizeof(chk_ct), chk_kind, sizeof(chk_kind));
				if (strcmp(chk_kind, "json") == 0 &&
				    !is_valid_json_structure(hw_buf_head(&resp.body), hw_buf_avail(&resp.body))) {
					snprintf(err, sizeof(err), "truncated_json");
					if (attempt >= cfg->max_retries) break;
					uint64_t backoff_ms = compute_backoff_ms(cfg->delay_ms, attempt, -1);
					sleep_ms(backoff_ms);
					continue;
				}
				succeeded = 1;
				break;
			}
			if (curl_rc == 0 && (status == 401 || status == 403)) {
				snprintf(err, sizeof(err), "auth_or_forbidden");
				auth_skipped = 1;
				break;
			}
			if (curl_rc != 0 && (strcmp(err, "blocked_url_ssrf") == 0 || strcmp(err, "blocked_redirect_ssrf") == 0 ||
			                     strcmp(err, "blocked_private_ip_ssrf") == 0)) {
				break;
			}
			int retryable = (curl_rc != 0) || status == 408 || status == 429 || (status >= 500 && status <= 599);
			if (!retryable || attempt >= cfg->max_retries) {
				if (!err[0] && status == 429) {
					if (resp.retry_after_s >= 0) {
						snprintf(err, sizeof(err), "rate_limited retry_after=%lds", resp.retry_after_s);
					} else {
						snprintf(err, sizeof(err), "rate_limited");
					}
				} else if (!err[0] && status >= 500) {
					snprintf(err, sizeof(err), "server_error");
				} else if (!err[0]) {
					snprintf(err, sizeof(err), "http_%ld", status);
				}
				break;
			}
			if ((status == 429 || status == 503) && resp.retry_after_s > 60) {
				snprintf(err, sizeof(err), "retry_after=%lds (>60s cap)", resp.retry_after_s);
				break;
			}
			uint64_t backoff_ms = compute_backoff_ms(cfg->delay_ms, attempt, resp.retry_after_s);
			sleep_ms(backoff_ms);
		}

		uint64_t elapsed_ms = now_mono_ms() - entry_start_ms;
		rf_state_entry st;
		memset(&st, 0, sizeof(st));
		st.max_age_s = -1;
		snprintf(st.name, sizeof(st.name), "%s", it->name);
		snprintf(st.url, sizeof(st.url), "%s", it->url);
		st.status = status;
		iso8601_now(st.fetched_at, sizeof(st.fetched_at));

		if (not_modified && prev) {
			st = *prev;
			iso8601_now(st.fetched_at, sizeof(st.fetched_at));
			long eff_ma = rf_resp_effective_max_age(&resp);
			if (eff_ma >= 0) st.max_age_s = eff_ma;
			if (resp.cache_no_store) {
				st.max_age_s = 0;
				st.etag[0] = '\0';
				st.last_modified[0] = '\0';
			} else {
				if (resp.etag[0]) {
					snprintf(st.etag, sizeof(st.etag), "%s", resp.etag);
					sanitize_tsv_field(st.etag);
				}
				if (resp.last_modified[0]) {
					snprintf(st.last_modified, sizeof(st.last_modified), "%s", resp.last_modified);
					sanitize_tsv_field(st.last_modified);
				}
			}
			total_bytes += st.bytes;
			n_skipped++;
			printf("name=%s status=304 bytes=%zu ms=%llu skipped=not_modified\n", it->name, st.bytes,
			       (unsigned long long)elapsed_ms);
		} else if (succeeded) {
			const uint8_t *body = hw_buf_head(&resp.body);
			size_t blen = hw_buf_avail(&resp.body);
			const char *sniff_hdr = resp.content_type;
			if ((!sniff_hdr[0] || strcasecmp(sniff_hdr, "application/octet-stream") == 0) &&
			    header_has_token(resp.content_encoding, "br")) {
				sniff_hdr = "br";
			}
			sniff_content_type(body, blen, sniff_hdr, st.content_type, sizeof(st.content_type), st.kind,
			                   sizeof(st.kind));
			snprintf(st.final_url, sizeof(st.final_url), "%s", resp.final_url);
			if (resp.cache_no_store) {
				st.max_age_s = 0;
			} else {
				st.max_age_s = rf_resp_effective_max_age(&resp);
				snprintf(st.etag, sizeof(st.etag), "%s", resp.etag);
				snprintf(st.last_modified, sizeof(st.last_modified), "%s", resp.last_modified);
			}
			sanitize_tsv_field(st.final_url);
			sanitize_tsv_field(st.content_type);
			sanitize_tsv_field(st.kind);
			sanitize_tsv_field(st.etag);
			sanitize_tsv_field(st.last_modified);
			if (write_file_atomic(raw_path, body, blen) != 0) {
				snprintf(st.error, sizeof(st.error), "write_failed: %s", strerror(errno));
				sanitize_tsv_field(st.error);
				n_failed++;
				printf("name=%s status=%ld bytes=0 ms=%llu error=%s\n", it->name, status,
				       (unsigned long long)elapsed_ms, st.error);
			} else {
				st.bytes = blen;
				sha256_hex(body, blen, st.sha256);
				total_bytes += blen;
				n_ok++;
				printf("name=%s status=%ld bytes=%zu kind=%s ms=%llu ok\n", it->name, status, blen, st.kind,
				       (unsigned long long)elapsed_ms);
			}
		} else {
			snprintf(st.error, sizeof(st.error), "%s", err[0] ? err : "failed");
			sanitize_tsv_field(st.error);
			if (auth_skipped) {
				n_auth++;
				printf("name=%s status=%ld bytes=%zu ms=%llu skip=%s\n", it->name, status, hw_buf_avail(&resp.body),
				       (unsigned long long)elapsed_ms, st.error);
			} else {
				n_failed++;
				printf("name=%s status=%ld bytes=%zu ms=%llu error=%s\n", it->name, status, hw_buf_avail(&resp.body),
				       (unsigned long long)elapsed_ms, st.error);
			}
		}
		fflush(stdout);
		hw_buf_free(&resp.body);

		upsert_state(states, &state_count, &st);
		if (save_state(state_path, states, state_count) != 0) {
			fprintf(stderr, "roblox-fetch: warning: failed to save state '%s': %s\n", state_path, strerror(errno));
		}
	}

	if (save_manifest_json(manifest_out, states, state_count) != 0) {
		fprintf(stderr, "roblox-fetch: failed to write '%s': %s\n", manifest_out, strerror(errno));
		free(items);
		free(states);
		free(clocks);
		return 1;
	}

	uint64_t total_ms = now_mono_ms() - run_start_ms;
	printf("totals: ok=%zu skipped=%zu auth_skipped=%zu failed=%zu bytes=%llu elapsed_ms=%llu\n", n_ok, n_skipped,
	       n_auth, n_failed, (unsigned long long)total_bytes, (unsigned long long)total_ms);

	free(items);
	free(states);
	free(clocks);
	return 0;
}

static void print_usage(FILE *fp) {
	fprintf(fp,
	        "usage: holywisp roblox-fetch --manifest <path> [options]\n"
	        "\n"
	        "options:\n"
	        "  --manifest <path>     plain-text manifest (name<TAB>url per line)\n"
	        "  --out <dir>           output directory (default: %s)\n"
	        "  --state <path>        resume state file (default: <out>/state.tsv)\n"
	        "  --user-agent <ua>     HTTP User-Agent string\n"
	        "  --delay-ms <ms>       min delay between requests (default/floor: %d ms)\n"
	        "  --max-retries <n>     max retries for 429/5xx/network errors (default: %d)\n"
	        "  --timeout-ms <ms>     per-request timeout in ms (default: %d)\n"
	        "  --revalidate          revalidate cached entries with ETag/Last-Modified\n"
	        "  -h, --help            show this help\n",
	        RF_DEFAULT_OUT_DIR, RF_MIN_DELAY_MS, RF_DEFAULT_MAX_RETRIES, RF_DEFAULT_TIMEOUT_MS);
}

static int parse_int_arg(const char *s, int *out) {
	if (!s || !s[0]) return -1;
	errno = 0;
	char *end = NULL;
	long v = strtol(s, &end, 10);
	if (errno != 0 || end == s || *end != '\0' || v < INT_MIN || v > INT_MAX) return -1;
	*out = (int)v;
	return 0;
}

int hw_rbx_fetch_dispatch(int argc, char **argv) {
	if (argc < 2 || strcmp(argv[1], "roblox-fetch") != 0) return -1;

	rf_config cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.out_dir = RF_DEFAULT_OUT_DIR;
	cfg.user_agent = RF_DEFAULT_UA;
	cfg.delay_ms = RF_DEFAULT_DELAY_MS;
	cfg.max_retries = RF_DEFAULT_MAX_RETRIES;
	cfg.timeout_ms = RF_DEFAULT_TIMEOUT_MS;

	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			print_usage(stdout);
			return 0;
		} else if (strcmp(argv[i], "--manifest") == 0 && i + 1 < argc) {
			cfg.manifest_path = argv[++i];
		} else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
			cfg.out_dir = argv[++i];
		} else if (strcmp(argv[i], "--state") == 0 && i + 1 < argc) {
			cfg.state_path = argv[++i];
		} else if (strcmp(argv[i], "--user-agent") == 0 && i + 1 < argc) {
			cfg.user_agent = argv[++i];
		} else if (strcmp(argv[i], "--delay-ms") == 0) {
			if (i + 1 >= argc || parse_int_arg(argv[++i], &cfg.delay_ms) != 0) {
				fprintf(stderr, "roblox-fetch: invalid or missing --delay-ms value\n");
				return 2;
			}
		} else if (strcmp(argv[i], "--max-retries") == 0) {
			if (i + 1 >= argc || parse_int_arg(argv[++i], &cfg.max_retries) != 0) {
				fprintf(stderr, "roblox-fetch: invalid or missing --max-retries value\n");
				return 2;
			}
		} else if (strcmp(argv[i], "--timeout-ms") == 0) {
			if (i + 1 >= argc || parse_int_arg(argv[++i], &cfg.timeout_ms) != 0) {
				fprintf(stderr, "roblox-fetch: invalid or missing --timeout-ms value\n");
				return 2;
			}
		} else if (strcmp(argv[i], "--revalidate") == 0) {
			cfg.revalidate = 1;
		} else {
			fprintf(stderr, "roblox-fetch: unknown or incomplete option '%s'\n", argv[i]);
			print_usage(stderr);
			return 2;
		}
	}
	if (!cfg.manifest_path || !cfg.manifest_path[0]) {
		fprintf(stderr, "roblox-fetch: --manifest is required\n");
		print_usage(stderr);
		return 2;
	}
	if (!cfg.out_dir || !cfg.out_dir[0]) {
		fprintf(stderr, "roblox-fetch: --out must not be empty\n");
		return 2;
	}
	if (cfg.state_path && !cfg.state_path[0]) {
		fprintf(stderr, "roblox-fetch: --state must not be empty\n");
		return 2;
	}
	if (!cfg.user_agent || !cfg.user_agent[0] || has_crlf(cfg.user_agent)) {
		fprintf(stderr, "roblox-fetch: --user-agent must be non-empty and must not contain CR or LF\n");
		return 2;
	}
	if (cfg.delay_ms < RF_MIN_DELAY_MS) cfg.delay_ms = RF_MIN_DELAY_MS;
	if (cfg.delay_ms > 60000) cfg.delay_ms = 60000;
	if (cfg.max_retries < 0) cfg.max_retries = 0;
	if (cfg.max_retries > 8) cfg.max_retries = 8;
	if (cfg.timeout_ms < 1000) cfg.timeout_ms = 1000;
	if (cfg.timeout_ms > 300000) cfg.timeout_ms = 300000;

	return run_harvest(&cfg);
}
