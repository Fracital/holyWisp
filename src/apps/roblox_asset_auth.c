/*
 * src/apps/roblox_asset_auth.c - Authenticated Roblox assetdelivery session and fetcher.
 *
 * Uses runtime dlopen(libcurl) via hw_sys_dlopen() (matching src/apps/roblox_fetch.c and
 * src/server/thttp.c) so holyWisp retains zero compile-time or link-time third-party dependency.
 */
#include "roblox_asset_auth.h"

#include "holywisp/buf.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#define RAA_TAG                "roblox_asset_auth"
#define RAA_COOKIE_MAX         8000U
#define RAA_COOKIE_HDR_MAX     (RAA_COOKIE_MAX + 32U)
#define RAA_FILE_MAX           (64U * 1024U)
#define RAA_MAX_RESP_BYTES     (64U * 1024U * 1024U)
#define RAA_MAX_REDIRS         5L
#define RAA_CONNECT_TIMEOUT_MS 10000L
#define RAA_TIMEOUT_MS         30000L
#define RAA_USER_AGENT         "Roblox/WinInet"
#define RAA_HASH_MAX           128U
#define RAA_URL_MAX            4096U
#define RAA_HOST_MAX           256U
#define RAA_THUMB_SIZE_MAX     4096
#define RAA_THUMB_429_RETRIES  2
#define RAA_THUMB_429_BASE_MS  1000U
#define RAA_THUMB_429_MAX_MS   15000U
#define RAA_FAILURES_CAP       512U

// ---- Runtime dlopen(libcurl) ABI (matches src/apps/roblox_fetch.c) ---------------------------

typedef void raa_curl;
typedef struct raa_curl_slist raa_curl_slist;

enum {
	RAA_CURLOPT_WRITEDATA = 10001,
	RAA_CURLOPT_URL = 10002,
	RAA_CURLOPT_USERAGENT = 10018,
	RAA_CURLOPT_HTTPHEADER = 10023,
	RAA_CURLOPT_HEADERDATA = 10029,
	RAA_CURLOPT_ACCEPT_ENCODING = 10102,
	RAA_CURLOPT_FOLLOWLOCATION = 52,
	RAA_CURLOPT_SSL_VERIFYPEER = 64,
	RAA_CURLOPT_SSL_VERIFYHOST = 81,
	RAA_CURLOPT_NOSIGNAL = 99,
	RAA_CURLOPT_TIMEOUT_MS = 155,
	RAA_CURLOPT_CONNECTTIMEOUT_MS = 156,
	RAA_CURLOPT_WRITEFUNCTION = 20011,
	RAA_CURLOPT_HEADERFUNCTION = 20079,
	RAA_CURLINFO_RESPONSE_CODE = 0x200002,
	RAA_CURLE_OPERATION_TIMEDOUT = 28
};

typedef struct raa_curl_api {
	void *handle;
	int loaded; // 1 = ready, -1 = unavailable
	int (*global_init)(long flags);
	raa_curl *(*easy_init)(void);
	void (*easy_cleanup)(raa_curl *c);
	int (*easy_setopt)(raa_curl *c, int opt, ...);
	int (*easy_perform)(raa_curl *c);
	int (*easy_getinfo)(raa_curl *c, int info, ...);
	const char *(*easy_strerror)(int code);
	raa_curl_slist *(*slist_append)(raa_curl_slist *list, const char *str);
	void (*slist_free_all)(raa_curl_slist *list);
} raa_curl_api;

static raa_curl_api g_raa_curl;
static pthread_once_t g_raa_curl_once = PTHREAD_ONCE_INIT;

static void curl_load_once(void) {
	static const char *const names[] = {"libcurl.so.4", "libcurl.so", "libcurl.4.dylib", "libcurl.dylib"};
	void *h = NULL;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !h; i++) {
		h = hw_sys_dlopen(names[i]);
	}
	if (!h) {
		g_raa_curl.loaded = -1;
		return;
	}
	_Static_assert(sizeof(void *) == sizeof(void (*)(void)), "POSIX dlsym pointer size");
