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

#include <ctype.h>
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
	RAA_CURLOPT_MAXREDIRS = 68,
	RAA_CURLOPT_NOSIGNAL = 99,
	RAA_CURLOPT_TIMEOUT_MS = 155,
	RAA_CURLOPT_CONNECTTIMEOUT_MS = 156,
	RAA_CURLOPT_WRITEFUNCTION = 20011,
	RAA_CURLOPT_HEADERFUNCTION = 20079,
	RAA_CURLINFO_RESPONSE_CODE = 0x200002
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
	g_raa_curl.handle = h;
	(void)g_raa_curl.global_init(3L);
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
		// Reject control chars, spaces, and semicolons to prevent HTTP header injection.
		if (c <= 0x20U || c >= 0x7fU || c == ';') return -1;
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
	struct stat st;
	if (stat(path, &st) != 0) {
		if (errno == ENOENT) return 1;
		HW_ERROR(RAA_TAG, "failed to stat session file '%s': %s", path, strerror(errno));
		return -1;
	}
	if (!S_ISREG(st.st_mode)) {
		HW_ERROR(RAA_TAG, "refusing non-regular session file '%s'", path);
		errno = EINVAL;
		return -1;
	}
	// Static-file guard: refuse world-readable or world-accessible session files.
	if ((st.st_mode & (S_IROTH | S_IWOTH | S_IXOTH)) != 0) {
		HW_ERROR(RAA_TAG, "refusing world-readable/accessible session file '%s' (mode %04o; expected 0600)", path,
		         (unsigned int)(st.st_mode & 07777));
		errno = EACCES;
		return -1;
	}

	int fd = open(path, O_RDONLY | O_NOFOLLOW);
	if (fd < 0) {
		HW_ERROR(RAA_TAG, "failed to open session file '%s': %s", path, strerror(errno));
		return -1;
	}

	// Re-verify permissions on the opened descriptor to close any stat/open TOCTOU window.
	struct stat fst;
	if (fstat(fd, &fst) != 0) {
		int saved = errno;
		close(fd);
		HW_ERROR(RAA_TAG, "failed to fstat session file '%s': %s", path, strerror(saved));
		errno = saved;
		return -1;
	}
	if (!S_ISREG(fst.st_mode) || (fst.st_mode & (S_IROTH | S_IWOTH | S_IXOTH)) != 0) {
		close(fd);
		HW_ERROR(RAA_TAG, "refusing world-readable/accessible session file '%s' (mode %04o; expected 0600)", path,
		         (unsigned int)(fst.st_mode & 07777));
		errno = EACCES;
		return -1;
	}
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
			HW_ERROR(RAA_TAG, "invalid cookie value in environment variable %s", HW_ROBLOX_SESSION_ENV);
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
} raa_resp;

static size_t write_cb(const char *ptr, size_t size, size_t nmemb, void *userdata) {
	raa_resp *r = (raa_resp *)userdata;
	if (size != 0 && nmemb > SIZE_MAX / size) {
		r->overflow = 1;
		return 0;
	}
	size_t total = size * nmemb;
	if (hw_buf_avail(&r->body) + total > RAA_MAX_RESP_BYTES) {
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
	size_t total = size * nmemb;
	if (total == 0 || total > 4096) return total;
	char line[256];
	size_t n = total < sizeof(line) - 1 ? total : sizeof(line) - 1;
	memcpy(line, ptr, n);
	line[n] = '\0';
	if (strncasecmp(line, "Retry-After:", 12) == 0) {
		const char *v = line + 12;
		while (*v == ' ' || *v == '\t') v++;
		if (isdigit((unsigned char)*v)) {
			char *end = NULL;
			long secs = strtol(v, &end, 10);
			if (end != v && secs >= 0) r->retry_after_s = secs;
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

static int perform_get_once(const char *url, int with_dot_cookie, raa_resp *resp, long *out_status) {
	memset(resp, 0, sizeof(*resp));
	hw_buf_init(&resp->body);
	resp->retry_after_s = -1;
	*out_status = 0;

	char cookie_hdr[RAA_COOKIE_HDR_MAX];
	if (format_cookie_header(cookie_hdr, sizeof(cookie_hdr), with_dot_cookie) != 0) {
		HW_ERROR(RAA_TAG, "Roblox session cookie not loaded; call hw_roblox_asset_session_load() first");
		return -1;
	}

	raa_curl *c = g_raa_curl.easy_init();
	if (!c) {
		secure_zero(cookie_hdr, sizeof(cookie_hdr));
		HW_ERROR(RAA_TAG, "curl_easy_init failed for '%s'", url);
		errno = ENOMEM;
		return -1;
	}

	raa_curl_slist *hdrs = g_raa_curl.slist_append(NULL, cookie_hdr);
	secure_zero(cookie_hdr, sizeof(cookie_hdr));
	if (!hdrs) {
		g_raa_curl.easy_cleanup(c);
		hw_buf_free(&resp->body);
		errno = ENOMEM;
		return -1;
	}

	g_raa_curl.easy_setopt(c, RAA_CURLOPT_URL, url);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_HTTPHEADER, hdrs);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_USERAGENT, RAA_USER_AGENT);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_ACCEPT_ENCODING, "");
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_FOLLOWLOCATION, 1L);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_MAXREDIRS, RAA_MAX_REDIRS);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_NOSIGNAL, 1L);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_CONNECTTIMEOUT_MS, RAA_CONNECT_TIMEOUT_MS);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_TIMEOUT_MS, RAA_TIMEOUT_MS);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_WRITEFUNCTION, write_cb);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_WRITEDATA, resp);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_HEADERFUNCTION, header_cb);
	g_raa_curl.easy_setopt(c, RAA_CURLOPT_HEADERDATA, resp);

	int rc = g_raa_curl.easy_perform(c);
	if (rc == 0) (void)g_raa_curl.easy_getinfo(c, RAA_CURLINFO_RESPONSE_CODE, out_status);

	g_raa_curl.slist_free_all(hdrs);
	g_raa_curl.easy_cleanup(c);

	if (rc != 0 || resp->overflow) {
		const char *msg = g_raa_curl.easy_strerror(rc);
		HW_ERROR(RAA_TAG, "fetch '%s' failed: %s", url,
		         resp->overflow ? "response exceeded size limit" : (msg ? msg : "curl error"));
		hw_buf_free(&resp->body);
		errno = EIO;
		return -1;
	}
	return 0;
}

