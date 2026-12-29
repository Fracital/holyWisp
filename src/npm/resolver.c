/*
 * src/npm/resolver.c - Overrides-aware semver resolution using hw_semver_*,
 * abbreviated install-v1 packument fetches from https://pm.eli.gift/, and direct
 * GitHub codeload tarball resolution for github:/git+https: specs.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/npm_core.h"

#include <ctype.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HW_NPM_DEFAULT_REGISTRY  "https://pm.eli.gift/"
#define HW_NPM_UPSTREAM_REGISTRY "https://registry.npmjs.org/"
#define HW_NPM_INSTALL_ACCEPT    "application/vnd.npm.install-v1+json"

int hw_hnpm_normalize_registry_url(const char *raw, char *out, size_t out_cap);
int hw_hnpm_registry_host_key(const char *registry, char *out, size_t out_cap);
int hw_hnpm_resolve_github_spec(const char *spec, char *out_url, size_t out_cap);
int hw_hnpm_effective_range(const hw_semver_override *overrides, size_t noverrides, const char *pkg_name,
                            const char *req_range, char *out_range, size_t out_cap);
int hw_hnpm_pick_version(const char *pkg_name, const char *req_range, const hw_semver_override *overrides,
                         size_t noverrides, const char *const *versions, size_t nversions, size_t *out_idx);
int hw_hnpm_build_packument_url(const char *registry, const char *pkg_name, char *out_url, size_t out_cap);
int hw_hnpm_parse_pkg_spec(const char *spec, const char *default_registry, char *out_name, size_t name_cap,
                           char *out_version, size_t version_cap, char *out_registry, size_t reg_cap,
                           int *out_explicit_reg);
int hw_hnpm_build_search_url(const char *registry, const char *query, char *out_url, size_t out_cap);
typedef struct {
	char www_authenticate[256];
	char npm_notice[256];
	int otp_required;
} hw_hnpm_http_meta;

int hw_hnpm_http_request_ex(const char *method, const char *url, const char *content_type, const char *accept,
                            const char *auth_header, const char *otp, const uint8_t *body, size_t body_len,
                            uint8_t **out_body, size_t *out_len, long *out_status, hw_hnpm_http_meta *out_meta);
int hw_hnpm_http_request_auth(const char *method, const char *url, const char *content_type, const char *accept,
                              const char *auth_header, const char *otp, const uint8_t *body, size_t body_len,
                              uint8_t **out_body, size_t *out_len, long *out_status);
int hw_hnpm_http_get_auth(const char *url, const char *accept, const char *auth_header, const char *otp,
                          uint8_t **out_body, size_t *out_len, long *out_status);
int hw_hnpm_http_put_json_auth(const char *url, const char *auth_header, const char *otp, const uint8_t *body,
                               size_t body_len, uint8_t **out_resp, size_t *out_resp_len, long *out_status);
int hw_hnpm_http_request(const char *method, const char *url, const char *content_type, const char *accept,
                         const char *bearer, const uint8_t *body, size_t body_len, uint8_t **out_body, size_t *out_len,
                         long *out_status);
int hw_hnpm_http_get_accept(const char *url, const char *accept, const char *bearer, uint8_t **out_body,
                            size_t *out_len, long *out_status);
int hw_hnpm_http_put_json(const char *url, const char *bearer, const uint8_t *body, size_t body_len, uint8_t **out_resp,
                          size_t *out_resp_len, long *out_status);
int hw_hnpm_fetch_packument_catalog_first(const char *pkg_name, const char *bearer, uint8_t **out_body, size_t *out_len,
                                          long *out_status, int *out_from_catalog);

static int ascii_eq_ci(const char *a, const char *b) {
	if (!a || !b) return 0;
	while (*a && *b) {
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

/* Single canonical registry URL/alias normalizer (matches mcp/lib/npm_registry.mjs). */
int hw_hnpm_normalize_registry_url(const char *raw, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return -1;
	out[0] = '\0';
	const char *s = raw;
	if (!s || !s[0]) s = getenv("HW_NPM_REGISTRY");
	if (!s || !s[0]) s = "https://pm.eli.gift";

	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
	size_t len = strlen(s);
	while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) len--;
	if (len == 0) {
		s = "https://pm.eli.gift";
		len = strlen(s);
	}

	char tmp[512];
	if (len >= sizeof(tmp)) return -1;
	memcpy(tmp, s, len);
	tmp[len] = '\0';

	const char *resolved = tmp;
	if (ascii_eq_ci(tmp, "pm") || ascii_eq_ci(tmp, "pm.eli.gift")) {
		resolved = "https://pm.eli.gift";
	} else if (ascii_eq_ci(tmp, "npmjs") || ascii_eq_ci(tmp, "npmjs.org") || ascii_eq_ci(tmp, "registry.npmjs.org")) {
		resolved = "https://registry.npmjs.org";
	}

	size_t rlen = strlen(resolved);
	while (rlen > 0 && resolved[rlen - 1] == '/') rlen--;
	if (rlen == 0 || rlen >= out_cap) return -1;
	memcpy(out, resolved, rlen);
	out[rlen] = '\0';
	return 0;
}

