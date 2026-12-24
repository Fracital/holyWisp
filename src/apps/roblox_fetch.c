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

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#define RF_DEFAULT_OUT_DIR     "work/roblox-catalog"
#define RF_DEFAULT_UA          "holywisp-roblox-fetch/1.0 (+https://holywisp.fracit.al)"
#define RF_MIN_DELAY_MS        500
#define RF_DEFAULT_DELAY_MS    500
#define RF_DEFAULT_MAX_RETRIES 3
#define RF_DEFAULT_TIMEOUT_MS  15000
#define RF_MAX_RETRY_WAIT_MS   60000
#define RF_MAX_RESP_BYTES      (16U * 1024U * 1024U)
#define RF_MAX_NAME_LEN        128
#define RF_MAX_URL_LEN         2048
#define RF_MAX_HOST_LEN        256
#define RF_MAX_ENTRIES         4096

// ---- Runtime dlopen(libcurl) ABI (matches src/mcp/hw_roblox_docs.c) --------------------------

typedef void rf_curl;
typedef struct rf_curl_slist rf_curl_slist;

enum {
	RF_CURLOPT_WRITEDATA = 10001,
	RF_CURLOPT_URL = 10002,
	RF_CURLOPT_USERAGENT = 10018,
	RF_CURLOPT_HTTPHEADER = 10023,
	RF_CURLOPT_HEADERDATA = 10029,
	RF_CURLOPT_ACCEPT_ENCODING = 10102,
	RF_CURLOPT_FOLLOWLOCATION = 52,
	RF_CURLOPT_MAXREDIRS = 68,
	RF_CURLOPT_NOSIGNAL = 99,
	RF_CURLOPT_TIMEOUT_MS = 155,
	RF_CURLOPT_CONNECTTIMEOUT_MS = 156,
	RF_CURLOPT_WRITEFUNCTION = 20011,
	RF_CURLOPT_HEADERFUNCTION = 20079,
	RF_CURLINFO_RESPONSE_CODE = 0x200002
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
	g_rf_curl.handle = h;
	(void)g_rf_curl.global_init(3L);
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
	return 0;
}

static int write_file_atomic(const char *path, const void *data, size_t len) {
	char tmp[PATH_MAX];
	int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
	if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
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
	return 0;
}

static int file_exists_nonempty(const char *path) {
	struct stat st;
	if (stat(path, &st) != 0) return 0;
	return S_ISREG(st.st_mode) && st.st_size > 0;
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

static int is_safe_name(const char *name) {
	if (!name || !name[0]) return 0;
	size_t len = strlen(name);
	if (len >= RF_MAX_NAME_LEN) return 0;
	if (strstr(name, "..") != NULL) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)name[i];
		if (!(isalnum(c) || c == '_' || c == '-' || c == '.')) return 0;
	}
	return 1;
}

static int extract_https_host(const char *url, char *host, size_t cap) {
	static const char prefix[] = "https://";
	if (strncmp(url, prefix, sizeof(prefix) - 1) != 0) return -1;
	const char *start = url + (sizeof(prefix) - 1);
	const char *end = start;
	while (*end && *end != '/' && *end != '?' && *end != '#' && *end != ':') end++;
	size_t n = (size_t)(end - start);
	if (n == 0 || n >= cap) return -1;
	for (size_t i = 0; i < n; i++) host[i] = (char)tolower((unsigned char)start[i]);
	host[n] = '\0';
	return 0;
}

// ---- JSON escaping ---------------------------------------------------------------------------

static int buf_append_json_str(hw_buf *b, const char *s) {
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
		unsigned char c = *p;
		char esc[8];
		if (c == '"' || c == '\\') {
			esc[0] = '\\';
			esc[1] = (char)c;
			if (hw_buf_append(b, esc, 2) != 0) return -1;
		} else if (c == '\n') {
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
		} else if (c == '\r') {
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
		} else if (c == '\t') {
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
		} else if (c < 0x20) {
			int k = snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int)c);
			if (k < 0 || hw_buf_append(b, esc, (size_t)k) != 0) return -1;
		} else {
			if (hw_buf_append_u8(b, c) != 0) return -1;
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
	size_t bytes;
	char sha256[65];
	long status;
	char fetched_at[32];
	char error[128];
} rf_state_entry;

typedef struct rf_host_clock {
	char host[RF_MAX_HOST_LEN];
	uint64_t last_done_ms;
} rf_host_clock;