#define LOAD_SYM(field, sym)                                      \
	do {                                                          \
		void *p_ = hw_sys_dlsym(h, #sym);                         \
		if (!p_) {                                                \
			hw_sys_dlclose(h);                                    \
			g_raa_curl.loaded = -1;                               \
			return;                                               \
		}                                                         \
		memcpy(&g_raa_curl.field, &p_, sizeof(g_raa_curl.field)); \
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
	if (g_raa_curl.global_init(3L) != 0) {
		hw_sys_dlclose(h);
		g_raa_curl.loaded = -1;
		return;
	}
	g_raa_curl.handle = h;
	g_raa_curl.loaded = 1;
}

static int curl_ready(void) {
	pthread_once(&g_raa_curl_once, curl_load_once);
	return g_raa_curl.loaded == 1;
}

// ---- Session state and failing-ID tracking (mutex-protected) ---------------------------------

static pthread_mutex_t g_session_mu = PTHREAD_MUTEX_INITIALIZER;
static char *g_session_cookie;
static size_t g_session_len;

static pthread_mutex_t g_fail_mu = PTHREAD_MUTEX_INITIALIZER;
static hw_roblox_asset_failure g_failures[RAA_FAILURES_CAP];
static size_t g_failures_count;

static void secure_zero(void *ptr, size_t len) {
	if (!ptr || len == 0) return;
	volatile unsigned char *p = (volatile unsigned char *)ptr;
	for (size_t i = 0; i < len; i++) p[i] = 0;
}

static void failure_record(uint64_t asset_id, long http_status, int err_no) {
	if (asset_id == 0) return;
	pthread_mutex_lock(&g_fail_mu);
	for (size_t i = 0; i < g_failures_count; i++) {
		if (g_failures[i].asset_id == asset_id) {
			g_failures[i].http_status = http_status;
			g_failures[i].err_no = err_no;
			pthread_mutex_unlock(&g_fail_mu);
			return;
		}
	}
	if (g_failures_count < RAA_FAILURES_CAP) {
		g_failures[g_failures_count].asset_id = asset_id;
		g_failures[g_failures_count].http_status = http_status;
		g_failures[g_failures_count].err_no = err_no;
		g_failures_count++;
	} else {
		// Evict oldest entry so long-running servers retain recent failing IDs.
		memmove(&g_failures[0], &g_failures[1], (RAA_FAILURES_CAP - 1U) * sizeof(g_failures[0]));
		g_failures[RAA_FAILURES_CAP - 1U].asset_id = asset_id;
		g_failures[RAA_FAILURES_CAP - 1U].http_status = http_status;
		g_failures[RAA_FAILURES_CAP - 1U].err_no = err_no;
	}
	pthread_mutex_unlock(&g_fail_mu);
}

static void failure_remove(uint64_t asset_id) {
	if (asset_id == 0) return;
	pthread_mutex_lock(&g_fail_mu);
	for (size_t i = 0; i < g_failures_count; i++) {
		if (g_failures[i].asset_id == asset_id) {
			g_failures[i] = g_failures[g_failures_count - 1];
			g_failures_count--;
			break;
		}
	}
	pthread_mutex_unlock(&g_fail_mu);
}

size_t hw_roblox_asset_failures_get(hw_roblox_asset_failure *out, size_t max_out) {
	pthread_mutex_lock(&g_fail_mu);
	size_t total = g_failures_count;
	if (!out || max_out == 0) {
		pthread_mutex_unlock(&g_fail_mu);
		return total;
	}
	size_t n = total < max_out ? total : max_out;
	if (n > 0) memcpy(out, g_failures, n * sizeof(*out));
	pthread_mutex_unlock(&g_fail_mu);
	return n;
}

int hw_roblox_asset_is_failed(uint64_t asset_id) {
	if (asset_id == 0) return 0;
	pthread_mutex_lock(&g_fail_mu);
	int found = 0;
	for (size_t i = 0; i < g_failures_count; i++) {
		if (g_failures[i].asset_id == asset_id) {
			found = 1;
			break;
		}
	}
	pthread_mutex_unlock(&g_fail_mu);
	return found;
}

void hw_roblox_asset_failures_clear(void) {
	pthread_mutex_lock(&g_fail_mu);
	g_failures_count = 0;
	pthread_mutex_unlock(&g_fail_mu);
}

static int validate_cookie_value(const char *val, size_t len) {
	if (!val || len == 0 || len > RAA_COOKIE_MAX) return -1;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)val[i];
		// RFC 6265 cookie-octet: reject CTLs, whitespace, non-ASCII, and ';', '"', ',', '\\'.
		if (c <= 0x20U || c >= 0x7fU || c == ';' || c == '"' || c == ',' || c == '\\') return -1;
	}
	return 0;
}

static int session_store(const char *val, size_t len) {
	if (validate_cookie_value(val, len) != 0) {
		errno = EINVAL;
		return -1;
	}
	char *copy = (char *)malloc(len + 1);
	if (!copy) {
		errno = ENOMEM;
		return -1;
	}
	memcpy(copy, val, len);
	copy[len] = '\0';

	pthread_mutex_lock(&g_session_mu);
	if (g_session_cookie) {
		secure_zero(g_session_cookie, g_session_len);
		free(g_session_cookie);
	}
	g_session_cookie = copy;
	g_session_len = len;
	pthread_mutex_unlock(&g_session_mu);
	return 0;
}

// Trim leading/trailing ASCII whitespace and optional matching surrounding quotes.
static void trim_value(const char **start, size_t *len) {
	const char *s = *start;
	size_t n = *len;
	while (n > 0 && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) {
		s++;
		n--;
	}
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) {
		n--;
	}
	if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') || (s[0] == '\'' && s[n - 1] == '\''))) {
		s++;
		n -= 2;
	}
	*start = s;
	*len = n;
}

// Parse a single config line for "ROBLOSECURITY=<val>" or ".ROBLOSECURITY=<val>".
// Returns 1 if matched and extracted, 0 if line did not match, -1 if matched with invalid value.
static int parse_session_line(const char *line, size_t line_len, const char **out_val, size_t *out_len) {
	const char *s = line;
	size_t n = line_len;
	while (n > 0 && (*s == ' ' || *s == '\t')) {
		s++;
		n--;
	}
	if (n == 0 || *s == '#') return 0;

	// Allow optional shell `export ` prefix.
	if (n > 7 && strncmp(s, "export", 6) == 0 && (s[6] == ' ' || s[6] == '\t')) {
		s += 6;
		n -= 6;
		while (n > 0 && (*s == ' ' || *s == '\t')) {
			s++;
			n--;
		}
	}

	// Allow optional `Cookie:` prefix (case-insensitive) when pasted from HTTP headers.
	if (n > 7 && strncasecmp(s, "Cookie:", 7) == 0) {
		s += 7;
		n -= 7;
		while (n > 0 && (*s == ' ' || *s == '\t')) {
			s++;
			n--;
		}
	}

	// Match "ROBLOSECURITY" or legacy ".ROBLOSECURITY".
	if (n > 0 && *s == '.') {
		s++;
		n--;
	}
	static const char key[] = "ROBLOSECURITY";
	const size_t key_len = sizeof(key) - 1;
	if (n <= key_len || strncmp(s, key, key_len) != 0) return 0;
	s += key_len;
	n -= key_len;

	while (n > 0 && (*s == ' ' || *s == '\t')) {
		s++;
		n--;
	}
	if (n == 0 || *s != '=') return 0;
	s++;
	n--;

	trim_value(&s, &n);
	if (validate_cookie_value(s, n) != 0) return -1;
	*out_val = s;
	*out_len = n;
	return 1;
}

