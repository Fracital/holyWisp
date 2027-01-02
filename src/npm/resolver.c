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
#include <pthread.h>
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

static inline unsigned char hw_ascii_lower(unsigned char c) {
	return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static int ascii_eq_ci(const char *a, const char *b) {
	if (!a || !b) return 0;
	while (*a && *b) {
		if (hw_ascii_lower((unsigned char)*a) != hw_ascii_lower((unsigned char)*b)) return 0;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

static int ascii_eq_ci_n(const char *a, size_t alen, const char *b, size_t blen) {
	if (alen != blen) return 0;
	for (size_t i = 0; i < alen; i++) {
		if (hw_ascii_lower((unsigned char)a[i]) != hw_ascii_lower((unsigned char)b[i])) return 0;
	}
	return 1;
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
		out[2 + i] = (char)hw_ascii_lower((unsigned char)p[i]);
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
	unsigned char prev = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c <= 0x20 || c >= 0x7f || c == '\\' || c == '?' || c == '#') return 0;
		if (c == '.' && prev == '.') return 0;
		prev = c;
	}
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

/* Fast inline parser for canonical "M.m.p" versions without prerelease/build tags. */
static inline int fast_parse_semver_core(const char *s, hw_semver *out) {
	unsigned char c = (unsigned char)*s;
	if (c < '0' || c > '9') return 0;
	uint64_t maj = 0;
	while (c >= '0' && c <= '9') {
		if (maj > UINT64_MAX / 10u - 1u) return 0;
		maj = maj * 10u + (uint64_t)(c - '0');
		c = (unsigned char)*++s;
	}
	if (c != '.') return 0;
	c = (unsigned char)*++s;
	if (c < '0' || c > '9') return 0;
	uint64_t min = 0;
	while (c >= '0' && c <= '9') {
		if (min > UINT64_MAX / 10u - 1u) return 0;
		min = min * 10u + (uint64_t)(c - '0');
		c = (unsigned char)*++s;
	}
	if (c != '.') return 0;
	c = (unsigned char)*++s;
	if (c < '0' || c > '9') return 0;
	uint64_t pat = 0;
	while (c >= '0' && c <= '9') {
		if (pat > UINT64_MAX / 10u - 1u) return 0;
		pat = pat * 10u + (uint64_t)(c - '0');
		c = (unsigned char)*++s;
	}
	if (c != '\0') return 0;
	out->major = maj;
	out->minor = min;
	out->patch = pat;
	out->has_pre = 0;
	out->pre[0] = '\0';
	out->build[0] = '\0';
	return 1;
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

	/*
	 * Scan from the back (packuments are normally ascending) and skip
	 * hw_semver_satisfies() for any candidate strictly below best_sv.
	 * On equal semver (diffing only in build metadata), earlier index wins
	 * ties identically to a forward scan with strict '>'.
	 */
	for (size_t i = nversions; i-- > 0;) {
		if (!versions[i]) continue;
		hw_semver sv;
		if (!fast_parse_semver_core(versions[i], &sv) && hw_semver_parse(versions[i], &sv) != 0) continue;
		if (found) {
			int cmp;
			if (sv.major != best_sv.major) {
				cmp = (sv.major > best_sv.major) ? 1 : -1;
			} else if (sv.minor != best_sv.minor) {
				cmp = (sv.minor > best_sv.minor) ? 1 : -1;
			} else if (sv.patch != best_sv.patch) {
				cmp = (sv.patch > best_sv.patch) ? 1 : -1;
			} else if (!sv.has_pre && !best_sv.has_pre) {
				cmp = 0;
			} else {
				cmp = hw_semver_cmp(&sv, &best_sv);
			}
			if (cmp < 0) continue;
			if (cmp == 0) {
				best_idx = i;
				best_sv = sv;
				continue;
			}
		}
		if (hw_semver_satisfies(&sv, eff) != 1) continue;
		found = 1;
		best_idx = i;
		best_sv = sv;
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
		size_t slen;
		const char *reg;
		size_t rlen;
	} suffixes[] = {
	    {"@npmjs.org", 10, "https://registry.npmjs.org", 26},
	    {"@registry.npmjs.org", 19, "https://registry.npmjs.org", 26},
	    {"@npmjs", 6, "https://registry.npmjs.org", 26},
	    {"@pm.eli.gift", 12, "https://pm.eli.gift", 19},
	};
	for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
		size_t slen = suffixes[i].slen;
		if (len > slen && ascii_eq_ci_n(rest + len - slen, slen, suffixes[i].suf, slen)) {
			len -= slen;
			rest[len] = '\0';
			if (out_registry && reg_cap > 0) {
				if (suffixes[i].rlen >= reg_cap) return -1;
				memcpy(out_registry, suffixes[i].reg, suffixes[i].rlen + 1);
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
	if (blen > 0 && base[blen - 1] == '/') blen--;

	size_t clen = strlen(canon);
	const char *slash = memchr(canon, '/', clen);
	if (!slash) {
		/* Fast path: unscoped package name needs no %2F encoding. */
		if (blen + 1 + clen + 1 > out_cap) return -1;
		memcpy(out_url, base, blen);
		out_url[blen] = '/';
		memcpy(out_url + blen + 1, canon, clen + 1);
		return 0;
	}

	/* Encode '/' in scoped names as %2F for registry URLs. */
	size_t pre = (size_t)(slash - canon);
	size_t suf = clen - pre - 1;
	if (blen + 1 + pre + 3 + suf + 1 > out_cap) return -1;
	char *p = out_url;
	memcpy(p, base, blen);
	p += blen;
	*p++ = '/';
	memcpy(p, canon, pre);
	p += pre;
	p[0] = '%';
	p[1] = '2';
	p[2] = 'F';
	p += 3;
	/* Handle any hypothetical additional '/' defensively. */
	const char *rest = slash + 1;
	for (size_t i = 0; i < suf; i++) {
		if (rest[i] == '/') {
			if ((size_t)(p - out_url) + 4 > out_cap) return -1;
			p[0] = '%';
			p[1] = '2';
			p[2] = 'F';
			p += 3;
		} else {
			if ((size_t)(p - out_url) + 2 > out_cap) return -1;
			*p++ = rest[i];
		}
	}
	*p = '\0';
	return 0;
}

static const uint8_t hw_url_unreserved[256] = {
    ['-'] = 1, ['.'] = 1, ['_'] = 1, ['~'] = 1, ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1,
    ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1, ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1,
    ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1, ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1,
    ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1, ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
    ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1,
    ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1,
    ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

int hw_hnpm_build_search_url(const char *registry, const char *query, char *out_url, size_t out_cap) {
	if (!query || !out_url || out_cap == 0) return -1;
	char base[512];
	if (hw_hnpm_normalize_registry_url(registry, base, sizeof(base)) != 0) return -1;

	size_t blen = strlen(base);
	static const char prefix[] = "/-/v1/search?text=";
	const size_t plen = sizeof(prefix) - 1;
	if (blen + plen + 1 > out_cap) return -1;
	memcpy(out_url, base, blen);
	memcpy(out_url + blen, prefix, plen);

	static const char hex[] = "0123456789ABCDEF";
	size_t pos = blen + plen;
	for (const unsigned char *p = (const unsigned char *)query; *p; p++) {
		unsigned char c = *p;
		if (hw_url_unreserved[c]) {
			if (pos + 2 > out_cap) return -1;
			out_url[pos++] = (char)c;
		} else {
			if (pos + 4 > out_cap) return -1;
			out_url[pos++] = '%';
			out_url[pos++] = hex[(c >> 4) & 0xfu];
			out_url[pos++] = hex[c & 0xfu];
		}
	}
	out_url[pos] = '\0';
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

static int ascii_starts_with_ci_n(const char *s, size_t slen, const char *prefix, size_t plen) {
	if (slen < plen) return 0;
	for (size_t i = 0; i < plen; i++) {
		if (hw_ascii_lower((unsigned char)s[i]) != hw_ascii_lower((unsigned char)prefix[i])) return 0;
	}
	return 1;
}

static int ascii_contains_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !needle[0]) return 0;
	size_t nlen = strlen(needle);
	unsigned char first = hw_ascii_lower((unsigned char)needle[0]);
	for (const char *h = hay; *h; h++) {
		if (hw_ascii_lower((unsigned char)*h) != first) continue;
		size_t i = 1;
		while (i < nlen && h[i] && hw_ascii_lower((unsigned char)h[i]) == hw_ascii_lower((unsigned char)needle[i])) {
			i++;
		}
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
	if (ascii_starts_with_ci_n(ptr, n, "www-authenticate:", 17)) {
		copy_trimmed_hdr_val(ptr + 17, n - 17, m->www_authenticate, sizeof(m->www_authenticate));
	} else if (ascii_starts_with_ci_n(ptr, n, "npm-notice:", 11)) {
		copy_trimmed_hdr_val(ptr + 11, n - 11, m->npm_notice, sizeof(m->npm_notice));
	}
	return n;
}

static pthread_once_t g_curl_once = PTHREAD_ONCE_INIT;
static hw_curl_api g_curl_api;
static int g_curl_ok;

static void init_curl_once(void) {
	hw_curl_api c;
	memset(&c, 0, sizeof(c));
	c.dl = dlopen("libcurl.so.4", RTLD_LAZY);
	if (!c.dl) c.dl = dlopen("libcurl.so", RTLD_LAZY);
	if (!c.dl) return;
	*(void **)(&c.easy_init) = dlsym(c.dl, "curl_easy_init");
	*(void **)(&c.easy_cleanup) = dlsym(c.dl, "curl_easy_cleanup");
	*(void **)(&c.easy_setopt) = dlsym(c.dl, "curl_easy_setopt");
	*(void **)(&c.easy_perform) = dlsym(c.dl, "curl_easy_perform");
	*(void **)(&c.easy_getinfo) = dlsym(c.dl, "curl_easy_getinfo");
	*(void **)(&c.slist_append) = dlsym(c.dl, "curl_slist_append");
	*(void **)(&c.slist_free_all) = dlsym(c.dl, "curl_slist_free_all");
	if (!c.easy_init || !c.easy_cleanup || !c.easy_setopt || !c.easy_perform || !c.easy_getinfo || !c.slist_append ||
	    !c.slist_free_all) {
		dlclose(c.dl);
		return;
	}
	g_curl_api = c;
	g_curl_ok = 1;
}

static const hw_curl_api *get_curl(void) {
	pthread_once(&g_curl_once, init_curl_once);
	return g_curl_ok ? &g_curl_api : NULL;
}

static struct curl_slist *append_hdr_kv(const hw_curl_api *c, struct curl_slist *hdrs, const char *prefix,
                                        size_t prefix_len, const char *val) {
	char sbuf[1024];
	size_t vlen = strlen(val);
	size_t need = prefix_len + vlen + 1;
	char *dst = (need <= sizeof(sbuf)) ? sbuf : malloc(need);
	if (!dst) return hdrs;
	memcpy(dst, prefix, prefix_len);
	memcpy(dst + prefix_len, val, vlen + 1);
	hdrs = c->slist_append(hdrs, dst);
	if (dst != sbuf) free(dst);
	return hdrs;
}

static int http_do(const char *method, const char *url, const char *content_type, const char *accept,
                   const char *auth_header, const char *otp, const uint8_t *body, size_t body_len, uint8_t **out_body,
                   size_t *out_len, long *out_status, hw_hnpm_http_meta *out_meta) {
	if (!url || !out_body || !out_len) return -1;
	*out_body = NULL;
	*out_len = 0;
	if (out_status) *out_status = 0;
	if (out_meta) memset(out_meta, 0, sizeof(*out_meta));

	const hw_curl_api *c = get_curl();
	if (!c) return -1;

	CURL *eh = c->easy_init();
	if (!eh) return -1;

	curl_buf buf = {NULL, 0, 0};
	struct curl_slist *hdrs = NULL;
	if (accept && accept[0]) {
		hdrs = append_hdr_kv(c, hdrs, "Accept: ", 8, accept);
	}
	if (auth_header && auth_header[0]) {
		if (strchr(auth_header, ' ') != NULL) {
			hdrs = append_hdr_kv(c, hdrs, "Authorization: ", 15, auth_header);
		} else {
			/* Legacy callers pass a raw bearer token. */
			hdrs = append_hdr_kv(c, hdrs, "Authorization: Bearer ", 22, auth_header);
		}
	}
	if (otp && otp[0]) {
		hdrs = append_hdr_kv(c, hdrs, "npm-otp: ", 9, otp);
	}
	if (content_type && content_type[0]) {
		hdrs = append_hdr_kv(c, hdrs, "Content-Type: ", 14, content_type);
	} else if (body && body_len > 0) {
		hdrs = c->slist_append(hdrs, "Content-Type: application/json");
	}

	c->easy_setopt(eh, HW_CURLOPT_URL, url);
	c->easy_setopt(eh, HW_CURLOPT_WRITEFUNCTION, curl_write_cb);
	c->easy_setopt(eh, HW_CURLOPT_WRITEDATA, &buf);
	if (out_meta) {
		c->easy_setopt(eh, HW_CURLOPT_HEADERFUNCTION, curl_header_cb);
		c->easy_setopt(eh, HW_CURLOPT_HEADERDATA, out_meta);
	}
	c->easy_setopt(eh, HW_CURLOPT_FOLLOWLOCATION, 1L);
	c->easy_setopt(eh, HW_CURLOPT_TIMEOUT, 120L);
	if (hdrs) c->easy_setopt(eh, HW_CURLOPT_HTTPHEADER, hdrs);
	if (method && method[0] && strcmp(method, "GET") != 0) {
		c->easy_setopt(eh, HW_CURLOPT_CUSTOMREQUEST, method);
		if (body != NULL || strcmp(method, "POST") == 0 || strcmp(method, "PUT") == 0 || strcmp(method, "PATCH") == 0) {
			c->easy_setopt(eh, HW_CURLOPT_POSTFIELDS, body ? (const char *)body : "");
			c->easy_setopt(eh, HW_CURLOPT_POSTFIELDSIZE, (long)body_len);
		}
	}

	int rc = c->easy_perform(eh);
	long status = 0;
	c->easy_getinfo(eh, HW_CURLINFO_RESPONSE_CODE, &status);
	if (out_status) *out_status = status;
	if (out_meta && status == 401) {
		if (ascii_contains_ci(out_meta->www_authenticate, "otp") ||
		    (buf.data && ascii_contains_ci((const char *)buf.data, "otp"))) {
			out_meta->otp_required = 1;
		}
	}

	if (hdrs) c->slist_free_all(hdrs);
	c->easy_cleanup(eh);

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
