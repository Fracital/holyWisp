/*
 * src/mcp/hw_ci_ghapp.c - GitHub App integration for holywisp ci.
 *
 * Uses optional OpenSSL (HW_HAVE_OPENSSL) for RS256 App JWT signing and runtime
 * dlopen(libcurl.so.4) for GitHub REST API calls, keeping the core tree free of
 * mandatory third-party dependencies.
 */
#include "holywisp/ci_ghapp.h"
#include "holywisp/sha256.h"

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#ifdef HW_HAVE_OPENSSL
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#endif

// ---- Constants & runtime libcurl ABI -----------------------------------------------------------

#define GHAPP_API_BASE    "https://api.github.com"
#define GHAPP_MAX_CACHE   32
#define GHAPP_MAX_BODY    (256 * 1024)
#define GHAPP_MAX_PEM     (32 * 1024)
#define GHAPP_USER_AGENT  "holywisp-ci-ghapp/1.0"
#define GHAPP_ACCEPT_HDR  "Accept: application/vnd.github+json"
#define GHAPP_VERSION_HDR "X-GitHub-Api-Version: 2022-11-28"

typedef void ghapp_curl;
typedef struct ghapp_curl_slist ghapp_curl_slist;
typedef size_t (*ghapp_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	GHAPP_CURLE_OK = 0,
	GHAPP_CURLOPT_URL = 10002,
	GHAPP_CURLOPT_WRITEDATA = 10001,
	GHAPP_CURLOPT_POSTFIELDS = 10015,
	GHAPP_CURLOPT_HTTPHEADER = 10023,
	GHAPP_CURLOPT_USERAGENT = 10018,
	GHAPP_CURLOPT_CUSTOMREQUEST = 10036,
	GHAPP_CURLOPT_WRITEFUNCTION = 20011,
	GHAPP_CURLOPT_TIMEOUT = 13,
	GHAPP_CURLOPT_POST = 47,
	GHAPP_CURLOPT_POSTFIELDSIZE = 60,
	GHAPP_CURLINFO_RESPONSE_CODE = 0x200002,
};

typedef struct ghapp_curl_api {
	void *handle;
	int loaded;
	int (*global_init)(long flags);
	ghapp_curl *(*easy_init)(void);
	void (*easy_cleanup)(ghapp_curl *c);
	int (*easy_setopt)(ghapp_curl *c, int opt, ...);
	int (*easy_perform)(ghapp_curl *c);
	int (*easy_getinfo)(ghapp_curl *c, int info, ...);
	ghapp_curl_slist *(*slist_append)(ghapp_curl_slist *list, const char *s);
	void (*slist_free_all)(ghapp_curl_slist *list);
} ghapp_curl_api;

static pthread_once_t g_curl_once = PTHREAD_ONCE_INIT;
static ghapp_curl_api g_curl;