// Check that `path` is a regular file and not world-accessible (mode & 0007 == 0), then read and
// parse the ROBLOSECURITY cookie from it.
// Returns 0 on success, 1 if the file does not exist (ENOENT), -1 on permission/read/parse error.
static int load_from_file(const char *path) {
	if (!path || !path[0]) {
		errno = EINVAL;
		return -1;
	}
	// Open directly with O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK to eliminate stat/open TOCTOU,
	// prevent blocking on FIFOs, and avoid leaking the secret FD across exec.
	int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) {
		if (errno == ENOENT) return 1;
		int saved = errno;
		if (saved == ELOOP) {
			HW_ERROR(RAA_TAG, "refusing symlink session file '%s'", path);
		} else {
			HW_ERROR(RAA_TAG, "failed to open session file '%s': %s", path, strerror(saved));
		}
		errno = saved;
		return -1;
	}

	struct stat fst;
	if (fstat(fd, &fst) != 0) {
		int saved = errno;
		close(fd);
		HW_ERROR(RAA_TAG, "failed to fstat session file '%s': %s", path, strerror(saved));
		errno = saved;
		return -1;
	}
	if (!S_ISREG(fst.st_mode)) {
		close(fd);
		HW_ERROR(RAA_TAG, "refusing non-regular session file '%s'", path);
		errno = EINVAL;
		return -1;
	}
	// Static-file guard: refuse world-readable or world-accessible session files.
	if ((fst.st_mode & (S_IROTH | S_IWOTH | S_IXOTH)) != 0) {
		close(fd);
		HW_ERROR(RAA_TAG, "refusing world-readable/accessible session file '%s' (mode %04o; expected 0600)", path,
		         (unsigned int)(fst.st_mode & 07777));
		errno = EACCES;
		return -1;
	}
	// Now that S_ISREG is verified, clear O_NONBLOCK so regular-file reads on NFS/FUSE never EAGAIN.
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0 && (fl & O_NONBLOCK) != 0) (void)fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
	if (fst.st_size < 0 || (uint64_t)fst.st_size > RAA_FILE_MAX) {
		close(fd);
		HW_ERROR(RAA_TAG, "session file '%s' exceeds maximum size (%u bytes)", path, RAA_FILE_MAX);
		errno = EFBIG;
		return -1;
	}

	size_t file_cap = (size_t)fst.st_size;
	char *buf = (char *)malloc(file_cap + 1);
	if (!buf) {
		close(fd);
		errno = ENOMEM;
		return -1;
	}

	size_t total = 0;
	while (total < file_cap) {
		ssize_t r = read(fd, buf + total, file_cap - total);
		if (r < 0) {
			if (errno == EINTR) continue;
			int saved = errno;
			secure_zero(buf, total);
			free(buf);
			close(fd);
			HW_ERROR(RAA_TAG, "failed to read session file '%s': %s", path, strerror(saved));
			errno = saved;
			return -1;
		}
		if (r == 0) break;
		total += (size_t)r;
	}
	close(fd);
	buf[total] = '\0';

	int found = 0;
	int ret = -1;
	size_t pos = 0;
	// Strip optional leading UTF-8 BOM.
	if (total >= 3 && (unsigned char)buf[0] == 0xEFU && (unsigned char)buf[1] == 0xBBU &&
	    (unsigned char)buf[2] == 0xBFU) {
		pos = 3;
	}
	while (pos < total) {
		size_t end = pos;
		while (end < total && buf[end] != '\n') end++;
		size_t line_len = end - pos;
		if (line_len > 0 && buf[pos + line_len - 1] == '\r') line_len--;

		const char *val = NULL;
		size_t val_len = 0;
		int pr = parse_session_line(buf + pos, line_len, &val, &val_len);
		if (pr == 1) {
			ret = session_store(val, val_len);
			found = 1;
			break;
		}
		if (pr < 0) {
			HW_ERROR(RAA_TAG, "invalid ROBLOSECURITY value in session file '%s'", path);
			errno = EINVAL;
			found = -1;
			break;
		}
		pos = (end < total) ? end + 1 : total;
	}

	secure_zero(buf, total);
	free(buf);

	if (found == 1 && ret == 0) {
		HW_INFO(RAA_TAG, "loaded Roblox session cookie from '%s'", path);
		return 0;
	}
	if (found == 0) {
		HW_ERROR(RAA_TAG, "no ROBLOSECURITY entry found in session file '%s'", path);
		errno = ENOENT;
	}
	return -1;
}

int hw_roblox_asset_session_load(const char *path) {
	// 1. Environment variable ROBLOX_SESSION_COOKIE (highest precedence).
	const char *env = getenv(HW_ROBLOX_SESSION_ENV);
	if (env && env[0] != '\0') {
		const char *val = env;
		size_t val_len = strlen(env);
		if (val_len >= 3 && (unsigned char)val[0] == 0xEFU && (unsigned char)val[1] == 0xBBU &&
		    (unsigned char)val[2] == 0xBFU) {
			val += 3;
			val_len -= 3;
		}
		const char *parsed = NULL;
		size_t parsed_len = 0;
		int pr = parse_session_line(val, val_len, &parsed, &parsed_len);
		if (pr == 1) {
			val = parsed;
			val_len = parsed_len;
		} else if (pr < 0) {
			HW_ERROR(RAA_TAG, "invalid cookie value in environment variable %s", HW_ROBLOX_SESSION_ENV);
			errno = EINVAL;
			return -1;
		} else {
			trim_value(&val, &val_len);
		}
		if (session_store(val, val_len) != 0) {
			int saved = errno;
			HW_ERROR(RAA_TAG, "invalid cookie value in environment variable %s", HW_ROBLOX_SESSION_ENV);
			errno = saved;
			return -1;
		}
		HW_INFO(RAA_TAG, "loaded Roblox session cookie from environment variable %s", HW_ROBLOX_SESSION_ENV);
		return 0;
	}

	// 2. Default system session file /etc/holywisp/roblox-session.conf (mode 0600).
	int rc = load_from_file(HW_ROBLOX_SESSION_CONF);
	if (rc == 0) return 0;
	if (rc < 0) return -1;

	// 3. Explicit caller-supplied path.
	if (path && path[0] != '\0') {
		rc = load_from_file(path);
		if (rc == 0) return 0;
		if (rc == 1) {
			HW_ERROR(RAA_TAG, "session file '%s' does not exist", path);
			errno = ENOENT;
		}
		return -1;
	}

	HW_ERROR(RAA_TAG, "no Roblox session cookie found in %s or %s", HW_ROBLOX_SESSION_ENV, HW_ROBLOX_SESSION_CONF);
	errno = ENOENT;
	return -1;
}

static int format_cookie_header(char *out, size_t outsz, int with_dot) {
	if (!out || outsz == 0) {
		errno = EINVAL;
		return -1;
	}
	out[0] = '\0';

	pthread_mutex_lock(&g_session_mu);
	if (!g_session_cookie || g_session_len == 0) {
		pthread_mutex_unlock(&g_session_mu);
		errno = ENOENT;
		return -1;
	}
	const char *prefix = with_dot ? "Cookie: .ROBLOSECURITY=" : "Cookie: ROBLOSECURITY=";
	const size_t prefix_len = strlen(prefix);
	const size_t needed = prefix_len + g_session_len;
	if (needed + 1 > outsz) {
		pthread_mutex_unlock(&g_session_mu);
		errno = ENOBUFS;
		return -1;
	}
	memcpy(out, prefix, prefix_len);
	memcpy(out + prefix_len, g_session_cookie, g_session_len);
	out[needed] = '\0';
	pthread_mutex_unlock(&g_session_mu);
	return 0;
}