/* Extract canonical lowercase npmrc host key ("//host[:port][/path]/"). */
int hw_hnpm_registry_host_key(const char *registry, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return -1;
	out[0] = '\0';
	char norm[512];
	if (hw_hnpm_normalize_registry_url(registry, norm, sizeof(norm)) != 0) return -1;

	const char *p = strstr(norm, "://");
	if (p) {
		p += 3;
	} else if (norm[0] == '/' && norm[1] == '/') {
		p = norm + 2;
	} else {
		p = norm;
	}
	if (!p[0]) return -1;

	/* Strip query/fragment if present. */
	size_t plen = strlen(p);
	for (size_t i = 0; i < plen; i++) {
		if (p[i] == '?' || p[i] == '#') {
			plen = i;
			break;
		}
	}
	while (plen > 0 && p[plen - 1] == '/') plen--;
	if (plen == 0 || plen + 4 > out_cap) return -1;

	out[0] = '/';
	out[1] = '/';
	for (size_t i = 0; i < plen; i++) {
		out[2 + i] = (char)tolower((unsigned char)p[i]);
	}
	out[2 + plen] = '/';
	out[3 + plen] = '\0';
	return 0;
}

static int valid_gh_segment(const char *s, size_t len) {
	if (len == 0 || len > 100) return 0;
	if (s[0] == '.' || s[0] == '-') return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		         c == '.';
		if (!ok) return 0;
	}
	if (len >= 2 && s[0] == '.' && s[1] == '.') return 0;
	return 1;
}

static int valid_gh_ref(const char *s, size_t len) {
	if (len == 0 || len > 200) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c <= 0x20 || c >= 0x7f || c == '\\' || c == '?' || c == '#') return 0;
	}
	if (strstr(s, "..") != NULL) return 0;
	return 1;
}

/* Resolve github:owner/repo#ref or git+https://github.com/owner/repo(.git)#ref
 * to https://codeload.github.com/owner/repo/tar.gz/ref. */
int hw_hnpm_resolve_github_spec(const char *spec, char *out_url, size_t out_cap) {
	if (!spec || !out_url || out_cap == 0) return -1;
	const char *p = NULL;
	if (strncmp(spec, "github:", 7) == 0) {
		p = spec + 7;
	} else if (strncmp(spec, "git+https://github.com/", 23) == 0) {
		p = spec + 23;
	} else if (strncmp(spec, "git+ssh://git@github.com/", 25) == 0) {
		p = spec + 25;
	} else if (strncmp(spec, "ssh://git@github.com/", 21) == 0) {
		p = spec + 21;
	} else if (strncmp(spec, "git://github.com/", 17) == 0) {
		p = spec + 17;
	} else if (strncmp(spec, "https://github.com/", 19) == 0) {
		p = spec + 19;
	} else {
		return -1;
	}

	const char *slash = strchr(p, '/');
	if (!slash) return -1;
	size_t owner_len = (size_t)(slash - p);
	if (!valid_gh_segment(p, owner_len)) return -1;

	const char *repo = slash + 1;
	const char *hash = strchr(repo, '#');
	size_t repo_len = hash ? (size_t)(hash - repo) : strlen(repo);
	if (repo_len > 4 && memcmp(repo + repo_len - 4, ".git", 4) == 0) repo_len -= 4;
	if (!valid_gh_segment(repo, repo_len)) return -1;

	const char *ref = hash ? (hash + 1) : "HEAD";
	size_t ref_len = strlen(ref);
	if (!valid_gh_ref(ref, ref_len)) return -1;

	int n = snprintf(out_url, out_cap, "https://codeload.github.com/%.*s/%.*s/tar.gz/%.*s", (int)owner_len, p,
	                 (int)repo_len, repo, (int)ref_len, ref);
	if (n < 0 || (size_t)n >= out_cap) return -1;
	return 0;
}