static int fetch_url(const char *url, uint64_t track_asset_id, int backoff_on_429, char **out_buf, size_t *out_len) {
	if (!url || !out_buf || !out_len) {
		errno = EINVAL;
		return -1;
	}
	*out_buf = NULL;
	*out_len = 0;

	if (!curl_ready()) {
		HW_ERROR(RAA_TAG, "libcurl unavailable via dlopen; cannot fetch '%s'", url);
		errno = ENOSYS;
		if (track_asset_id) failure_record(track_asset_id, 0, errno);
		return -1;
	}

	int max_attempts = backoff_on_429 ? (RAA_THUMB_429_RETRIES + 1) : 1;
	raa_resp resp;
	long http_status = 0;

	for (int attempt = 0; attempt < max_attempts; attempt++) {
		if (perform_get_once(url, 1, &resp, &http_status) != 0) {
			if (track_asset_id) failure_record(track_asset_id, 0, errno);
			return -1;
		}
		// Try ".ROBLOSECURITY" first; fall back once to "ROBLOSECURITY" on HTTP 401.
		if (http_status == 401) {
			hw_buf_free(&resp.body);
			if (perform_get_once(url, 0, &resp, &http_status) != 0) {
				if (track_asset_id) failure_record(track_asset_id, 0, errno);
				return -1;
			}
		}
		if (http_status == 429 && attempt + 1 < max_attempts) {
			unsigned int wait_ms = RAA_THUMB_429_BASE_MS << (unsigned int)attempt;
			if (resp.retry_after_s > 0) {
				unsigned long ra_ms = (unsigned long)resp.retry_after_s * 1000UL;
				wait_ms = (ra_ms > RAA_THUMB_429_MAX_MS) ? RAA_THUMB_429_MAX_MS : (unsigned int)ra_ms;
			} else if (wait_ms > RAA_THUMB_429_MAX_MS) {
				wait_ms = RAA_THUMB_429_MAX_MS;
			}
			HW_WARN(RAA_TAG, "fetch '%s' rate-limited (HTTP 429); backing off %u ms (attempt %d/%d)", url, wait_ms,
			        attempt + 1, max_attempts);
			hw_buf_free(&resp.body);
			sleep_ms(wait_ms);
			continue;
		}
		break;
	}

	if (http_status < 200 || http_status >= 300) {
		HW_WARN(RAA_TAG, "fetch '%s' returned HTTP %ld", url, http_status);
		hw_buf_free(&resp.body);
		int err = (http_status == 401 || http_status == 403) ? EACCES : (http_status == 404 ? ENOENT : EIO);
		errno = err;
		if (track_asset_id) failure_record(track_asset_id, http_status, err);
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
	return fetch_url(url, asset_id, 0, out_buf, out_len);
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
	return fetch_url(url, asset_id, 0, out_buf, out_len);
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
		unsigned char c = (unsigned char)hash[i];
		if (!(isalnum(c) || c == '-' || c == '_')) {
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
	return fetch_url(url, 0, 0, out_buf, out_len);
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
		int w = snprintf(ids_csv + pos, sizeof(ids_csv) - pos, "%s%" PRIu64, i == 0 ? "" : ",", asset_ids[i]);
		if (w < 0 || (size_t)w >= sizeof(ids_csv) - pos) {
			*out_buf = NULL;
			*out_len = 0;
			errno = EINVAL;
			return -1;
		}
		pos += (size_t)w;
	}
	char url[768];
	int n = snprintf(url, sizeof(url),
	                 "https://thumbnails.roblox.com/v1/assets?assetIds=%s&size=%dx%d&format=Png&isCircular=false",
	                 ids_csv, size, size);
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