int hw_roblox_asset_cookie_header(char *out, size_t outsz) {
	return format_cookie_header(out, outsz, 1);
}

void hw_roblox_asset_session_free(void) {
	pthread_mutex_lock(&g_session_mu);
	if (g_session_cookie) {
		secure_zero(g_session_cookie, g_session_len);
		free(g_session_cookie);
		g_session_cookie = NULL;
		g_session_len = 0;
	}
	pthread_mutex_unlock(&g_session_mu);
	hw_roblox_asset_failures_clear();
}

// ---- Authenticated assetdelivery.roblox.com / thumbnails.roblox.com HTTP GET -----------------

typedef struct raa_resp {
	hw_buf body;
	int overflow;
	long retry_after_s;
	char location[RAA_URL_MAX];
	int location_overflow;
} raa_resp;

// Extract and validate the lowercased hostname from an https:// URL. Rejects userinfo, non-443
// ports, malformed or >63-octet DNS labels, control chars, whitespace, and non-ASCII bytes.
static int extract_https_host_validated(const char *url, char *host, size_t host_cap, size_t *out_hlen) {
	if (!url || !host || host_cap == 0 || strncasecmp(url, "https://", 8) != 0) return -1;
	const char *h = url + 8;
	const char *end = h;
	while (*end && *end != '/' && *end != '?' && *end != '#' && *end != ':') {
		unsigned char c = (unsigned char)*end;
		if (c == '@' || c <= 0x20U || c >= 0x7fU) return -1;
		end++;
	}
	size_t hlen = (size_t)(end - h);
	if (hlen == 0 || hlen > 253U || hlen >= host_cap) return -1;

	// Allow only an explicit default HTTPS port (:443); reject all other ports.
	const char *rest = end;
	if (*rest == ':') {
		rest++;
		if (strncmp(rest, "443", 3) != 0) return -1;
		rest += 3;
		if (*rest != '\0' && *rest != '/' && *rest != '?' && *rest != '#') return -1;
	}

	size_t label_len = 0;
	for (size_t i = 0; i < hlen; i++) {
		unsigned char c = (unsigned char)h[i];
		if (c == '.') {
			if (label_len == 0 || host[i - 1] == '-') return -1;
			host[i] = '.';
			label_len = 0;
		} else if (c == '-') {
			if (label_len == 0) return -1;
			host[i] = '-';
			label_len++;
		} else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
			host[i] = (char)c;
			label_len++;
		} else if (c >= 'A' && c <= 'Z') {
			host[i] = (char)(c + 32);
			label_len++;
		} else {
			return -1;
		}
		if (label_len > 63U) return -1;
	}
	if (label_len == 0 || host[hlen - 1] == '-') return -1;
	host[hlen] = '\0';

	for (const char *p = rest; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c <= 0x20U || c >= 0x7fU) return -1;
	}
	if (out_hlen) *out_hlen = hlen;
	return 0;
}

static int is_roblox_domain(const char *host, size_t hlen) {
	if (strcmp(host, "roblox.com") == 0) return 1;
	if (hlen > 11 && strcmp(host + hlen - 11, ".roblox.com") == 0) return 1;
	return 0;
}

static int is_rbxcdn_domain(const char *host, size_t hlen) {
	if (strcmp(host, "rbxcdn.com") == 0) return 1;
	if (hlen > 11 && strcmp(host + hlen - 11, ".rbxcdn.com") == 0) return 1;
	return 0;
}

// Only attach .ROBLOSECURITY to first-party https://*.roblox.com origins; never leak the
// session cookie to signed CDN URLs (*.rbxcdn.com) or third-party hosts.
static int is_roblox_cookie_origin(const char *url) {
	char host[RAA_HOST_MAX];
	size_t hlen = 0;
	if (extract_https_host_validated(url, host, sizeof(host), &hlen) != 0) return 0;
	return is_roblox_domain(host, hlen);
}

static int is_allowed_redirect_url(const char *url) {
	char host[RAA_HOST_MAX];
	size_t hlen = 0;
	if (extract_https_host_validated(url, host, sizeof(host), &hlen) != 0) return 0;
	return is_roblox_domain(host, hlen) || is_rbxcdn_domain(host, hlen);
}

// Resolve a redirect Location header (absolute https://, origin-relative /..., or query-relative
// ?...) against `base_url` and enforce the HTTPS + Roblox/rbxcdn allowlist.
static int resolve_redirect_url(const char *base_url, const char *location, char *out, size_t out_cap) {
	if (!base_url || !location || !location[0] || !out || out_cap == 0) return -1;
	if (location[0] == '/') {
		// Reject protocol-relative "//host/..." to avoid scheme ambiguity.
		if (location[1] == '/') return -1;
		char host[RAA_HOST_MAX];
		if (extract_https_host_validated(base_url, host, sizeof(host), NULL) != 0) return -1;
		int n = snprintf(out, out_cap, "https://%s%s", host, location);
		if (n < 0 || (size_t)n >= out_cap) return -1;
	} else if (location[0] == '?') {
		if (!is_allowed_redirect_url(base_url)) return -1;
		size_t base_len = 0;
		while (base_url[base_len] && base_url[base_len] != '?' && base_url[base_len] != '#') base_len++;
		size_t qlen = strlen(location);
		if (base_len + qlen >= out_cap) return -1;
		memcpy(out, base_url, base_len);
		memcpy(out + base_len, location, qlen + 1);
	} else if (strncasecmp(location, "https://", 8) == 0) {
		size_t llen = strlen(location);
		if (llen >= out_cap) return -1;
		memcpy(out, location, llen + 1);
		// Normalize scheme casing ("HTTPS://" -> "https://") for libcurl consistency.
		memcpy(out, "https://", 8);
	} else {
		// Reject any non-HTTPS scheme (e.g. "http:", "file:", "data:", "javascript:").
		for (const char *p = location; *p && *p != '/' && *p != '?' && *p != '#'; p++) {
			if (*p == ':') return -1;
		}
		if (!is_allowed_redirect_url(base_url)) return -1;
		size_t base_end = 0;
		while (base_url[base_end] && base_url[base_end] != '?' && base_url[base_end] != '#') base_end++;
		// Find the last '/' after "https://host" to get the base directory prefix.
		size_t auth_start = 8;
		size_t last_slash = 0;
		for (size_t i = auth_start; i < base_end; i++) {
			if (base_url[i] == '/') last_slash = i;
		}
		const char *rel = location;
		if (rel[0] == '.' && rel[1] == '/') rel += 2;
		if (strstr(rel, "..") != NULL) return -1;
		size_t rlen = strlen(rel);
		if (last_slash == 0) {
			if (base_end + 1 + rlen >= out_cap) return -1;
			memcpy(out, base_url, base_end);
			out[base_end] = '/';
			memcpy(out + base_end + 1, rel, rlen + 1);
		} else {
			size_t dir_len = last_slash + 1;
			if (dir_len + rlen >= out_cap) return -1;
			memcpy(out, base_url, dir_len);
			memcpy(out + dir_len, rel, rlen + 1);
		}
	}
	// Strip any URL fragment (#...) before normalizing/storing the redirect target.
	char *frag = strchr(out, '#');
	if (frag) *frag = '\0';
	return is_allowed_redirect_url(out) ? 0 : -1;
}