int hw_hnpm_effective_range(const hw_semver_override *overrides, size_t noverrides, const char *pkg_name,
                            const char *req_range, char *out_range, size_t out_cap) {
	if (!pkg_name || !out_range || out_cap == 0) return -1;
	const char *eff = req_range ? req_range : "*";
	if (overrides && noverrides > 0) {
		const char *ov = hw_semver_override_lookup(overrides, noverrides, pkg_name, req_range);
		if (ov && ov[0]) eff = ov;
	}
	int n = snprintf(out_range, out_cap, "%s", eff);
	if (n < 0 || (size_t)n >= out_cap) return -1;
	return 0;
}

int hw_hnpm_pick_version(const char *pkg_name, const char *req_range, const hw_semver_override *overrides,
                         size_t noverrides, const char *const *versions, size_t nversions, size_t *out_idx) {
	if (!pkg_name || !versions || nversions == 0 || !out_idx) return -1;
	char eff[128];
	if (hw_hnpm_effective_range(overrides, noverrides, pkg_name, req_range, eff, sizeof(eff)) != 0) return -1;

	int found = 0;
	size_t best_idx = 0;
	hw_semver best_sv;
	memset(&best_sv, 0, sizeof(best_sv));

	for (size_t i = 0; i < nversions; i++) {
		if (!versions[i]) continue;
		hw_semver sv;
		if (hw_semver_parse(versions[i], &sv) != 0) continue;
		if (hw_semver_satisfies(&sv, eff) != 1) continue;
		if (!found || hw_semver_cmp(&sv, &best_sv) > 0) {
			found = 1;
			best_idx = i;
			best_sv = sv;
		}
	}
	if (!found) return -1;
	*out_idx = best_idx;
	return 0;
}

/* Parse package spec with optional @<version> and registry suffix (@npmjs, @pm.eli.gift). */
int hw_hnpm_parse_pkg_spec(const char *spec, const char *default_registry, char *out_name, size_t name_cap,
                           char *out_version, size_t version_cap, char *out_registry, size_t reg_cap,
                           int *out_explicit_reg) {
	if (out_name && name_cap > 0) out_name[0] = '\0';
	if (out_version && version_cap > 0) out_version[0] = '\0';
	if (out_explicit_reg) *out_explicit_reg = 0;

	const char *def_reg = (default_registry && default_registry[0]) ? default_registry : HW_NPM_DEFAULT_REGISTRY;
	if (out_registry && reg_cap > 0) {
		if (hw_hnpm_normalize_registry_url(def_reg, out_registry, reg_cap) != 0) return -1;
	}
	if (!spec) return -1;

	while (*spec == ' ' || *spec == '\t' || *spec == '\r' || *spec == '\n') spec++;
	size_t len = strlen(spec);
	while (len > 0 && (spec[len - 1] == ' ' || spec[len - 1] == '\t' || spec[len - 1] == '\r' || spec[len - 1] == '\n'))
		len--;
	if (len == 0) return -1;

	char rest[512];
	if (len >= sizeof(rest)) return -1;
	memcpy(rest, spec, len);
	rest[len] = '\0';

	static const struct {
		const char *suf;
		const char *reg;
	} suffixes[] = {
	    {"@npmjs.org", "https://registry.npmjs.org"},
	    {"@registry.npmjs.org", "https://registry.npmjs.org"},
	    {"@npmjs", "https://registry.npmjs.org"},
	    {"@pm.eli.gift", "https://pm.eli.gift"},
	};
	for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
		size_t slen = strlen(suffixes[i].suf);
		if (len > slen && ascii_eq_ci(rest + len - slen, suffixes[i].suf)) {
			len -= slen;
			rest[len] = '\0';
			if (out_registry && reg_cap > 0) {
				if (hw_hnpm_normalize_registry_url(suffixes[i].reg, out_registry, reg_cap) != 0) return -1;
			}
			if (out_explicit_reg) *out_explicit_reg = 1;
			break;
		}
	}

	const char *at = NULL;
	if (rest[0] == '@') {
		const char *slash = strchr(rest, '/');
		if (slash) at = strchr(slash + 1, '@');
	} else {
		const char *p = strchr(rest, '@');
		if (p && p > rest) at = p;
	}

	size_t name_len = at ? (size_t)(at - rest) : len;
	if (name_len == 0 || (out_name && name_len >= name_cap)) return -1;
	if (out_name) {
		memcpy(out_name, rest, name_len);
		out_name[name_len] = '\0';
	}

	if (at && out_version && version_cap > 0) {
		const char *v = at + 1;
		while (*v == ' ' || *v == '\t') v++;
		size_t vlen = strlen(v);
		while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t')) vlen--;
		if (vlen >= version_cap) return -1;
		memcpy(out_version, v, vlen);
		out_version[vlen] = '\0';
	}
	return 0;
}