static void curl_load_once(void) {
	static const char *const libs[] = {"libcurl.so.4", "libcurl.so", NULL};
	void *h = NULL;
	for (int i = 0; libs[i]; i++) {
		h = dlopen(libs[i], RTLD_LAZY | RTLD_LOCAL);
		if (h) break;
	}
	if (!h) return;
#define LOAD_SYM(field, sym)                    \
	do {                                        \
		void *fn = dlsym(h, #sym);              \
		if (!fn) {                              \
			dlclose(h);                         \
			return;                             \
		}                                       \
		memcpy(&g_curl.field, &fn, sizeof(fn)); \
	} while (0)
	LOAD_SYM(global_init, curl_global_init);
	LOAD_SYM(easy_init, curl_easy_init);
	LOAD_SYM(easy_cleanup, curl_easy_cleanup);
	LOAD_SYM(easy_setopt, curl_easy_setopt);
	LOAD_SYM(easy_perform, curl_easy_perform);
	LOAD_SYM(easy_getinfo, curl_easy_getinfo);
	LOAD_SYM(slist_append, curl_slist_append);
	LOAD_SYM(slist_free_all, curl_slist_free_all);
#undef LOAD_SYM
	g_curl.handle = h;
	(void)g_curl.global_init(3L);
	g_curl.loaded = 1;
}

int hw_ci_ghapp_curl_ready(void) {
	pthread_once(&g_curl_once, curl_load_once);
	return g_curl.loaded == 1;
}

// ---- Token cache (mutex-protected) -------------------------------------------------------------

#define GHAPP_MAX_TOKEN 1024

typedef struct ghapp_token_entry {
	uint64_t installation_id;
	char token[GHAPP_MAX_TOKEN];
	long long expires_at;
} ghapp_token_entry;

static pthread_mutex_t g_cache_mu = PTHREAD_MUTEX_INITIALIZER;
static ghapp_token_entry g_token_cache[GHAPP_MAX_CACHE];

void hw_ci_ghapp_clear_token_cache(void) {
	pthread_mutex_lock(&g_cache_mu);
	memset(g_token_cache, 0, sizeof(g_token_cache));
	pthread_mutex_unlock(&g_cache_mu);
}

// ---- Small string, JSON, base64url, and security helpers ---------------------------------------

static int ct_equal_len(const char *a, const char *b, size_t len) {
	unsigned char diff = 0;
	for (size_t i = 0; i < len; i++) {
		diff |= (unsigned char)(a[i] ^ b[i]);
	}
	return diff == 0;
}

static int ct_equal(const char *a, const char *b) {
	if (!a || !b) return 0;
	size_t la = strlen(a);
	size_t lb = strlen(b);
	if (la == 0 || la != lb) return 0;
	return ct_equal_len(a, b, la);
}

#ifdef HW_HAVE_OPENSSL
static int b64url_encode(const uint8_t *src, size_t src_len, char *out, size_t out_cap) {
	static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	size_t pos = 0;
	for (size_t i = 0; i < src_len; i += 3) {
		uint32_t v = ((uint32_t)src[i]) << 16;
		int rem = (int)(src_len - i);
		if (rem > 1) v |= ((uint32_t)src[i + 1]) << 8;
		if (rem > 2) v |= (uint32_t)src[i + 2];
		if (pos + 4 >= out_cap) return -1;
		out[pos++] = tbl[(v >> 18) & 63];
		out[pos++] = tbl[(v >> 12) & 63];
		if (rem > 1) out[pos++] = tbl[(v >> 6) & 63];
		if (rem > 2) out[pos++] = tbl[v & 63];
	}
	if (pos >= out_cap) return -1;
	out[pos] = '\0';
	return (int)pos;
}
#endif

static int json_escape_impl(const char *src, char *out, size_t cap, int trunc) {
	if (!out || cap == 0) return -1;
	if (!src) {
		out[0] = '\0';
		return 0;
	}
	static const char hex[] = "0123456789abcdef";
	size_t o = 0;
	const unsigned char *p = (const unsigned char *)src;
	const unsigned char *start = p;
	for (; *p; p++) {
		unsigned char c = *p;
		const char *rep = NULL;
		size_t rl = 0;
		char ubuf[7];
		if (c == '"') {
			rep = "\\\"";
			rl = 2;
		} else if (c == '\\') {
			rep = "\\\\";
			rl = 2;
		} else if (c == '\n') {
			rep = "\\n";
			rl = 2;
		} else if (c == '\r') {
			rep = "\\r";
			rl = 2;
		} else if (c == '\t') {
			rep = "\\t";
			rl = 2;
		} else if (c < 0x20) {
			ubuf[0] = '\\';
			ubuf[1] = 'u';
			ubuf[2] = '0';
			ubuf[3] = '0';
			ubuf[4] = hex[c >> 4];
			ubuf[5] = hex[c & 0x0f];
			rep = ubuf;
			rl = 6;
		}
		if (rep) {
			size_t run = (size_t)(p - start);
			if (run > 0) {
				if (o + run >= cap) {
					if (!trunc) return -1;
					size_t take = cap - 1 - o;
					if (take > 0) {
						memcpy(out + o, start, take);
						o += take;
					}
					out[o] = '\0';
					return (int)o;
				}
				memcpy(out + o, start, run);
				o += run;
			}
			if (o + rl >= cap) {
				if (!trunc) return -1;
				out[o] = '\0';
				return (int)o;
			}
			memcpy(out + o, rep, rl);
			o += rl;
			start = p + 1;
		}
	}
	size_t tail = (size_t)(p - start);
	if (tail > 0) {
		if (o + tail >= cap) {
			if (!trunc) return -1;
			tail = cap - 1 - o;
		}
		if (tail > 0) {
			memcpy(out + o, start, tail);
			o += tail;
		}
	}
	out[o] = '\0';
	return (int)o;
}

static int json_escape(const char *src, char *out, size_t cap) {
	return json_escape_impl(src, out, cap, 0);
}

static int json_escape_trunc(const char *src, char *out, size_t cap) {
	return json_escape_impl(src, out, cap, 1);
}

static int html_escape(const char *src, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	if (!src) {
		out[0] = '\0';
		return 0;
	}
	size_t o = 0;
	const char *p = src;
	const char *start = p;
	for (; *p; p++) {
		const char *rep = NULL;
		size_t rl = 0;
		switch (*p) {
		case '&':
			rep = "&amp;";
			rl = 5;
			break;
		case '<':
			rep = "&lt;";
			rl = 4;
			break;
		case '>':
			rep = "&gt;";
			rl = 4;
			break;
		case '"':
			rep = "&quot;";
			rl = 6;
			break;
		case '\'':
			rep = "&#39;";
			rl = 5;
			break;
		default:
			break;
		}
		if (rep) {
			size_t run = (size_t)(p - start);
			if (o + run + rl >= cap) return -1;
			if (run > 0) {
				memcpy(out + o, start, run);
				o += run;
			}
			memcpy(out + o, rep, rl);
			o += rl;
			start = p + 1;
		}
	}
	size_t tail = (size_t)(p - start);
	if (o + tail >= cap) return -1;
	if (tail > 0) {
		memcpy(out + o, start, tail);
		o += tail;
	}
	out[o] = '\0';
	return (int)o;
}

static const char *json_find_value(const char *json, const char *key) {
	if (!json || !key || !key[0]) return NULL;
	size_t klen = strlen(key);
	if (klen + 3 > 160) return NULL;
	char pat[160];
	pat[0] = '"';
	memcpy(pat + 1, key, klen);
	pat[klen + 1] = '"';
	pat[klen + 2] = '\0';
	size_t plen = klen + 2;
	const char *p = json;
	while ((p = strstr(p, pat)) != NULL) {
		const char *after = p + plen;
		while (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n') after++;
		if (*after == ':') {
			after++;
			while (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n') after++;
			return after;
		}
		p += plen;
	}
	return NULL;
}

static int is_valid_sha40(const char *s) {
	if (!s || strlen(s) != 40) return 0;
	for (int i = 0; i < 40; i++) {
		if (!isxdigit((unsigned char)s[i])) return 0;
	}
	return 1;
}

static const char *json_object_end(const char *open_brace) {
	if (!open_brace || *open_brace != '{') return NULL;
	int depth = 0;
	int in_str = 0;
	for (const char *p = open_brace; *p; p++) {
		if (in_str) {
			if (*p == '\\' && p[1]) {
				p++;
			} else if (*p == '"') {
				in_str = 0;
			}
			continue;
		}
		if (*p == '"') {
			in_str = 1;
		} else if (*p == '{') {
			depth++;
		} else if (*p == '}') {
			depth--;
			if (depth == 0) return p;
		}
	}
	return NULL;
}

static int json_get_str(const char *json, const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	const char *v = json_find_value(json, key);
	if (!v || *v != '"') return 0;
	v++;
	size_t o = 0;
	while (*v && *v != '"') {
		if (*v == '\\' && v[1]) {
			v++;
			char ch = *v;
			if (ch == 'n')
				ch = '\n';
			else if (ch == 'r')
				ch = '\r';
			else if (ch == 't')
				ch = '\t';
			if (o + 1 < cap) out[o++] = ch;
		} else {
			if (o + 1 < cap) out[o++] = *v;
		}
		v++;
	}
	out[o] = '\0';
	return 1;
}

static int json_get_u64(const char *json, const char *key, uint64_t *out) {
	if (!out) return 0;
	*out = 0;
	const char *v = json_find_value(json, key);
	if (!v || !isdigit((unsigned char)*v)) return 0;
	char *end = NULL;
	unsigned long long val = strtoull(v, &end, 10);
	if (end == v) return 0;
	*out = (uint64_t)val;
	return 1;
}

static void redact_substr(char *buf, const char *needle) {
	if (!buf || !needle || !needle[0]) return;
	size_t nlen = strlen(needle);
	if (nlen < 6) return;
	static const char mask[] = "[REDACTED]";
	size_t mlen = sizeof(mask) - 1;
	char *p = buf;
	while ((p = strstr(p, needle)) != NULL) {
		if (nlen >= mlen) {
			memcpy(p, mask, mlen);
			memmove(p + mlen, p + nlen, strlen(p + nlen) + 1);
			p += mlen;
		} else {
			memset(p, '*', nlen);
			p += nlen;
		}
	}
}

static void redact_gh_prefixes(char *buf) {
	static const struct {
		const char *s;
		size_t len;
	} prefixes[] = {
	    {"ghp_", 4}, {"gho_", 4}, {"ghu_", 4}, {"ghs_", 4}, {"ghr_", 4}, {"github_pat_", 11},
	};
	for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
		size_t plen = prefixes[i].len;
		char *p = buf;
		while ((p = strstr(p, prefixes[i].s)) != NULL) {
			char *e = p + plen;
			while (isalnum((unsigned char)*e) || *e == '_') e++;
			size_t span = (size_t)(e - p);
			if (span > plen + 4) {
				memset(p, '*', span);
			}
			p = e;
		}
	}
}

void hw_ci_ghapp_redact(char *buf, const hw_ci_ghapp_cfg *cfg) {
	if (!buf || !buf[0]) return;
	if (cfg && cfg->webhook_secret[0]) redact_substr(buf, cfg->webhook_secret);
	pthread_mutex_lock(&g_cache_mu);
	for (int i = 0; i < GHAPP_MAX_CACHE; i++) {
		if (g_token_cache[i].token[0]) redact_substr(buf, g_token_cache[i].token);
	}
	pthread_mutex_unlock(&g_cache_mu);
	redact_gh_prefixes(buf);
}

// ---- Filesystem helpers (0600 credential storage) ----------------------------------------------

static int default_config_dir(char *out, size_t cap) {
	const char *home = getenv("HOME");
	if (!home || !home[0]) return -1;
	int n = snprintf(out, cap, "%s/.config/holywisp-ci", home);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

static int mkdir_p_0700(const char *path) {
	char tmp[512];
	int n = snprintf(tmp, sizeof(tmp), "%s", path);
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0700);
			*p = '/';
		}
	}
	if (mkdir(tmp, 0700) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int write_file_0600(const char *path, const void *data, size_t len) {
	char tmp[560];
	int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) return -1;
	(void)fchmod(fd, 0600);
	const uint8_t *p = (const uint8_t *)data;
	size_t left = len;
	while (left > 0) {
		ssize_t w = write(fd, p, left);
		if (w <= 0) {
			if (w < 0 && errno == EINTR) continue;
			close(fd);
			unlink(tmp);
			return -1;
		}
		p += (size_t)w;
		left -= (size_t)w;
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

static int read_file_all(const char *path, char *out, size_t cap, size_t *out_len) {
	int fd = open(path, O_RDONLY);
	if (fd < 0) return -1;
	size_t total = 0;
	while (total + 1 < cap) {
		ssize_t r = read(fd, out + total, cap - 1 - total);
		if (r < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		if (r == 0) break;
		total += (size_t)r;
	}
	if (total + 1 == cap) {
		char extra;
		ssize_t r;
		do {
			r = read(fd, &extra, 1);
		} while (r < 0 && errno == EINTR);
		if (r != 0) {
			close(fd);
			return -1;
		}
	}
	close(fd);
	out[total] = '\0';
	if (out_len) *out_len = total;
	return 0;
}

// ---- Config load / save ------------------------------------------------------------------------

int hw_ci_ghapp_cfg_init(hw_ci_ghapp_cfg *cfg, const char *config_dir) {
	if (!cfg) return -1;
	memset(cfg, 0, sizeof(*cfg));
	if (config_dir && config_dir[0]) {
		snprintf(cfg->config_dir, sizeof(cfg->config_dir), "%s", config_dir);
	} else if (default_config_dir(cfg->config_dir, sizeof(cfg->config_dir)) != 0) {
		return -1;
	}
	snprintf(cfg->public_url, sizeof(cfg->public_url), "%s", HW_CI_GHAPP_DEFAULT_PUBLIC_URL);
	snprintf(cfg->pem_path, sizeof(cfg->pem_path), "%.500s/ghapp.pem", cfg->config_dir);
	return 0;
}

int hw_ci_ghapp_cfg_load(hw_ci_ghapp_cfg *cfg, const char *config_dir) {
	if (hw_ci_ghapp_cfg_init(cfg, config_dir) != 0) return -1;
	char env_path[560];
	snprintf(env_path, sizeof(env_path), "%s/ghapp.env", cfg->config_dir);
	FILE *f = fopen(env_path, "r");
	if (!f) return -1;
	char line[1024];
	while (fgets(line, sizeof(line), f)) {
		char *eq = strchr(line, '=');
		if (!eq || line[0] == '#') continue;
		*eq = '\0';
		char *val = eq + 1;
		size_t vl = strlen(val);
		while (vl > 0 && (val[vl - 1] == '\n' || val[vl - 1] == '\r')) val[--vl] = '\0';
		if (strcmp(line, "HW_CI_GH_APP_ID") == 0) {
			cfg->app_id = strtoull(val, NULL, 10);
		} else if (strcmp(line, "HW_CI_GH_APP_SLUG") == 0) {
			snprintf(cfg->app_slug, sizeof(cfg->app_slug), "%s", val);
		} else if (strcmp(line, "HW_CI_PUBLIC_URL") == 0 && val[0]) {
			snprintf(cfg->public_url, sizeof(cfg->public_url), "%s", val);
		} else if (strcmp(line, "HW_CI_WEBHOOK_SECRET") == 0) {
			snprintf(cfg->webhook_secret, sizeof(cfg->webhook_secret), "%s", val);
		} else if (strcmp(line, "HW_CI_GH_APP_KEY_PATH") == 0 && val[0]) {
			snprintf(cfg->pem_path, sizeof(cfg->pem_path), "%s", val);
		}
	}
	fclose(f);
	if (cfg->app_id > 0 && strlen(cfg->webhook_secret) >= HW_CI_GHAPP_MIN_SECRET_LEN &&
	    access(cfg->pem_path, R_OK) == 0) {
		cfg->configured = 1;
		return 0;
	}
	return -1;
}

int hw_ci_ghapp_save_manifest_result(const char *config_dir, uint64_t app_id, const char *app_slug,
                                     const char *public_url, const char *webhook_secret, const char *pem,
                                     hw_ci_ghapp_cfg *out_cfg) {
	if (app_id == 0 || !webhook_secret || strlen(webhook_secret) < HW_CI_GHAPP_MIN_SECRET_LEN || !pem || !pem[0]) {
		return -1;
	}
	hw_ci_ghapp_cfg tmp;
	if (hw_ci_ghapp_cfg_init(&tmp, config_dir) != 0) return -1;
	if (mkdir_p_0700(tmp.config_dir) != 0) return -1;

	if (public_url && public_url[0]) {
		snprintf(tmp.public_url, sizeof(tmp.public_url), "%s", public_url);
	}
	tmp.app_id = app_id;
	snprintf(tmp.app_slug, sizeof(tmp.app_slug), "%s", app_slug ? app_slug : "");
	snprintf(tmp.webhook_secret, sizeof(tmp.webhook_secret), "%s", webhook_secret);

	if (write_file_0600(tmp.pem_path, pem, strlen(pem)) != 0) return -1;

	char env_buf[2048];
	int n = snprintf(env_buf, sizeof(env_buf),
	                 "HW_CI_GH_APP_ID=%llu\n"
	                 "HW_CI_GH_APP_SLUG=%s\n"
	                 "HW_CI_PUBLIC_URL=%s\n"
	                 "HW_CI_WEBHOOK_SECRET=%s\n"
	                 "HW_CI_GH_APP_KEY_PATH=%s\n",
	                 (unsigned long long)tmp.app_id, tmp.app_slug, tmp.public_url, tmp.webhook_secret, tmp.pem_path);
	if (n <= 0 || (size_t)n >= sizeof(env_buf)) return -1;

	char env_path[560];
	snprintf(env_path, sizeof(env_path), "%s/ghapp.env", tmp.config_dir);
	if (write_file_0600(env_path, env_buf, (size_t)n) != 0) return -1;

	tmp.configured = 1;
	if (out_cfg) *out_cfg = tmp;
	return 0;
}

// ---- Manifest JSON & setup HTML ----------------------------------------------------------------

int hw_ci_ghapp_manifest_json(const char *app_name, const char *public_url, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	const char *name = (app_name && app_name[0]) ? app_name : HW_CI_GHAPP_DEFAULT_NAME;
	const char *url = (public_url && public_url[0]) ? public_url : HW_CI_GHAPP_DEFAULT_PUBLIC_URL;
	char esc_name[256];
	char esc_url[512];
	if (json_escape(name, esc_name, sizeof(esc_name)) < 0 || json_escape(url, esc_url, sizeof(esc_url)) < 0) {
		return -1;
	}
	int n = snprintf(out, cap,
	                 "{"
	                 "\"name\":\"%s\","
	                 "\"url\":\"%s\","
	                 "\"hook_attributes\":{\"url\":\"%s/webhook/github\",\"active\":true},"
	                 "\"redirect_url\":\"%s/github/app/callback\","
	                 "\"public\":false,"
	                 "\"default_permissions\":{"
	                 "\"checks\":\"write\","
	                 "\"statuses\":\"write\","
	                 "\"contents\":\"write\","
	                 "\"pull_requests\":\"write\","
	                 "\"issues\":\"write\","
	                 "\"actions\":\"write\","
	                 "\"deployments\":\"write\","
	                 "\"metadata\":\"read\""
	                 "},"
	                 "\"default_events\":["
	                 "\"push\","
	                 "\"pull_request\","
	                 "\"check_suite\","
	                 "\"check_run\","
	                 "\"issue_comment\","
	                 "\"commit_comment\""
	                 "]"
	                 "}",
	                 esc_name, esc_url, esc_url, esc_url);
	return (n > 0 && (size_t)n < cap) ? n : -1;
}

int hw_ci_ghapp_setup_html_org(const char *app_name, const char *public_url, const char *org, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	char manifest[2048];
	char esc_manifest[4096];
	char action_url[512];
	if (hw_ci_ghapp_manifest_json(app_name, public_url, manifest, sizeof(manifest)) < 0) return -1;
	if (html_escape(manifest, esc_manifest, sizeof(esc_manifest)) < 0) return -1;
	if (org && org[0] && strcmp(org, "personal") != 0) {
		char esc_org[160];
		if (html_escape(org, esc_org, sizeof(esc_org)) < 0) return -1;
		snprintf(action_url, sizeof(action_url), "https://github.com/organizations/%s/settings/apps/new", esc_org);
	} else {
		snprintf(action_url, sizeof(action_url), "https://github.com/settings/apps/new");
	}
	int n = snprintf(out, cap,
	                 "<!doctype html><html><head><meta charset=\"utf-8\">"
	                 "<title>Install holywisp-ci GitHub App</title></head>"
	                 "<body>"
	                 "<form id=\"ghapp-form\" action=\"%s\" method=\"post\">"
	                 "<input type=\"hidden\" name=\"manifest\" value=\"%s\">"
	                 "<button type=\"submit\">Create GitHub App</button>"
	                 "</form>"
	                 "<script>document.getElementById('ghapp-form').submit();</script>"
	                 "</body></html>\n",
	                 action_url, esc_manifest);
	return (n > 0 && (size_t)n < cap) ? n : -1;
}

int hw_ci_ghapp_setup_html(const char *app_name, const char *public_url, char *out, size_t cap) {
	return hw_ci_ghapp_setup_html_org(app_name, public_url, NULL, out, cap);
}

// ---- Runtime HTTP client (dlopen libcurl) ------------------------------------------------------

typedef struct ghapp_http_buf {
	char *data;
	size_t len;
	size_t cap;
} ghapp_http_buf;

static size_t curl_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
	ghapp_http_buf *b = (ghapp_http_buf *)userdata;
	size_t add = size * nmemb;
	if (!b || !b->data) return 0;
	if (b->len + add >= b->cap) {
		add = (b->cap > b->len + 1) ? (b->cap - b->len - 1) : 0;
	}
	if (add > 0) {
		memcpy(b->data + b->len, ptr, add);
		b->len += add;
		b->data[b->len] = '\0';
	}
	return size * nmemb;
}

static int ghapp_http_json(const char *method, const char *url, const char *bearer, const char *body, char *resp_buf,
                           size_t resp_cap, long *http_code_out) {
	if (!hw_ci_ghapp_curl_ready()) return -1;
	ghapp_curl *c = g_curl.easy_init();
	if (!c) return -1;
	ghapp_http_buf hb = {.data = resp_buf, .len = 0, .cap = resp_cap};
	if (resp_buf && resp_cap > 0) resp_buf[0] = '\0';

	ghapp_curl_slist *hdrs = NULL;
	hdrs = g_curl.slist_append(hdrs, GHAPP_ACCEPT_HDR);
	hdrs = g_curl.slist_append(hdrs, GHAPP_VERSION_HDR);
	hdrs = g_curl.slist_append(hdrs, "Content-Type: application/json");
	char auth_hdr[2304];
	if (bearer && bearer[0]) {
		snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", bearer);
		hdrs = g_curl.slist_append(hdrs, auth_hdr);
	}

	g_curl.easy_setopt(c, GHAPP_CURLOPT_URL, url);
	g_curl.easy_setopt(c, GHAPP_CURLOPT_USERAGENT, GHAPP_USER_AGENT);
	g_curl.easy_setopt(c, GHAPP_CURLOPT_HTTPHEADER, hdrs);
	g_curl.easy_setopt(c, GHAPP_CURLOPT_TIMEOUT, 15L);
	g_curl.easy_setopt(c, GHAPP_CURLOPT_CUSTOMREQUEST, method);
	if (body) {
		g_curl.easy_setopt(c, GHAPP_CURLOPT_POSTFIELDS, body);
		g_curl.easy_setopt(c, GHAPP_CURLOPT_POSTFIELDSIZE, (long)strlen(body));
	}
	if (resp_buf && resp_cap > 0) {
		g_curl.easy_setopt(c, GHAPP_CURLOPT_WRITEFUNCTION, curl_write_cb);
		g_curl.easy_setopt(c, GHAPP_CURLOPT_WRITEDATA, &hb);
	}

	int rc = g_curl.easy_perform(c);
	long code = 0;
	if (rc == GHAPP_CURLE_OK) {
		g_curl.easy_getinfo(c, GHAPP_CURLINFO_RESPONSE_CODE, &code);
	}
	if (http_code_out) *http_code_out = code;
	g_curl.slist_free_all(hdrs);
	g_curl.easy_cleanup(c);
	return (rc == GHAPP_CURLE_OK) ? 0 : -1;
}

int hw_ci_ghapp_exchange_manifest(const char *code, const char *config_dir, const char *public_url,
                                  hw_ci_ghapp_cfg *out_cfg, char *err_buf, size_t err_cap) {
	if (!code || !code[0]) {
		if (err_buf && err_cap) snprintf(err_buf, err_cap, "missing manifest code");
		return -1;
	}
	char url[512];
	int un = snprintf(url, sizeof(url), "%s/app-manifests/%s/conversions", GHAPP_API_BASE, code);
	if (un <= 0 || (size_t)un >= sizeof(url)) return -1;

	char *resp = calloc(1, GHAPP_MAX_BODY);
	char *pem = calloc(1, GHAPP_MAX_PEM);
	if (!resp || !pem) {
		free(resp);
		free(pem);
		return -1;
	}
	long http_code = 0;
	int rc = ghapp_http_json("POST", url, NULL, "", resp, GHAPP_MAX_BODY, &http_code);
	if (rc != 0 || http_code < 200 || http_code >= 300) {
		if (err_buf && err_cap) snprintf(err_buf, err_cap, "manifest conversion HTTP %ld", http_code);
		free(resp);
		free(pem);
		return -1;
	}

	uint64_t app_id = 0;
	char slug[128] = "";
	char secret[256] = "";
	int ok = json_get_u64(resp, "id", &app_id) && json_get_str(resp, "webhook_secret", secret, sizeof(secret)) &&
	         json_get_str(resp, "pem", pem, GHAPP_MAX_PEM);
	(void)json_get_str(resp, "slug", slug, sizeof(slug));
	free(resp);
	if (!ok || app_id == 0 || strlen(secret) < HW_CI_GHAPP_MIN_SECRET_LEN || !pem[0]) {
		if (err_buf && err_cap) snprintf(err_buf, err_cap, "manifest response missing required credentials");
		free(pem);
		return -1;
	}
	int save_rc = hw_ci_ghapp_save_manifest_result(config_dir, app_id, slug, public_url, secret, pem, out_cfg);
	memset(pem, 0, GHAPP_MAX_PEM);
	memset(secret, 0, sizeof(secret));
	free(pem);
	if (save_rc != 0 && err_buf && err_cap) snprintf(err_buf, err_cap, "failed to persist ghapp credentials");
	return save_rc;
}

// ---- RS256 App JWT signing (HW_HAVE_OPENSSL) ---------------------------------------------------

int hw_ci_ghapp_sign_jwt_pem(uint64_t app_id, const char *pem_data, size_t pem_len, long long now_sec, char *out_jwt,
                             size_t out_cap) {
#ifdef HW_HAVE_OPENSSL
	if (app_id == 0 || !pem_data || pem_len == 0 || !out_jwt || out_cap < 128) return -1;
	char hdr_json[] = "{\"alg\":\"RS256\",\"typ\":\"JWT\"}";
	char pay_json[192];
	int pn = snprintf(pay_json, sizeof(pay_json), "{\"iat\":%lld,\"exp\":%lld,\"iss\":\"%llu\"}", now_sec - 60,
	                  now_sec + 540, (unsigned long long)app_id);
	if (pn <= 0 || (size_t)pn >= sizeof(pay_json)) return -1;

	char b64_hdr[128];
	char b64_pay[320];
	if (b64url_encode((const uint8_t *)hdr_json, strlen(hdr_json), b64_hdr, sizeof(b64_hdr)) < 0 ||
	    b64url_encode((const uint8_t *)pay_json, (size_t)pn, b64_pay, sizeof(b64_pay)) < 0) {
		return -1;
	}
	char signing_input[512];
	int sin = snprintf(signing_input, sizeof(signing_input), "%s.%s", b64_hdr, b64_pay);
	if (sin <= 0 || (size_t)sin >= sizeof(signing_input)) return -1;

	BIO *bio = BIO_new_mem_buf(pem_data, (int)pem_len);
	if (!bio) return -1;
	EVP_PKEY *pkey = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
	BIO_free(bio);
	if (!pkey) return -1;

	int ret = -1;
	uint8_t sig[1024];
	size_t sig_len = sizeof(sig);
	EVP_MD_CTX *mctx = EVP_MD_CTX_new();
	if (mctx && EVP_DigestSignInit(mctx, NULL, EVP_sha256(), NULL, pkey) == 1 &&
	    EVP_DigestSignUpdate(mctx, signing_input, (size_t)sin) == 1 && EVP_DigestSignFinal(mctx, sig, &sig_len) == 1) {
		char b64_sig[1536];
		if (b64url_encode(sig, sig_len, b64_sig, sizeof(b64_sig)) >= 0) {
			int jn = snprintf(out_jwt, out_cap, "%s.%s", signing_input, b64_sig);
			if (jn > 0 && (size_t)jn < out_cap) ret = 0;
		}
	}
	if (mctx) EVP_MD_CTX_free(mctx);
	EVP_PKEY_free(pkey);
	return ret;
#else
	(void)app_id;
	(void)pem_data;
	(void)pem_len;
	(void)now_sec;
	(void)out_jwt;
	(void)out_cap;
	return -1;
#endif
}

int hw_ci_ghapp_sign_jwt(const hw_ci_ghapp_cfg *cfg, long long now_sec, char *out_jwt, size_t out_cap) {
	if (!cfg || !cfg->configured || !cfg->pem_path[0]) return -1;
	char *pem = calloc(1, GHAPP_MAX_PEM);
	if (!pem) return -1;
	size_t pem_len = 0;
	int rc = -1;
	if (read_file_all(cfg->pem_path, pem, GHAPP_MAX_PEM, &pem_len) == 0 && pem_len > 0) {
		rc = hw_ci_ghapp_sign_jwt_pem(cfg->app_id, pem, pem_len, now_sec, out_jwt, out_cap);
	}
	memset(pem, 0, GHAPP_MAX_PEM);
	free(pem);
	return rc;
}

// ---- Webhook verification & parsing ------------------------------------------------------------

int hw_ci_ghapp_verify_webhook(const hw_ci_ghapp_cfg *cfg, const char *sig_header, const void *body, size_t body_len,
                               long long now_sec, long long delivery_ts_sec, long long max_age_sec) {
	if (!cfg || strlen(cfg->webhook_secret) < HW_CI_GHAPP_MIN_SECRET_LEN) return 0;
	if (!sig_header || strncmp(sig_header, "sha256=", 7) != 0) return 0;
	if (delivery_ts_sec > 0 && max_age_sec > 0) {
		long long diff = now_sec - delivery_ts_sec;
		if (diff < 0) diff = -diff;
		if (diff > max_age_sec) return 0;
	}
	uint8_t digest[HW_SHA256_LEN];
	hw_hmac_sha256((const uint8_t *)cfg->webhook_secret, strlen(cfg->webhook_secret), body ? body : "", body_len,
	               digest);
	static const char hex[] = "0123456789abcdef";
	char expected[7 + HW_SHA256_LEN * 2 + 1];
	memcpy(expected, "sha256=", 7);
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		expected[7 + i * 2] = hex[digest[i] >> 4];
		expected[7 + i * 2 + 1] = hex[digest[i] & 0x0f];
	}
	expected[7 + HW_SHA256_LEN * 2] = '\0';
	return ct_equal(expected, sig_header);
}

int hw_ci_ghapp_parse_webhook(const char *event, const char *body, hw_ci_ghapp_event *out) {
	if (!out) return HW_GHAPP_EVT_INVALID;
	memset(out, 0, sizeof(*out));
	if (!event || !body || !body[0]) {
		snprintf(out->reason, sizeof(out->reason), "empty payload");
		out->kind = HW_GHAPP_EVT_INVALID;
		return out->kind;
	}
	const char *inst_obj = strstr(body, "\"installation\"");
	if (inst_obj) (void)json_get_u64(inst_obj, "id", &out->installation_id);

	if (strcmp(event, "ping") == 0) {
		out->kind = HW_GHAPP_EVT_PING;
		return out->kind;
	}

	const char *repo_obj = strstr(body, "\"repository\"");
	if (!repo_obj || !json_get_str(repo_obj, "full_name", out->repo, sizeof(out->repo))) {
		snprintf(out->reason, sizeof(out->reason), "missing repository.full_name");
		out->kind = HW_GHAPP_EVT_INVALID;
		return out->kind;
	}
	(void)json_get_str(body, "action", out->action, sizeof(out->action));

	if (strcmp(event, "push") == 0) {
		char ref[192] = "";
		(void)json_get_str(body, "ref", ref, sizeof(ref));
		if (strncmp(ref, "refs/heads/", 11) == 0) {
			snprintf(out->branch, sizeof(out->branch), "%.127s", ref + 11);
		}
		(void)json_get_str(body, "after", out->sha, sizeof(out->sha));
		if (strcmp(out->sha, "0000000000000000000000000000000000000000") == 0) {
			out->kind = HW_GHAPP_EVT_IGNORE;
			return out->kind;
		}
		out->kind = HW_GHAPP_EVT_PUSH;
		return out->kind;
	}

	if (strcmp(event, "pull_request") == 0) {
		if (strcmp(out->action, "opened") != 0 && strcmp(out->action, "synchronize") != 0 &&
		    strcmp(out->action, "reopened") != 0) {
			out->kind = HW_GHAPP_EVT_IGNORE;
			return out->kind;
		}
		uint64_t pr_num = 0;
		const char *pr_obj = strstr(body, "\"pull_request\"");
		if (pr_obj && json_get_u64(pr_obj, "number", &pr_num) && pr_num > 0 && pr_num <= INT_MAX) {
			out->pr_number = (int)pr_num;
		} else if (json_get_u64(body, "number", &pr_num) && pr_num > 0 && pr_num <= INT_MAX) {
			out->pr_number = (int)pr_num;
		}
		const char *head_val = json_find_value(pr_obj ? pr_obj : body, "head");
		if (head_val && *head_val == '{') {
			const char *head_end = json_object_end(head_val);
			const char *sha_val = json_find_value(head_val, "sha");
			if (sha_val && (!head_end || sha_val < head_end)) {
				(void)json_get_str(head_val, "sha", out->sha, sizeof(out->sha));
			}
			const char *ref_val = json_find_value(head_val, "ref");
			if (ref_val && (!head_end || ref_val < head_end)) {
				(void)json_get_str(head_val, "ref", out->branch, sizeof(out->branch));
			}
			const char *head_repo_val = json_find_value(head_val, "repo");
			if (head_repo_val && (!head_end || head_repo_val < head_end) && *head_repo_val == '{') {
				const char *repo_end = json_object_end(head_repo_val);
				const char *fn_val = json_find_value(head_repo_val, "full_name");
				if (fn_val && (!repo_end || fn_val < repo_end)) {
					(void)json_get_str(head_repo_val, "full_name", out->head_repo, sizeof(out->head_repo));
				}
			}
		}
		out->is_fork = (!out->head_repo[0] || strcasecmp(out->head_repo, out->repo) != 0) ? 1 : 0;
		if (!is_valid_sha40(out->sha)) {
			snprintf(out->reason, sizeof(out->reason), "invalid PR sha");
			out->kind = HW_GHAPP_EVT_INVALID;
			return out->kind;
		}
		out->kind = HW_GHAPP_EVT_PR;
		return out->kind;
	}

	if (strcmp(event, "check_run") == 0) {
		if (strcmp(out->action, "rerequested") != 0 && strcmp(out->action, "requested_action") != 0) {
			out->kind = HW_GHAPP_EVT_IGNORE;
			return out->kind;
		}
		const char *cr = strstr(body, "\"check_run\"");
		if (cr) {
			(void)json_get_str(cr, "head_sha", out->sha, sizeof(out->sha));
			const char *cs = strstr(cr, "\"check_suite\"");
			if (cs) (void)json_get_str(cs, "head_branch", out->branch, sizeof(out->branch));
		}
		out->kind = HW_GHAPP_EVT_CHECK_RERUN;
		return out->kind;
	}

	if (strcmp(event, "check_suite") == 0) {
		if (strcmp(out->action, "rerequested") != 0) {
			out->kind = HW_GHAPP_EVT_IGNORE;
			return out->kind;
		}
		const char *cs = strstr(body, "\"check_suite\"");
		if (cs) {
			(void)json_get_str(cs, "head_sha", out->sha, sizeof(out->sha));
			(void)json_get_str(cs, "head_branch", out->branch, sizeof(out->branch));
		}
		out->kind = HW_GHAPP_EVT_CHECK_RERUN;
		return out->kind;
	}

	out->kind = HW_GHAPP_EVT_IGNORE;
	return out->kind;
}

// ---- Installation token cache & exchange -------------------------------------------------------

int hw_ci_ghapp_get_install_token(const hw_ci_ghapp_cfg *cfg, uint64_t installation_id, long long now_sec,
                                  char *out_token, size_t out_cap) {
	if (!cfg || !cfg->configured || installation_id == 0 || !out_token || out_cap == 0) return -1;

	pthread_mutex_lock(&g_cache_mu);
	for (int i = 0; i < GHAPP_MAX_CACHE; i++) {
		if (g_token_cache[i].installation_id == installation_id && g_token_cache[i].token[0] &&
		    g_token_cache[i].expires_at - now_sec > HW_CI_GHAPP_TOKEN_REFRESH_SEC) {
			snprintf(out_token, out_cap, "%s", g_token_cache[i].token);
			pthread_mutex_unlock(&g_cache_mu);
			return 0;
		}
	}
	pthread_mutex_unlock(&g_cache_mu);

	char jwt[2048];
	if (hw_ci_ghapp_sign_jwt(cfg, now_sec, jwt, sizeof(jwt)) != 0) return -1;

	char url[256];
	snprintf(url, sizeof(url), "%s/app/installations/%llu/access_tokens", GHAPP_API_BASE,
	         (unsigned long long)installation_id);
	char resp[8192];
	long http_code = 0;
	int rc = ghapp_http_json("POST", url, jwt, "{}", resp, sizeof(resp), &http_code);
	memset(jwt, 0, sizeof(jwt));
	if (rc != 0 || http_code < 200 || http_code >= 300) {
		fprintf(stderr, "[holywisp-ci] ghapp access_tokens failed: install=%llu http=%ld rc=%d\n",
		        (unsigned long long)installation_id, http_code, rc);
		return -1;
	}

	char tok[GHAPP_MAX_TOKEN] = "";
	if (!json_get_str(resp, "token", tok, sizeof(tok)) || !tok[0]) {
		fprintf(stderr, "[holywisp-ci] ghapp access_tokens response missing token: install=%llu\n",
		        (unsigned long long)installation_id);
		return -1;
	}

	// GitHub installation tokens live 1 hour.
	long long exp_at = now_sec + 3600;
	pthread_mutex_lock(&g_cache_mu);
	int slot = 0;
	long long oldest_exp = g_token_cache[0].expires_at;
	for (int i = 0; i < GHAPP_MAX_CACHE; i++) {
		if (g_token_cache[i].installation_id == installation_id || g_token_cache[i].installation_id == 0) {
			slot = i;
			break;
		}
		if (g_token_cache[i].expires_at < oldest_exp) {
			oldest_exp = g_token_cache[i].expires_at;
			slot = i;
		}
	}
	g_token_cache[slot].installation_id = installation_id;
	snprintf(g_token_cache[slot].token, sizeof(g_token_cache[slot].token), "%s", tok);
	g_token_cache[slot].expires_at = exp_at;
	pthread_mutex_unlock(&g_cache_mu);

	snprintf(out_token, out_cap, "%s", tok);
	memset(tok, 0, sizeof(tok));
	return 0;
}

// ---- Check Runs & Deployment Status ------------------------------------------------------------

int hw_ci_ghapp_format_check_run_json(const hw_ci_ghapp_cfg *cfg, const hw_ci_ghapp_check_run_req *req, char *out,
                                      size_t cap) {
	if (!req || !out || cap == 0) return -1;
	const char *name = (req->check_name && req->check_name[0]) ? req->check_name : HW_CI_GHAPP_DEFAULT_NAME;
	const char *status = (req->status && req->status[0]) ? req->status : "queued";

	char *safe_text = NULL;
	if (req->text && req->text[0]) {
		size_t tl = strlen(req->text);
		safe_text = calloc(1, tl + 1);
		if (!safe_text) return -1;
		memcpy(safe_text, req->text, tl + 1);
		hw_ci_ghapp_redact(safe_text, cfg);
	}

	char esc_name[256], esc_sha[128], esc_ext[256], esc_url[512], esc_concl[128];
	char esc_title[512], esc_summary[4096];
	if (json_escape(name, esc_name, sizeof(esc_name)) < 0 ||
	    json_escape(req->head_sha ? req->head_sha : "", esc_sha, sizeof(esc_sha)) < 0 ||
	    json_escape(req->external_id ? req->external_id : "", esc_ext, sizeof(esc_ext)) < 0 ||
	    json_escape(req->details_url ? req->details_url : "", esc_url, sizeof(esc_url)) < 0 ||
	    json_escape(req->conclusion ? req->conclusion : "", esc_concl, sizeof(esc_concl)) < 0 ||
	    json_escape(req->title ? req->title : name, esc_title, sizeof(esc_title)) < 0 ||
	    json_escape(req->summary ? req->summary : "", esc_summary, sizeof(esc_summary)) < 0) {
		free(safe_text);
		return -1;
	}

	char *esc_text = NULL;
	if (safe_text) {
		size_t ecap = strlen(safe_text) * 2 + 16;
		if (ecap > GHAPP_MAX_BODY) ecap = GHAPP_MAX_BODY;
		esc_text = calloc(1, ecap);
		if (!esc_text || json_escape_trunc(safe_text, esc_text, ecap) < 0) {
			free(safe_text);
			free(esc_text);
			return -1;
		}
	}

	int has_concl = (strcmp(status, "completed") == 0 && req->conclusion && req->conclusion[0]);
	int n = snprintf(out, cap,
	                 "{"
	                 "\"name\":\"%s\","
	                 "\"head_sha\":\"%s\","
	                 "\"external_id\":\"%s\","
	                 "\"status\":\"%s\""
	                 "%s%s%s"
	                 "%s%s%s"
	                 ",\"output\":{"
	                 "\"title\":\"%s\","
	                 "\"summary\":\"%s\""
	                 "%s%s%s"
	                 "}"
	                 "}",
	                 esc_name, esc_sha, esc_ext, status, has_concl ? ",\"conclusion\":\"" : "",
	                 has_concl ? esc_concl : "", has_concl ? "\"" : "", esc_url[0] ? ",\"details_url\":\"" : "",
	                 esc_url[0] ? esc_url : "", esc_url[0] ? "\"" : "", esc_title, esc_summary,
	                 esc_text ? ",\"text\":\"" : "", esc_text ? esc_text : "", esc_text ? "\"" : "");
	free(safe_text);
	free(esc_text);
	return (n > 0 && (size_t)n < cap) ? n : -1;
}

int hw_ci_ghapp_check_run_create(const hw_ci_ghapp_cfg *cfg, uint64_t installation_id, const char *repo_full_name,
                                 const hw_ci_ghapp_check_run_req *req, uint64_t *out_check_run_id) {
	if (!cfg || !cfg->configured || !repo_full_name || !repo_full_name[0] || !req) return -1;
	char token[GHAPP_MAX_TOKEN];
	if (hw_ci_ghapp_get_install_token(cfg, installation_id, (long long)time(NULL), token, sizeof(token)) != 0) {
		return -1;
	}
	char *body = calloc(1, GHAPP_MAX_BODY);
	char *resp = calloc(1, 32768);
	if (!body || !resp) {
		free(body);
		free(resp);
		memset(token, 0, sizeof(token));
		return -1;
	}
	int rc = -1;
	if (hw_ci_ghapp_format_check_run_json(cfg, req, body, GHAPP_MAX_BODY) >= 0) {
		char url[512];
		snprintf(url, sizeof(url), "%s/repos/%s/check-runs", GHAPP_API_BASE, repo_full_name);
		long code = 0;
		int hrc = ghapp_http_json("POST", url, token, body, resp, 32768, &code);
		if (hrc == 0 && code >= 200 && code < 300) {
			if (!out_check_run_id) {
				rc = 0;
			} else if (json_get_u64(resp, "id", out_check_run_id) && *out_check_run_id > 0) {
				rc = 0;
			}
		} else {
			fprintf(stderr, "[holywisp-ci] ghapp check_run_create failed: repo=%s http=%ld rc=%d\n", repo_full_name,
			        code, hrc);
		}
	}
	memset(token, 0, sizeof(token));
	free(body);
	free(resp);
	return rc;
}

int hw_ci_ghapp_check_run_update(const hw_ci_ghapp_cfg *cfg, uint64_t installation_id, const char *repo_full_name,
                                 uint64_t check_run_id, const hw_ci_ghapp_check_run_req *req) {
	if (!cfg || !cfg->configured || !repo_full_name || !repo_full_name[0] || check_run_id == 0 || !req) return -1;
	char token[GHAPP_MAX_TOKEN];
	if (hw_ci_ghapp_get_install_token(cfg, installation_id, (long long)time(NULL), token, sizeof(token)) != 0) {
		return -1;
	}
	char *body = calloc(1, GHAPP_MAX_BODY);
	char *resp = calloc(1, 16384);
	if (!body || !resp) {
		free(body);
		free(resp);
		memset(token, 0, sizeof(token));
		return -1;
	}
	int rc = -1;
	if (hw_ci_ghapp_format_check_run_json(cfg, req, body, GHAPP_MAX_BODY) >= 0) {
		char url[512];
		snprintf(url, sizeof(url), "%s/repos/%s/check-runs/%llu", GHAPP_API_BASE, repo_full_name,
		         (unsigned long long)check_run_id);
		long code = 0;
		int hrc = ghapp_http_json("PATCH", url, token, body, resp, 16384, &code);
		if (hrc == 0 && code >= 200 && code < 300) {
			rc = 0;
		} else {
			fprintf(stderr, "[holywisp-ci] ghapp check_run_update failed: repo=%s id=%llu http=%ld rc=%d\n",
			        repo_full_name, (unsigned long long)check_run_id, code, hrc);
		}
	}
	memset(token, 0, sizeof(token));
	free(body);
	free(resp);
	return rc;
}

int hw_ci_ghapp_deploy_status(const hw_ci_ghapp_cfg *cfg, uint64_t installation_id, const char *repo_full_name,
                              const char *head_sha, const char *state, const char *environment_url,
                              const char *log_url) {
	if (!environment_url || !environment_url[0]) return -1;
	if (!cfg || !cfg->configured || !repo_full_name || !head_sha || !state) return -1;

	char token[GHAPP_MAX_TOKEN];
	if (hw_ci_ghapp_get_install_token(cfg, installation_id, (long long)time(NULL), token, sizeof(token)) != 0) {
		return -1;
	}
	char esc_sha[128], esc_state[64], dep_body[512], dep_resp[8192], dep_url[512];
	if (json_escape(head_sha, esc_sha, sizeof(esc_sha)) < 0 || json_escape(state, esc_state, sizeof(esc_state)) < 0) {
		memset(token, 0, sizeof(token));
		return -1;
	}
	snprintf(dep_body, sizeof(dep_body), "{\"ref\":\"%s\",\"auto_merge\":false,\"required_contexts\":[]}", esc_sha);
	snprintf(dep_url, sizeof(dep_url), "%s/repos/%s/deployments", GHAPP_API_BASE, repo_full_name);

	long code = 0;
	int rc = -1;
	if (ghapp_http_json("POST", dep_url, token, dep_body, dep_resp, sizeof(dep_resp), &code) == 0 && code >= 200 &&
	    code < 300) {
		uint64_t dep_id = 0;
		if (json_get_u64(dep_resp, "id", &dep_id) && dep_id > 0) {
			char esc_env[512], esc_log[512], st_body[1280], st_url[512], st_resp[4096];
			if (json_escape(environment_url, esc_env, sizeof(esc_env)) >= 0 &&
			    json_escape(log_url ? log_url : "", esc_log, sizeof(esc_log)) >= 0) {
				snprintf(st_body, sizeof(st_body), "{\"state\":\"%s\",\"environment_url\":\"%s\",\"log_url\":\"%s\"}",
				         esc_state, esc_env, esc_log);
				snprintf(st_url, sizeof(st_url), "%s/repos/%s/deployments/%llu/statuses", GHAPP_API_BASE,
				         repo_full_name, (unsigned long long)dep_id);
				if (ghapp_http_json("POST", st_url, token, st_body, st_resp, sizeof(st_resp), &code) == 0 &&
				    code >= 200 && code < 300) {
					rc = 0;
				}
			}
		}
	}
	memset(token, 0, sizeof(token));
	return rc;
}