static uint64_t fnv1a_64(const char *s) {
	uint64_t h = 14695981039346656037ULL;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		h ^= (uint64_t)*p;
		h *= 1099511628211ULL;
	}
	return h;
}

// Copy `url` into `out` without any `?query` or `#fragment` so signed CDN tokens/signatures
// are never written to logs.
static void redact_url_for_log(const char *url, char *out, size_t cap) {
	if (!out || cap == 0) return;
	if (!url) {
		out[0] = '\0';
		return;
	}
	size_t i = 0;
	while (url[i] && url[i] != '?' && url[i] != '#' && i + 1 < cap) {
		out[i] = url[i];
		i++;
	}
	out[i] = '\0';
}

static int is_ascii_digit(char c) {
	return c >= '0' && c <= '9';
}

static int is_ascii_hash_char(char c) {
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
}

// Parse an RFC 9110 IMF-fixdate ("Day, DD Mon YYYY HH:MM:SS GMT") into a UTC Unix timestamp.
// Returns 0 on success, -1 if malformed.
static int parse_http_date_utc(const char *s, time_t *out_ts) {
	if (!s || !out_ts) return -1;
	// Minimum length: "Sun, 06 Nov 1994 08:49:37 GMT" = 29 chars.
	size_t len = strlen(s);
	while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) len--;
	if (len != 29 || s[3] != ',' || s[4] != ' ' || s[7] != ' ' || s[11] != ' ' || s[16] != ' ' || s[19] != ':' ||
	    s[22] != ':' || s[25] != ' ' || memcmp(s + 26, "GMT", 3) != 0) {
		return -1;
	}
	static const char *const days_of_week[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
	int valid_dow = 0;
	for (int i = 0; i < 7; i++) {
		if (memcmp(s, days_of_week[i], 3) == 0) {
			valid_dow = 1;
			break;
		}
	}
	if (!valid_dow) return -1;
	static const char *const months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
	                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	int mon = -1;
	for (int i = 0; i < 12; i++) {
		if (memcmp(s + 8, months[i], 3) == 0) {
			mon = i + 1;
			break;
		}
	}
	if (mon < 1) return -1;
	if (!is_ascii_digit(s[5]) || !is_ascii_digit(s[6]) || !is_ascii_digit(s[12]) || !is_ascii_digit(s[13]) ||
	    !is_ascii_digit(s[14]) || !is_ascii_digit(s[15]) || !is_ascii_digit(s[17]) || !is_ascii_digit(s[18]) ||
	    !is_ascii_digit(s[20]) || !is_ascii_digit(s[21]) || !is_ascii_digit(s[23]) || !is_ascii_digit(s[24])) {
		return -1;
	}
	int day = (s[5] - '0') * 10 + (s[6] - '0');
	int year = (s[12] - '0') * 1000 + (s[13] - '0') * 100 + (s[14] - '0') * 10 + (s[15] - '0');
	int hour = (s[17] - '0') * 10 + (s[18] - '0');
	int min = (s[20] - '0') * 10 + (s[21] - '0');
	int sec = (s[23] - '0') * 10 + (s[24] - '0');
	if (year < 1970 || year > 9999 || day < 1 || hour > 23 || min > 59 || sec > 60) return -1;

	int leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
	static const int mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	int max_day = mdays[mon - 1] + (mon == 2 && leap ? 1 : 0);
	if (day > max_day) return -1;
	if (sec == 60) sec = 59;

	// Howard Hinnant civil-from-days inverse: days since 1970-01-01.
	int64_t y = year - (mon <= 2 ? 1 : 0);
	int64_t era = y / 400;
	int64_t yoe = y - era * 400;
	int64_t doy = (153 * (mon + (mon > 2 ? -3 : 9)) + 2) / 5 + day - 1;
	int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	int64_t days = era * 146097 + doe - 719468;
	int64_t ts = days * 86400 + (int64_t)hour * 3600 + (int64_t)min * 60 + (int64_t)sec;
	if (ts < 0) return -1;
	*out_ts = (time_t)ts;
	return 0;
}

static size_t write_cb(const char *ptr, size_t size, size_t nmemb, void *userdata) {
	raa_resp *r = (raa_resp *)userdata;
	if (size != 0 && nmemb > SIZE_MAX / size) {
		r->overflow = 1;
		return 0;
	}
	size_t total = size * nmemb;
	if (total > RAA_MAX_RESP_BYTES || hw_buf_avail(&r->body) > RAA_MAX_RESP_BYTES - total) {
		r->overflow = 1;
		return 0;
	}
	if (hw_buf_append(&r->body, ptr, total) != 0) {
		r->overflow = 1;
		return 0;
	}
	return total;
}