int hw_hnpm_build_packument_url(const char *registry, const char *pkg_name, char *out_url, size_t out_cap) {
	if (!pkg_name || !out_url || out_cap == 0) return -1;
	const char *base = (registry && registry[0]) ? registry : getenv("HW_NPM_REGISTRY");
	if (!base || !base[0]) base = HW_NPM_DEFAULT_REGISTRY;

	char canon[HW_NPM_NAME_MAX + 1];
	if (hw_npm_canon_name(pkg_name, canon, sizeof(canon)) != 0) return -1;

	size_t blen = strlen(base);
	int trail = (blen > 0 && base[blen - 1] == '/');

	/* Encode '/' in scoped names as %2F for registry URLs. */
	char enc[HW_NPM_NAME_MAX * 3 + 1];
	size_t ei = 0;
	for (size_t i = 0; canon[i]; i++) {
		if (canon[i] == '/') {
			if (ei + 3 >= sizeof(enc)) return -1;
			enc[ei++] = '%';
			enc[ei++] = '2';
			enc[ei++] = 'F';
		} else {
			if (ei + 1 >= sizeof(enc)) return -1;
			enc[ei++] = canon[i];
		}
	}
	enc[ei] = '\0';

	int n = snprintf(out_url, out_cap, "%s%s%s", base, trail ? "" : "/", enc);
	if (n < 0 || (size_t)n >= out_cap) return -1;
	return 0;
}

int hw_hnpm_build_search_url(const char *registry, const char *query, char *out_url, size_t out_cap) {
	if (!query || !out_url || out_cap == 0) return -1;
	char base[512];
	if (hw_hnpm_normalize_registry_url(registry, base, sizeof(base)) != 0) return -1;

	static const char hex[] = "0123456789ABCDEF";
	char enc[1024];
	size_t ei = 0;
	for (const unsigned char *p = (const unsigned char *)query; *p; p++) {
		unsigned char c = *p;
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		    c == '.' || c == '~') {
			if (ei + 1 >= sizeof(enc)) return -1;
			enc[ei++] = (char)c;
		} else {
			if (ei + 3 >= sizeof(enc)) return -1;
			enc[ei++] = '%';
			enc[ei++] = hex[(c >> 4) & 0xfu];
			enc[ei++] = hex[c & 0xfu];
		}
	}
	enc[ei] = '\0';

	int n = snprintf(out_url, out_cap, "%s/-/v1/search?text=%s", base, enc);
	if (n < 0 || (size_t)n >= out_cap) return -1;
	return 0;
}

/* ---- Runtime dlopen(libcurl) HTTP transport (zero hard deps) ---- */

typedef struct {
	uint8_t *data;
	size_t len;
	size_t cap;
} curl_buf;

static size_t curl_write_cb(const char *ptr, size_t size, size_t nmemb, void *userdata) {
	curl_buf *b = (curl_buf *)userdata;
	if (nmemb > 0 && size > SIZE_MAX / nmemb) return 0;
	size_t add = size * nmemb;
	if (add > 64u * 1024u * 1024u || b->len > 64u * 1024u * 1024u - add) return 0;
	if (b->len + add + 1 > b->cap) {
		size_t ncap = b->cap ? b->cap * 2 : 8192;
		while (ncap < b->len + add + 1) ncap *= 2;
		uint8_t *nd = realloc(b->data, ncap);
		if (!nd) return 0;
		b->data = nd;
		b->cap = ncap;
	}
	memcpy(b->data + b->len, ptr, add);
	b->len += add;
	b->data[b->len] = '\0';
	return add;
}

struct curl_slist;
typedef void CURL;