typedef struct rf_resp {
	hw_buf body;
	int overflow;
	long retry_after_s; // -1 if absent or unparseable
	char content_type[128];
} rf_resp;

typedef struct rf_config {
	const char *manifest_path;
	const char *out_dir;
	const char *state_path;
	const char *user_agent;
	int delay_ms;
	int max_retries;
	int timeout_ms;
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
	if (hw_buf_avail(&r->body) + total > RF_MAX_RESP_BYTES) {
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

static size_t rf_header_cb(const char *ptr, size_t size, size_t nmemb, void *userdata) {
	rf_resp *r = (rf_resp *)userdata;
	size_t total = size * nmemb;
	if (total == 0 || total > 4096) return total;
	char line[512];
	size_t n = total < sizeof(line) - 1 ? total : sizeof(line) - 1;
	memcpy(line, ptr, n);
	line[n] = '\0';
	while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n' || line[n - 1] == ' ' || line[n - 1] == '\t')) {
		line[--n] = '\0';
	}
	if (strncasecmp(line, "Retry-After:", 12) == 0) {
		const char *v = skip_ws(line + 12);
		if (isdigit((unsigned char)*v)) {
			char *end = NULL;
			long secs = strtol(v, &end, 10);
			if (end != v && secs >= 0) r->retry_after_s = secs;
		}
	} else if (strncasecmp(line, "Content-Type:", 13) == 0) {
		const char *v = skip_ws(line + 13);
		snprintf(r->content_type, sizeof(r->content_type), "%.127s", v);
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
		trim_eol(line);
		const char *s = skip_ws(line);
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
		memcpy(it->url, url, url_len + 1);
		if (extract_https_host(it->url, it->host, sizeof(it->host)) != 0) {
			fprintf(stderr, "roblox-fetch: %s:%d: only https:// URLs are allowed ('%s')\n", path, lineno, it->url);
			free(items);
			fclose(fp);
			return -1;
		}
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
		if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
	}
}

static int load_state(const char *path, rf_state_entry *entries, size_t *count) {
	*count = 0;
	FILE *fp = fopen(path, "r");
	if (!fp) return 0; // no prior state yet
	char line[RF_MAX_NAME_LEN + RF_MAX_URL_LEN + 512];
	while (fgets(line, sizeof(line), fp) != NULL) {
		trim_eol(line);
		if (!line[0] || line[0] == '#') continue;
		// name\turl\tbytes\tsha256\tstatus\tfetched_at\terror
		char *fields[7] = {0};
		char *p = line;
		int nf = 0;
		while (nf < 7) {
			fields[nf++] = p;
			char *tab = strchr(p, '\t');
			if (!tab) break;
			*tab = '\0';
			p = tab + 1;
		}
		if (nf < 6) continue;
		rf_state_entry e;
		memset(&e, 0, sizeof(e));
		snprintf(e.name, sizeof(e.name), "%s", fields[0]);
		snprintf(e.url, sizeof(e.url), "%s", fields[1]);
		e.bytes = (size_t)strtoull(fields[2], NULL, 10);
		snprintf(e.sha256, sizeof(e.sha256), "%s", fields[3]);
		e.status = strtol(fields[4], NULL, 10);
		snprintf(e.fetched_at, sizeof(e.fetched_at), "%s", fields[5]);
		if (nf >= 7) snprintf(e.error, sizeof(e.error), "%s", fields[6]);
		if (e.name[0]) upsert_state(entries, count, &e);
	}
	fclose(fp);
	return 0;
}

static int save_state(const char *path, const rf_state_entry *entries, size_t count) {
	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append(&b, "# name\turl\tbytes\tsha256\tstatus\tfetched_at\terror\n", 48) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	for (size_t i = 0; i < count; i++) {
		const rf_state_entry *e = &entries[i];
		if (buf_append_fmt(&b, "%s\t%s\t%zu\t%s\t%ld\t%s\t%s\n", e->name, e->url, e->bytes, e->sha256, e->status,
		                   e->fetched_at, e->error) != 0) {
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
	if (*count < RF_MAX_ENTRIES) {
		snprintf(clocks[*count].host, sizeof(clocks[*count].host), "%s", host);
		clocks[*count].last_done_ms = 0;
		(*count)++;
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

// ---- HTTP GET via dlopen(libcurl) ------------------------------------------------------------

static int looks_like_html_block(const rf_resp *r) {
	if (r->content_type[0] && strcasestr(r->content_type, "text/html") != NULL) return 1;
	size_t avail = hw_buf_avail(&r->body);
	if (avail == 0) return 0;
	const char *p = (const char *)hw_buf_head(&r->body);
	while (avail > 0 && isspace((unsigned char)*p)) {
		p++;
		avail--;
	}
	if (avail >= 9 && strncasecmp(p, "<!doctype", 9) == 0) return 1;
	if (avail >= 5 && strncasecmp(p, "<html", 5) == 0) return 1;
	return 0;
}

static int perform_get(const char *url, const rf_config *cfg, rf_resp *resp, long *http_status, char *err,
                       size_t err_cap) {
	memset(resp, 0, sizeof(*resp));
	hw_buf_init(&resp->body);
	resp->retry_after_s = -1;
	*http_status = 0;
	err[0] = '\0';

	rf_curl *c = g_rf_curl.easy_init();
	if (!c) {
		snprintf(err, err_cap, "curl_easy_init failed");
		return -1;
	}
	rf_curl_slist *hdrs = NULL;
	hdrs = g_rf_curl.slist_append(hdrs, "Accept: application/json");

	g_rf_curl.easy_setopt(c, RF_CURLOPT_URL, url);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_USERAGENT, cfg->user_agent);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_HTTPHEADER, hdrs);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_ACCEPT_ENCODING, "");
	g_rf_curl.easy_setopt(c, RF_CURLOPT_FOLLOWLOCATION, 1L);
	g_rf_curl.easy_setopt(c, RF_CURLOPT_MAXREDIRS, 5L);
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
	}
	g_rf_curl.slist_free_all(hdrs);
	g_rf_curl.easy_cleanup(c);
	return (rc == 0) ? 0 : -1;
}

static uint64_t compute_backoff_ms(int delay_ms, int attempt, long retry_after_s) {
	if (retry_after_s > 0) {
		uint64_t ra_ms = (uint64_t)retry_after_s * 1000ULL;
		return (ra_ms > RF_MAX_RETRY_WAIT_MS) ? RF_MAX_RETRY_WAIT_MS : ra_ms;
	}
	uint64_t base = (uint64_t)(delay_ms > 1000 ? delay_ms : 1000);
	uint64_t shift = (attempt >= 0 && attempt < 6) ? (uint64_t)attempt : 5ULL;
	uint64_t ms = base << shift;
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
	snprintf(raw_dir, sizeof(raw_dir), "%s/raw", cfg->out_dir);
	snprintf(manifest_out, sizeof(manifest_out), "%s/manifest.json", cfg->out_dir);
	const char *state_path = cfg->state_path;
	if (!state_path) {
		snprintf(state_buf, sizeof(state_buf), "%s/state.tsv", cfg->out_dir);
		state_path = state_buf;
	}
	if (mkdir_p(raw_dir) != 0) {
		fprintf(stderr, "roblox-fetch: failed to create output directory '%s': %s\n", raw_dir, strerror(errno));
		free(items);
		return 1;
	}

	rf_state_entry *states = (rf_state_entry *)calloc(RF_MAX_ENTRIES, sizeof(*states));
	rf_host_clock *clocks = (rf_host_clock *)calloc(RF_MAX_ENTRIES, sizeof(*clocks));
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
	size_t total_bytes = 0;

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
		if (prev && prev->status >= 200 && prev->status < 300 && strcmp(prev->url, it->url) == 0 &&
		    file_exists_nonempty(raw_path)) {
			n_skipped++;
			total_bytes += prev->bytes;
			printf("name=%s status=%ld bytes=%zu ms=0 skipped=resume\n", it->name, prev->status, prev->bytes);
			fflush(stdout);
			continue;
		}

		uint64_t entry_start_ms = now_mono_ms();
		long status = 0;
		int succeeded = 0;
		int auth_skipped = 0;
		char err[128] = {0};
		rf_resp resp;
		memset(&resp, 0, sizeof(resp));
		hw_buf_init(&resp.body);

		for (int attempt = 0; attempt <= cfg->max_retries; attempt++) {
			uint64_t now = now_mono_ms();
			uint64_t wait_ms = 0;
			if (last_global_done_ms > 0) {
				uint64_t elapsed = now - last_global_done_ms;
				if (elapsed < (uint64_t)cfg->delay_ms) wait_ms = (uint64_t)cfg->delay_ms - elapsed;
			}
			uint64_t host_last = get_host_last_done(clocks, &clock_count, it->host);
			if (host_last > 0) {
				uint64_t elapsed = now - host_last;
				if (elapsed < (uint64_t)cfg->delay_ms) {
					uint64_t hw = (uint64_t)cfg->delay_ms - elapsed;
					if (hw > wait_ms) wait_ms = hw;
				}
			}
			sleep_ms(wait_ms);

			hw_buf_free(&resp.body);
			int curl_rc = perform_get(it->url, cfg, &resp, &status, err, sizeof(err));
			uint64_t done_ms = now_mono_ms();
			last_global_done_ms = done_ms;
			set_host_last_done(clocks, clock_count, it->host, done_ms);

			if (curl_rc == 0 && status >= 200 && status < 300) {
				if (looks_like_html_block(&resp)) {
					snprintf(err, sizeof(err), "html_block_page (content-type: %.80s)",
					         resp.content_type[0] ? resp.content_type : "unknown");
					break;
				}
				succeeded = 1;
				break;
			}
			if (curl_rc == 0 && (status == 401 || status == 403)) {
				snprintf(err, sizeof(err), "auth_or_forbidden");
				auth_skipped = 1;
				break;
			}
			int retryable = (curl_rc != 0) || status == 429 || (status >= 500 && status <= 599);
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
			if (status == 429 && resp.retry_after_s > 60) {
				snprintf(err, sizeof(err), "rate_limited retry_after=%lds (>60s cap)", resp.retry_after_s);
				break;
			}
			uint64_t backoff_ms = compute_backoff_ms(cfg->delay_ms, attempt, resp.retry_after_s);
			sleep_ms(backoff_ms);
		}

		uint64_t elapsed_ms = now_mono_ms() - entry_start_ms;
		rf_state_entry st;
		memset(&st, 0, sizeof(st));
		snprintf(st.name, sizeof(st.name), "%s", it->name);
		snprintf(st.url, sizeof(st.url), "%s", it->url);
		st.status = status;
		iso8601_now(st.fetched_at, sizeof(st.fetched_at));

		if (succeeded) {
			const uint8_t *body = hw_buf_head(&resp.body);
			size_t blen = hw_buf_avail(&resp.body);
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
				printf("name=%s status=%ld bytes=%zu ms=%llu ok\n", it->name, status, blen,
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
		(void)save_state(state_path, states, state_count);
	}

	if (save_manifest_json(manifest_out, states, state_count) != 0) {
		fprintf(stderr, "roblox-fetch: failed to write '%s': %s\n", manifest_out, strerror(errno));
		free(items);
		free(states);
		free(clocks);
		return 1;
	}

	uint64_t total_ms = now_mono_ms() - run_start_ms;
	printf("totals: ok=%zu skipped=%zu auth_skipped=%zu failed=%zu bytes=%zu elapsed_ms=%llu\n", n_ok, n_skipped,
	       n_auth, n_failed, total_bytes, (unsigned long long)total_ms);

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
	        "  -h, --help            show this help\n",
	        RF_DEFAULT_OUT_DIR, RF_MIN_DELAY_MS, RF_DEFAULT_MAX_RETRIES, RF_DEFAULT_TIMEOUT_MS);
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
		} else if (strcmp(argv[i], "--delay-ms") == 0 && i + 1 < argc) {
			cfg.delay_ms = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--max-retries") == 0 && i + 1 < argc) {
			cfg.max_retries = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
			cfg.timeout_ms = atoi(argv[++i]);
		} else {
			fprintf(stderr, "roblox-fetch: unknown or incomplete option '%s'\n", argv[i]);
			print_usage(stderr);
			return 2;
		}
	}
	if (!cfg.manifest_path) {
		fprintf(stderr, "roblox-fetch: --manifest is required\n");
		print_usage(stderr);
		return 2;
	}
	if (cfg.delay_ms < RF_MIN_DELAY_MS) cfg.delay_ms = RF_MIN_DELAY_MS;
	if (cfg.max_retries < 0) cfg.max_retries = 0;
	if (cfg.max_retries > 8) cfg.max_retries = 8;
	if (cfg.timeout_ms < 1000) cfg.timeout_ms = 1000;

	return run_harvest(&cfg);
}