static size_t header_cb(const char *ptr, size_t size, size_t nmemb, void *userdata) {
	raa_resp *r = (raa_resp *)userdata;
	if (size != 0 && nmemb > SIZE_MAX / size) return 0;
	size_t total = size * nmemb;
	if (total == 0) return 0;

	size_t len = total;
	while (len > 0 && (ptr[len - 1] == '\r' || ptr[len - 1] == '\n')) len--;
	if (len == 0) return total;

	// Reset per-response header state on each new HTTP status line (e.g. 100 Continue / proxy 200).
	if (len >= 5 && strncmp(ptr, "HTTP/", 5) == 0) {
		r->location[0] = '\0';
		r->location_overflow = 0;
		r->retry_after_s = -1;
		return total;
	}

	if (len >= 9 && strncasecmp(ptr, "Location:", 9) == 0) {
		// Reject duplicate Location headers to prevent redirect-target ambiguity.
		if (r->location[0] != '\0' || r->location_overflow) {
			r->location[0] = '\0';
			r->location_overflow = 1;
			return total;
		}
		const char *v = ptr + 9;
		size_t vlen = len - 9;
		while (vlen > 0 && (*v == ' ' || *v == '\t')) {
			v++;
			vlen--;
		}
		while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t')) vlen--;
		if (vlen == 0 || vlen >= sizeof(r->location) || memchr(v, '\0', vlen) != NULL) {
			r->location[0] = '\0';
			r->location_overflow = 1;
		} else {
			memcpy(r->location, v, vlen);
			r->location[vlen] = '\0';
			r->location_overflow = 0;
		}
		return total;
	}

	if (len >= 12 && strncasecmp(ptr, "Retry-After:", 12) == 0 && len < 256 && memchr(ptr, '\0', len) == NULL) {
		char line[256];
		memcpy(line, ptr, len);
		line[len] = '\0';
		const char *v = line + 12;
		while (*v == ' ' || *v == '\t') v++;
		if (is_ascii_digit(*v)) {
			char *end = NULL;
			errno = 0;
			long secs = strtol(v, &end, 10);
			if (errno == 0 && end != v && secs >= 0) {
				while (*end == ' ' || *end == '\t') end++;
				if (*end == '\0') r->retry_after_s = secs;
			}
		} else {
			time_t target = 0;
			if (parse_http_date_utc(v, &target) == 0) {
				time_t now = time(NULL);
				if (target <= now) {
					r->retry_after_s = 0L;
				} else {
					int64_t diff = (int64_t)target - (int64_t)now;
					int64_t max_s = (int64_t)(RAA_THUMB_429_MAX_MS / 1000U);
					r->retry_after_s = (long)(diff > max_s ? max_s : diff);
				}
			}
		}
	}
	return total;
}

static void sleep_ms(unsigned int ms) {
	if (ms == 0) return;
	struct timespec req;
	req.tv_sec = (time_t)(ms / 1000U);
	req.tv_nsec = (long)((ms % 1000U) * 1000000UL);
	while (nanosleep(&req, &req) == -1 && errno == EINTR) {
	}
}

static int perform_get_once(const char *url, int send_cookie, int with_dot_cookie, raa_resp *resp, long *out_status) {
	memset(resp, 0, sizeof(*resp));
	hw_buf_init(&resp->body);
	resp->retry_after_s = -1;
	*out_status = 0;

	char cookie_hdr[RAA_COOKIE_HDR_MAX];
	if (send_cookie) {
		if (format_cookie_header(cookie_hdr, sizeof(cookie_hdr), with_dot_cookie) != 0) {
			int saved = errno;
			HW_ERROR(RAA_TAG, "Roblox session cookie not loaded; call hw_roblox_asset_session_load() first");
			errno = saved;
			return -1;
		}
	}

	char safe_url[256];
	redact_url_for_log(url, safe_url, sizeof(safe_url));

	raa_curl *c = g_raa_curl.easy_init();
	if (!c) {
		if (send_cookie) secure_zero(cookie_hdr, sizeof(cookie_hdr));
		HW_ERROR(RAA_TAG, "curl_easy_init failed for '%s'", safe_url);
		errno = ENOMEM;
		return -1;
	}

	raa_curl_slist *hdrs = NULL;
	if (send_cookie) {
		hdrs = g_raa_curl.slist_append(NULL, cookie_hdr);
		secure_zero(cookie_hdr, sizeof(cookie_hdr));
		if (!hdrs) {
			g_raa_curl.easy_cleanup(c);
			hw_buf_free(&resp->body);
			errno = ENOMEM;
			return -1;
		}
	}

	g_raa_curl.easy_setopt(c, RAA_CURLOPT_URL, url);
	if (hdrs) g_raa_curl.easy_setopt(c, RAA_CURLOPT_HTTPHEADER, hdrs);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_USERAGENT, RAA_USER_AGENT);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_ACCEPT_ENCODING, "");
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_FOLLOWLOCATION, 0L);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_SSL_VERIFYPEER, 1L);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_SSL_VERIFYHOST, 2L);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_NOSIGNAL, 1L);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_CONNECTTIMEOUT_MS, RAA_CONNECT_TIMEOUT_MS);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_TIMEOUT_MS, RAA_TIMEOUT_MS);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_WRITEFUNCTION, write_cb);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_WRITEDATA, resp);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_HEADERFUNCTION, header_cb);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_HEADERDATA, resp);

	int rc = g_raa_curl.easy_perform(c);
	if (rc == 0) (void)g_raa_curl.easy_getinfo(c, RAA_CURLINFO_RESPONSE_CODE, out_status);

	if (hdrs) g_raa_curl.slist_free_all(hdrs);
	g_raa_curl.easy_cleanup(c);

	if (rc != 0 || resp->overflow) {
		const char *msg = g_raa_curl.easy_strerror(rc);
		HW_ERROR(RAA_TAG, "fetch '%s' failed: %s", safe_url,
		         resp->overflow ? "response exceeded size limit" : (msg ? msg : "curl error"));
		hw_buf_free(&resp->body);
		errno = resp->overflow ? EFBIG : (rc == RAA_CURLE_OPERATION_TIMEDOUT ? ETIMEDOUT : EIO);
		return -1;
	}
	return 0;
}

static int http_status_to_errno(long status) {
	if (status == 401 || status == 403) return EACCES;
	if (status == 404 || status == 410) return ENOENT;
	if (status == 429) return EAGAIN;
	if (status == 408 || status == 504) return ETIMEDOUT;
	if (status == 400) return EINVAL;
	return EIO;
}