typedef struct {
	void *dl;
	CURL *(*easy_init)(void);
	void (*easy_cleanup)(CURL *);
	int (*easy_setopt)(CURL *, int, ...);
	int (*easy_perform)(CURL *);
	int (*easy_getinfo)(CURL *, int, ...);
	struct curl_slist *(*slist_append)(struct curl_slist *, const char *);
	void (*slist_free_all)(struct curl_slist *);
} hw_curl_api;

#define HW_CURLOPT_URL            10002
#define HW_CURLOPT_WRITEFUNCTION  20011
#define HW_CURLOPT_WRITEDATA      10001
#define HW_CURLOPT_HTTPHEADER     10023
#define HW_CURLOPT_FOLLOWLOCATION 52
#define HW_CURLOPT_TIMEOUT        13
#define HW_CURLOPT_CUSTOMREQUEST  10036
#define HW_CURLOPT_POSTFIELDS     10015
#define HW_CURLOPT_POSTFIELDSIZE  60
#define HW_CURLOPT_HEADERFUNCTION 20079
#define HW_CURLOPT_HEADERDATA     10029
#define HW_CURLINFO_RESPONSE_CODE 0x200002

static int ascii_starts_with_ci(const char *s, size_t slen, const char *prefix) {
	size_t plen = strlen(prefix);
	if (slen < plen) return 0;
	for (size_t i = 0; i < plen; i++) {
		if (tolower((unsigned char)s[i]) != tolower((unsigned char)prefix[i])) return 0;
	}
	return 1;
}

static int ascii_contains_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !needle[0]) return 0;
	size_t nlen = strlen(needle);
	for (const char *h = hay; *h; h++) {
		size_t i = 0;
		while (i < nlen && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nlen) return 1;
	}
	return 0;
}

static void copy_trimmed_hdr_val(const char *src, size_t len, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return;
	while (len > 0 && (*src == ' ' || *src == '\t')) {
		src++;
		len--;
	}
	while (len > 0 && (src[len - 1] == '\r' || src[len - 1] == '\n' || src[len - 1] == ' ' || src[len - 1] == '\t')) {
		len--;
	}
	if (len >= out_cap) len = out_cap - 1;
	memcpy(out, src, len);
	out[len] = '\0';
}

static size_t curl_header_cb(const char *ptr, size_t size, size_t nmemb, void *userdata) {
	hw_hnpm_http_meta *m = (hw_hnpm_http_meta *)userdata;
	if (!m) return size * nmemb;
	if (nmemb > 0 && size > SIZE_MAX / nmemb) return 0;
	size_t n = size * nmemb;
	if (ascii_starts_with_ci(ptr, n, "www-authenticate:")) {
		copy_trimmed_hdr_val(ptr + 17, n - 17, m->www_authenticate, sizeof(m->www_authenticate));
	} else if (ascii_starts_with_ci(ptr, n, "npm-notice:")) {
		copy_trimmed_hdr_val(ptr + 11, n - 11, m->npm_notice, sizeof(m->npm_notice));
	}
	return n;
}

static int load_curl(hw_curl_api *c) {
	memset(c, 0, sizeof(*c));
	c->dl = dlopen("libcurl.so.4", RTLD_LAZY);
	if (!c->dl) c->dl = dlopen("libcurl.so", RTLD_LAZY);
	if (!c->dl) return -1;
	*(void **)(&c->easy_init) = dlsym(c->dl, "curl_easy_init");
	*(void **)(&c->easy_cleanup) = dlsym(c->dl, "curl_easy_cleanup");
	*(void **)(&c->easy_setopt) = dlsym(c->dl, "curl_easy_setopt");
	*(void **)(&c->easy_perform) = dlsym(c->dl, "curl_easy_perform");
	*(void **)(&c->easy_getinfo) = dlsym(c->dl, "curl_easy_getinfo");
	*(void **)(&c->slist_append) = dlsym(c->dl, "curl_slist_append");
	*(void **)(&c->slist_free_all) = dlsym(c->dl, "curl_slist_free_all");
	if (!c->easy_init || !c->easy_cleanup || !c->easy_setopt || !c->easy_perform || !c->easy_getinfo ||
	    !c->slist_append || !c->slist_free_all) {
		dlclose(c->dl);
		memset(c, 0, sizeof(*c));
		return -1;
	}
	return 0;
}

static int http_do(const char *method, const char *url, const char *content_type, const char *accept,
                   const char *auth_header, const char *otp, const uint8_t *body, size_t body_len, uint8_t **out_body,
                   size_t *out_len, long *out_status, hw_hnpm_http_meta *out_meta) {
	if (!url || !out_body || !out_len) return -1;
	*out_body = NULL;
	*out_len = 0;
	if (out_status) *out_status = 0;
	if (out_meta) memset(out_meta, 0, sizeof(*out_meta));

	hw_curl_api c;
	if (load_curl(&c) != 0) return -1;

	CURL *eh = c.easy_init();
	if (!eh) {
		dlclose(c.dl);
		return -1;
	}

	curl_buf buf = {NULL, 0, 0};
	struct curl_slist *hdrs = NULL;
	if (accept && accept[0]) {
		size_t alen = strlen(accept) + 16;
		char *hline = malloc(alen);
		if (hline) {
			snprintf(hline, alen, "Accept: %s", accept);
			hdrs = c.slist_append(hdrs, hline);
			free(hline);
		}
	}
	if (auth_header && auth_header[0]) {
		size_t blen = strlen(auth_header) + 32;
		char *hline = malloc(blen);
		if (hline) {
			if (strchr(auth_header, ' ') != NULL) {
				snprintf(hline, blen, "Authorization: %s", auth_header);
			} else {
				/* Legacy callers pass a raw bearer token. */
				snprintf(hline, blen, "Authorization: Bearer %s", auth_header);
			}
			hdrs = c.slist_append(hdrs, hline);
			free(hline);
		}
	}
	if (otp && otp[0]) {
		size_t olen = strlen(otp) + 16;
		char *hline = malloc(olen);
		if (hline) {
			snprintf(hline, olen, "npm-otp: %s", otp);
			hdrs = c.slist_append(hdrs, hline);
			free(hline);
		}
	}
	if (content_type && content_type[0]) {
		size_t clen = strlen(content_type) + 24;
		char *hline = malloc(clen);
		if (hline) {
			snprintf(hline, clen, "Content-Type: %s", content_type);
			hdrs = c.slist_append(hdrs, hline);
			free(hline);
		}
	} else if (body && body_len > 0) {
		hdrs = c.slist_append(hdrs, "Content-Type: application/json");
	}

	c.easy_setopt(eh, HW_CURLOPT_URL, url);
	c.easy_setopt(eh, HW_CURLOPT_WRITEFUNCTION, curl_write_cb);
	c.easy_setopt(eh, HW_CURLOPT_WRITEDATA, &buf);
	if (out_meta) {
		c.easy_setopt(eh, HW_CURLOPT_HEADERFUNCTION, curl_header_cb);
		c.easy_setopt(eh, HW_CURLOPT_HEADERDATA, out_meta);
	}
	c.easy_setopt(eh, HW_CURLOPT_FOLLOWLOCATION, 1L);
	c.easy_setopt(eh, HW_CURLOPT_TIMEOUT, 120L);
	if (hdrs) c.easy_setopt(eh, HW_CURLOPT_HTTPHEADER, hdrs);
	if (method && method[0] && strcmp(method, "GET") != 0) {
		c.easy_setopt(eh, HW_CURLOPT_CUSTOMREQUEST, method);
		if (body != NULL || strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0 || strcmp(method, "PATCH") == 0) {
			c.easy_setopt(eh, HW_CURLOPT_POSTFIELDS, body ? (const char *)body : "");
			c.easy_setopt(eh, HW_CURLOPT_POSTFIELDSIZE, (long)body_len);
		}
	}

	int rc = c.easy_perform(eh);
	long status = 0;
	c.easy_getinfo(eh, HW_CURLINFO_RESPONSE_CODE, &status);
	if (out_status) *out_status = status;
	if (out_meta && status == 401) {
		if (ascii_contains_ci(out_meta->www_authenticate, "otp") ||
		    (buf.data && ascii_contains_ci((const char *)buf.data, "otp"))) {
			out_meta->otp_required = 1;
		}
	}

	if (hdrs) c.slist_free_all(hdrs);
	c.easy_cleanup(eh);
	dlclose(c.dl);

	if (rc != 0) {
		free(buf.data);
		return -1;
	}
	*out_body = buf.data;
	*out_len = buf.len;
	return 0;
}