static int is_redirect_status(long status) {
	return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

static int fetch_url(const char *url, uint64_t track_asset_id, int backoff_on_429, char **out_buf, size_t *out_len) {
	if (!url || !out_buf || !out_len) {
		errno = EINVAL;
		return -1;
	}
	*out_buf = NULL;
	*out_len = 0;

	if (strlen(url) >= RAA_URL_MAX || !is_allowed_redirect_url(url)) {
		errno = EINVAL;
		if (track_asset_id) failure_record(track_asset_id, 0, errno);
		return -1;
	}

	char safe_url[256];
	redact_url_for_log(url, safe_url, sizeof(safe_url));

	if (!curl_ready()) {
		HW_ERROR(RAA_TAG, "libcurl unavailable via dlopen; cannot fetch '%s'", safe_url);
		errno = ENOSYS;
		if (track_asset_id) failure_record(track_asset_id, 0, errno);
		return -1;
	}

	int max_attempts = backoff_on_429 ? (RAA_THUMB_429_RETRIES + 1) : 1;
	raa_resp resp;
	memset(&resp, 0, sizeof(resp));
	long http_status = 0;

	for (int attempt = 0; attempt < max_attempts; attempt++) {
		char cur_url[RAA_URL_MAX];
		snprintf(cur_url, sizeof(cur_url), "%s", url);
		uint64_t seen_hashes[RAA_MAX_REDIRS + 1];
		size_t seen_count = 0;

		for (long hop = 0;; hop++) {
			if (seen_count < (size_t)(RAA_MAX_REDIRS + 1)) seen_hashes[seen_count++] = fnv1a_64(cur_url);
			int send_cookie = is_roblox_cookie_origin(cur_url);
			if (perform_get_once(cur_url, send_cookie, 1, &resp, &http_status) != 0) {
				int saved = errno;
				if (track_asset_id) failure_record(track_asset_id, 0, saved);
				errno = saved;
				return -1;
			}
			// On Roblox origins, try ".ROBLOSECURITY" first; fall back once to "ROBLOSECURITY" on HTTP 401.
			if (http_status == 401 && send_cookie) {
				hw_buf_free(&resp.body);
				if (perform_get_once(cur_url, 1, 0, &resp, &http_status) != 0) {
					int saved = errno;
					if (track_asset_id) failure_record(track_asset_id, 0, saved);
					errno = saved;
					return -1;
				}
			}
			if (!is_redirect_status(http_status)) break;

			if (hop >= RAA_MAX_REDIRS) {
				HW_WARN(RAA_TAG, "fetch '%s' exceeded maximum redirects (%ld)", safe_url, RAA_MAX_REDIRS);
				hw_buf_free(&resp.body);
				if (track_asset_id) failure_record(track_asset_id, http_status, ELOOP);
				errno = ELOOP;
				return -1;
			}
			if (resp.location_overflow || resp.location[0] == '\0') {
				HW_WARN(RAA_TAG, "fetch '%s' returned HTTP %ld with missing/oversized Location header", safe_url,
				        http_status);
				hw_buf_free(&resp.body);
				if (track_asset_id) failure_record(track_asset_id, http_status, EIO);
				errno = EIO;
				return -1;
			}
			char next_url[RAA_URL_MAX];
			if (resolve_redirect_url(cur_url, resp.location, next_url, sizeof(next_url)) != 0) {
				HW_WARN(RAA_TAG, "fetch '%s' refused disallowed redirect target", safe_url);
				hw_buf_free(&resp.body);
				if (track_asset_id) failure_record(track_asset_id, http_status, EACCES);
				errno = EACCES;
				return -1;
			}
			uint64_t next_hash = fnv1a_64(next_url);
			int is_cycle = 0;
			for (size_t i = 0; i < seen_count; i++) {
				if (seen_hashes[i] == next_hash) {
					is_cycle = 1;
					break;
				}
			}
			if (is_cycle) {
				HW_WARN(RAA_TAG, "fetch '%s' detected redirect cycle", safe_url);
				hw_buf_free(&resp.body);
				if (track_asset_id) failure_record(track_asset_id, http_status, ELOOP);
				errno = ELOOP;
				return -1;
			}
			hw_buf_free(&resp.body);
			memcpy(cur_url, next_url, sizeof(cur_url));
		}

		// Retry HTTP 429 always, and HTTP 503 only when the server provides Retry-After.
		if ((http_status == 429 || (http_status == 503 && resp.retry_after_s >= 0)) && attempt + 1 < max_attempts) {
			unsigned int wait_ms = RAA_THUMB_429_BASE_MS << (unsigned int)attempt;
			if (resp.retry_after_s >= 0) {
				if (resp.retry_after_s == 0) {
					wait_ms = 100U;
				} else if ((unsigned long)resp.retry_after_s >= (unsigned long)(RAA_THUMB_429_MAX_MS / 1000U)) {
					wait_ms = RAA_THUMB_429_MAX_MS;
				} else {
					wait_ms = (unsigned int)resp.retry_after_s * 1000U;
				}
			} else if (wait_ms > RAA_THUMB_429_MAX_MS) {
				wait_ms = RAA_THUMB_429_MAX_MS;
			}
			HW_WARN(RAA_TAG, "fetch '%s' throttled/unavailable (HTTP %ld); backing off %u ms (attempt %d/%d)", safe_url,
			        http_status, wait_ms, attempt + 1, max_attempts);
			hw_buf_free(&resp.body);
			sleep_ms(wait_ms);
			continue;
		}
		break;
	}

	if (http_status < 200 || http_status >= 300) {
		HW_WARN(RAA_TAG, "fetch '%s' returned HTTP %ld", safe_url, http_status);
		hw_buf_free(&resp.body);
		int err = http_status_to_errno(http_status);
		if (track_asset_id) failure_record(track_asset_id, http_status, err);
		errno = err;
		return -1;
	}

	size_t avail = hw_buf_avail(&resp.body);
	char *buf = (char *)malloc(avail + 1);
	if (!buf) {
		hw_buf_free(&resp.body);
		errno = ENOMEM;
		if (track_asset_id) failure_record(track_asset_id, http_status, ENOMEM);
		return -1;
	}
	if (avail > 0) memcpy(buf, hw_buf_head(&resp.body), avail);
	buf[avail] = '\0';
	hw_buf_free(&resp.body);

	if (track_asset_id) failure_remove(track_asset_id);
	*out_buf = buf;
	*out_len = avail;
	return 0;
}

int hw_roblox_asset_fetch_id(uint64_t asset_id, int use_hash, char **out_buf, size_t *out_len) {
	if (asset_id == 0 || !out_buf || !out_len) {
		if (out_buf) *out_buf = NULL;
		if (out_len) *out_len = 0;
		errno = EINVAL;
		return -1;
	}
	char url[256];
	int n = use_hash ? snprintf(url, sizeof(url), "https://assetdelivery.roblox.com/v1/asset/?hash=%" PRIu64, asset_id)
	                 : snprintf(url, sizeof(url), "https://assetdelivery.roblox.com/v1/asset/?id=%" PRIu64, asset_id);
	if (n < 0 || (size_t)n >= sizeof(url)) {
		*out_buf = NULL;
		*out_len = 0;
		errno = EINVAL;
		return -1;
	}
	return fetch_url(url, asset_id, 1, out_buf, out_len);
}

int hw_roblox_asset_fetch(int asset_id, int use_hash, char **out_buf, size_t *out_len) {
	if (asset_id <= 0) {
		if (out_buf) *out_buf = NULL;
		if (out_len) *out_len = 0;
		errno = EINVAL;
		return -1;
	}
	return hw_roblox_asset_fetch_id((uint64_t)asset_id, use_hash, out_buf, out_len);
}

int hw_roblox_asset_fetch_metadata(uint64_t asset_id, char **out_buf, size_t *out_len) {
	if (asset_id == 0 || !out_buf || !out_len) {
		if (out_buf) *out_buf = NULL;
		if (out_len) *out_len = 0;
		errno = EINVAL;
		return -1;
	}
	char url[256];
	int n = snprintf(url, sizeof(url), "https://assetdelivery.roblox.com/v2/assetId/%" PRIu64, asset_id);
	if (n < 0 || (size_t)n >= sizeof(url)) {
		*out_buf = NULL;
		*out_len = 0;
		errno = EINVAL;
		return -1;
	}
	return fetch_url(url, asset_id, 1, out_buf, out_len);
}

int hw_roblox_asset_fetch_by_hash(const char *hash, char **out_buf, size_t *out_len) {
	if (!hash || !hash[0] || !out_buf || !out_len) {
		if (out_buf) *out_buf = NULL;
		if (out_len) *out_len = 0;
		errno = EINVAL;
		return -1;
	}
	size_t len = strlen(hash);
	if (len > RAA_HASH_MAX) {
		*out_buf = NULL;
		*out_len = 0;
		errno = EINVAL;
		return -1;
	}
	for (size_t i = 0; i < len; i++) {
		if (!is_ascii_hash_char(hash[i])) {
			*out_buf = NULL;
			*out_len = 0;
			errno = EINVAL;
			return -1;
		}
	}
	char url[256];
	int n = snprintf(url, sizeof(url), "https://assetdelivery.roblox.com/v1/asset/?hash=%s", hash);
	if (n < 0 || (size_t)n >= sizeof(url)) {
		*out_buf = NULL;
		*out_len = 0;
		errno = EINVAL;
		return -1;
	}
	return fetch_url(url, 0, 1, out_buf, out_len);
}

// Snap requested thumbnail square dimension to the nearest supported Roblox
// thumbnails.roblox.com/v1/assets square size (exact match preserved; unsupported sizes snapped
// so upstream never returns HTTP 400).
static int normalize_thumb_size(int size) {
	static const int allowed[] = {30, 42, 50, 60, 75, 110, 140, 150, 160, 250, 420, 512, 700, 720, 768};
	int best = allowed[0];
	int best_diff = (size > best) ? (size - best) : (best - size);
	for (size_t i = 1; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
		int diff = (size > allowed[i]) ? (size - allowed[i]) : (allowed[i] - size);
		if (diff < best_diff) {
			best = allowed[i];
			best_diff = diff;
		}
	}
	return best;
}

int hw_roblox_asset_fetch_thumbnails_batch(const uint64_t *asset_ids, size_t count, int size, char **out_buf,
                                           size_t *out_len) {
	if (!asset_ids || count == 0 || count > HW_ROBLOX_THUMB_BATCH_MAX || size <= 0 || size > RAA_THUMB_SIZE_MAX ||
	    !out_buf || !out_len) {
		if (out_buf) *out_buf = NULL;
		if (out_len) *out_len = 0;
		errno = EINVAL;
		return -1;
	}
	char ids_csv[512];
	size_t pos = 0;
	for (size_t i = 0; i < count; i++) {
		if (asset_ids[i] == 0) {
			*out_buf = NULL;
			*out_len = 0;
			errno = EINVAL;
			return -1;
		}
		// Deduplicate repeated asset IDs in the same batch to avoid redundant upstream load.
		int dup = 0;
		for (size_t j = 0; j < i; j++) {
			if (asset_ids[j] == asset_ids[i]) {
				dup = 1;
				break;
			}
		}
		if (dup) continue;
		int w = snprintf(ids_csv + pos, sizeof(ids_csv) - pos, "%s%" PRIu64, pos == 0 ? "" : ",", asset_ids[i]);
		if (w < 0 || (size_t)w >= sizeof(ids_csv) - pos) {
			*out_buf = NULL;
			*out_len = 0;
			errno = EINVAL;
			return -1;
		}
		pos += (size_t)w;
	}
	int norm_size = normalize_thumb_size(size);
	char url[768];
	int n = snprintf(url, sizeof(url),
	                 "https://thumbnails.roblox.com/v1/assets?assetIds=%s&size=%dx%d&format=Png&isCircular=false",
	                 ids_csv, norm_size, norm_size);
	if (n < 0 || (size_t)n >= sizeof(url)) {
		*out_buf = NULL;
		*out_len = 0;
		errno = EINVAL;
		return -1;
	}
	return fetch_url(url, count == 1 ? asset_ids[0] : 0, 1, out_buf, out_len);
}

int hw_roblox_asset_fetch_thumbnail(uint64_t asset_id, int size, char **out_buf, size_t *out_len) {
	if (asset_id == 0) {
		if (out_buf) *out_buf = NULL;
		if (out_len) *out_len = 0;
		errno = EINVAL;
		return -1;
	}
	return hw_roblox_asset_fetch_thumbnails_batch(&asset_id, 1, size, out_buf, out_len);
}