int hw_hnpm_http_request_ex(const char *method, const char *url, const char *content_type, const char *accept,
                            const char *auth_header, const char *otp, const uint8_t *body, size_t body_len,
                            uint8_t **out_body, size_t *out_len, long *out_status, hw_hnpm_http_meta *out_meta) {
	return http_do(method, url, content_type, accept, auth_header, otp, body, body_len, out_body, out_len, out_status,
	               out_meta);
}

int hw_hnpm_http_request_auth(const char *method, const char *url, const char *content_type, const char *accept,
                              const char *auth_header, const char *otp, const uint8_t *body, size_t body_len,
                              uint8_t **out_body, size_t *out_len, long *out_status) {
	return http_do(method, url, content_type, accept, auth_header, otp, body, body_len, out_body, out_len, out_status,
	               NULL);
}

int hw_hnpm_http_get_auth(const char *url, const char *accept, const char *auth_header, const char *otp,
                          uint8_t **out_body, size_t *out_len, long *out_status) {
	return http_do("GET", url, NULL, (accept && accept[0]) ? accept : HW_NPM_INSTALL_ACCEPT, auth_header, otp, NULL, 0,
	               out_body, out_len, out_status, NULL);
}

int hw_hnpm_http_put_json_auth(const char *url, const char *auth_header, const char *otp, const uint8_t *body,
                               size_t body_len, uint8_t **out_resp, size_t *out_resp_len, long *out_status) {
	return http_do("PUT", url, "application/json", "application/json", auth_header, otp, body, body_len, out_resp,
	               out_resp_len, out_status, NULL);
}

int hw_hnpm_http_request(const char *method, const char *url, const char *content_type, const char *accept,
                         const char *bearer, const uint8_t *body, size_t body_len, uint8_t **out_body, size_t *out_len,
                         long *out_status) {
	return http_do(method, url, content_type, accept, bearer, NULL, body, body_len, out_body, out_len, out_status,
	               NULL);
}

int hw_hnpm_http_get_accept(const char *url, const char *accept, const char *bearer, uint8_t **out_body,
                            size_t *out_len, long *out_status) {
	return http_do("GET", url, NULL, (accept && accept[0]) ? accept : HW_NPM_INSTALL_ACCEPT, bearer, NULL, NULL, 0,
	               out_body, out_len, out_status, NULL);
}

int hw_hnpm_http_put_json(const char *url, const char *bearer, const uint8_t *body, size_t body_len, uint8_t **out_resp,
                          size_t *out_resp_len, long *out_status) {
	return http_do("PUT", url, "application/json", "application/json", bearer, NULL, body, body_len, out_resp,
	               out_resp_len, out_status, NULL);
}

/*
 * Always try our own catalog (HW_NPM_REGISTRY, default https://pm.eli.gift/) first.
 * Fall back to https://registry.npmjs.org/ (without sending our private Bearer token)
 * only when the catalog returns HTTP 404 or is unreachable (status 0).
 */
int hw_hnpm_fetch_packument_catalog_first(const char *pkg_name, const char *bearer, uint8_t **out_body, size_t *out_len,
                                          long *out_status, int *out_from_catalog) {
	if (out_from_catalog) *out_from_catalog = 0;
	if (!pkg_name || !out_body || !out_len) return -1;
	*out_body = NULL;
	*out_len = 0;

	char cat_url[512];
	if (hw_hnpm_build_packument_url(NULL, pkg_name, cat_url, sizeof(cat_url)) == 0) {
		long st = 0;
		uint8_t *b = NULL;
		size_t bl = 0;
		if (http_do("GET", cat_url, NULL, HW_NPM_INSTALL_ACCEPT, bearer, NULL, NULL, 0, &b, &bl, &st, NULL) == 0 &&
		    st >= 200 && st < 300) {
			*out_body = b;
			*out_len = bl;
			if (out_status) *out_status = st;
			if (out_from_catalog) *out_from_catalog = 1;
			return 0;
		}
		free(b);
		if (st != 0 && st != 404) {
			if (out_status) *out_status = st;
			return -1;
		}
	}

	char up_url[512];
	if (hw_hnpm_build_packument_url(HW_NPM_UPSTREAM_REGISTRY, pkg_name, up_url, sizeof(up_url)) != 0) return -1;
	return http_do("GET", up_url, NULL, HW_NPM_INSTALL_ACCEPT, NULL, NULL, NULL, 0, out_body, out_len, out_status,
	               NULL);
}
