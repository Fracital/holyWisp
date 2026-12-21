/*
 * src/server/ext_dnr.c - Chrome declarativeNetRequest rule compiler, matcher, and match patterns.
 *
 * Implements Chrome's documented urlFilter grammar (||domain^, |prefix, suffix|, *, ^ separator),
 * POSIX ERE regexFilter, requestDomains/excludedRequestDomains, resourceTypes bitmasks, and
 * priority + action precedence (allow/allowAllRequests > block > upgradeScheme > redirect > modifyHeaders).
 */
#include "ext_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int ascii_eq_ci(const char *a, const char *b) {
	while (*a && *b) {
		int ca = tolower((unsigned char)*a++);
		int cb = tolower((unsigned char)*b++);
		if (ca != cb) return 0;
	}
	return *a == '\0' && *b == '\0';
}

uint32_t hw_ext_resource_type_from_str(const char *name) {
	if (!name || !*name) return 0;
	if (ascii_eq_ci(name, "main_frame")) return HW_EXT_RES_MAIN_FRAME;
	if (ascii_eq_ci(name, "sub_frame")) return HW_EXT_RES_SUB_FRAME;
	if (ascii_eq_ci(name, "stylesheet")) return HW_EXT_RES_STYLESHEET;
	if (ascii_eq_ci(name, "script")) return HW_EXT_RES_SCRIPT;
	if (ascii_eq_ci(name, "image")) return HW_EXT_RES_IMAGE;
	if (ascii_eq_ci(name, "font")) return HW_EXT_RES_FONT;
	if (ascii_eq_ci(name, "object")) return HW_EXT_RES_OBJECT;
	if (ascii_eq_ci(name, "xmlhttprequest")) return HW_EXT_RES_XMLHTTPREQUEST;
	if (ascii_eq_ci(name, "ping")) return HW_EXT_RES_PING;
	if (ascii_eq_ci(name, "csp_report")) return HW_EXT_RES_CSP_REPORT;
	if (ascii_eq_ci(name, "media")) return HW_EXT_RES_MEDIA;
	if (ascii_eq_ci(name, "websocket")) return HW_EXT_RES_WEBSOCKET;
	if (ascii_eq_ci(name, "other")) return HW_EXT_RES_OTHER;
	return 0;
}

uint32_t hw_ext_request_method_from_str(const char *name) {
	if (!name || !*name) return 0;
	if (ascii_eq_ci(name, "get")) return HW_EXT_METHOD_GET;
	if (ascii_eq_ci(name, "post")) return HW_EXT_METHOD_POST;
	if (ascii_eq_ci(name, "put")) return HW_EXT_METHOD_PUT;
	if (ascii_eq_ci(name, "delete")) return HW_EXT_METHOD_DELETE;
	if (ascii_eq_ci(name, "head")) return HW_EXT_METHOD_HEAD;
	if (ascii_eq_ci(name, "options")) return HW_EXT_METHOD_OPTIONS;
	if (ascii_eq_ci(name, "patch")) return HW_EXT_METHOD_PATCH;
	return 0;
}

const char *hw_ext_dnr_action_name(enum hw_ext_dnr_action_type action) {
	switch (action) {
	case HW_EXT_DNR_ALLOW:              return "allow";
	case HW_EXT_DNR_ALLOW_ALL_REQUESTS: return "allowAllRequests";
	case HW_EXT_DNR_BLOCK:              return "block";
	case HW_EXT_DNR_UPGRADE_SCHEME:     return "upgradeScheme";
	case HW_EXT_DNR_REDIRECT:           return "redirect";
	case HW_EXT_DNR_MODIFY_HEADERS:     return "modifyHeaders";
	case HW_EXT_DNR_NONE:
	default:                            return "none";
	}
}

int hw_ext_dnr_action_rank(enum hw_ext_dnr_action_type action) {
	switch (action) {
	case HW_EXT_DNR_ALLOW:
	case HW_EXT_DNR_ALLOW_ALL_REQUESTS: return 0;
	case HW_EXT_DNR_BLOCK:              return 1;
	case HW_EXT_DNR_UPGRADE_SCHEME:     return 2;
	case HW_EXT_DNR_REDIRECT:           return 3;
	case HW_EXT_DNR_MODIFY_HEADERS:     return 4;
	case HW_EXT_DNR_NONE:
	default:                            return 99;
	}
}

int hw_ext_dnr_rule_cmp(const hw_ext_dnr_rule *a, const hw_ext_dnr_rule *b) {
	if (a->priority != b->priority) {
		return (a->priority > b->priority) ? -1 : 1;
	}
	int ra = hw_ext_dnr_action_rank(a->action);
	int rb = hw_ext_dnr_action_rank(b->action);
	if (ra != rb) return (ra < rb) ? -1 : 1;
	return 0;
}

int hw_ext_extract_host(const char *url, char *out, size_t cap) {
	if (!url || !out || cap == 0) return -1;
	const char *p = strstr(url, "://");
	if (!p) return -1;
	p += 3;
	// Skip optional userinfo@
	const char *slash = strpbrk(p, "/?#");
	const char *at = memchr(p, '@', slash ? (size_t)(slash - p) : strlen(p));
	if (at) p = at + 1;

	const char *end = slash ? slash : (p + strlen(p));
	if (p == end) return -1;
	if (*p == '[') {
		const char *rb = memchr(p, ']', (size_t)(end - p));
		if (!rb) return -1;
		end = rb + 1;
	} else {
		const char *colon = memchr(p, ':', (size_t)(end - p));
		if (colon) end = colon;
	}

	size_t hlen = (size_t)(end - p);
	while (hlen > 0 && p[hlen - 1] == '.') hlen--;
	if (hlen == 0 || hlen + 1u > cap) return -1;
	for (size_t i = 0; i < hlen; i++) {
		out[i] = (char)tolower((unsigned char)p[i]);
	}
	out[hlen] = '\0';
	return 0;
}

static inline unsigned char ascii_lower(unsigned char c) {
	return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static int host_matches_domain_len(const char *host, size_t hl, const char *domain, size_t dl) {
	if (!host || hl == 0 || !domain || dl == 0) return 0;
	while (dl > 0 && domain[dl - 1] == '.') dl--;
	if (dl == 0 || hl < dl) return 0;
	if (hl > dl && host[hl - dl - 1] != '.') return 0;

	const char *tail = host + (hl - dl);
	for (size_t i = 0; i < dl; i++) {
		if (ascii_lower((unsigned char)tail[i]) != ascii_lower((unsigned char)domain[i])) return 0;
	}
	return 1;
}

static int host_matches_domain(const char *host, const char *domain) {
	if (!host || !*host || !domain || !*domain) return 0;
	return host_matches_domain_len(host, strlen(host), domain, strlen(domain));
}

static int domain_list_matches(const char list[HW_EXT_MAX_RULE_DOMAINS][HW_EXT_MAX_DOMAIN_LEN],
                               size_t count, const char *host) {
	for (size_t i = 0; i < count; i++) {
		if (host_matches_domain(host, list[i])) return 1;
	}
	return 0;
}

static int buf_append(char *dst, size_t cap, size_t *pos, const char *s, size_t slen) {
	if (*pos + slen + 1u > cap) return -1;
	memcpy(dst + *pos, s, slen);
	*pos += slen;
	dst[*pos] = '\0';
	return 0;
}

static int buf_append_ch(char *dst, size_t cap, size_t *pos, char ch) {
	if (*pos + 2u > cap) return -1;
	dst[(*pos)++] = ch;
	dst[*pos] = '\0';
	return 0;
}

static int is_ere_meta(char ch) {
	return strchr(".+*?^${}()|[]\\", ch) != NULL;
}

// Convert Chrome DNR urlFilter to a POSIX ERE string.
int hw_ext_dnr_url_filter_to_ere(const char *filter, char *out, size_t cap) {
	if (!filter || !out || cap == 0) return -1;
	size_t flen = strlen(filter);
	const char *p = filter;
	int anchor_domain = 0;
	int anchor_start = 0;
	int anchor_end = 0;

	if (flen >= 2 && p[0] == '|' && p[1] == '|') {
		anchor_domain = 1;
		p += 2;
		flen -= 2;
	} else if (flen >= 1 && p[0] == '|') {
		anchor_start = 1;
		p += 1;
		flen -= 1;
	}
	if (flen >= 1 && p[flen - 1] == '|' && !(flen >= 2 && p[flen - 2] == '\\')) {
		anchor_end = 1;
		flen -= 1;
	}

	size_t pos = 0;
	out[0] = '\0';
	if (anchor_domain) {
		const char *pfx = "^[a-zA-Z-]+://([a-zA-Z0-9-]+\\.)*";
		if (buf_append(out, cap, &pos, pfx, strlen(pfx)) != 0) return -1;
	} else if (anchor_start) {
		if (buf_append_ch(out, cap, &pos, '^') != 0) return -1;
	}

	const char *sep = "([^A-Za-z0-9_.%-]|$)";
	size_t sep_len = strlen(sep);
	for (size_t i = 0; i < flen; i++) {
		char ch = p[i];
		if (ch == '*') {
			if (buf_append(out, cap, &pos, ".*", 2) != 0) return -1;
		} else if (ch == '^') {
			if (buf_append(out, cap, &pos, sep, sep_len) != 0) return -1;
		} else if (is_ere_meta(ch)) {
			if (buf_append_ch(out, cap, &pos, '\\') != 0) return -1;
			if (buf_append_ch(out, cap, &pos, ch) != 0) return -1;
		} else {
			if (buf_append_ch(out, cap, &pos, ch) != 0) return -1;
		}
	}

	if (anchor_end) {
		if (buf_append_ch(out, cap, &pos, '$') != 0) return -1;
	}
	return 0;
}

// Detect pure domain-anchor patterns (`||domain^` or `||domain` with no `*`, extra `^`,
// path, or trailing `|`) so matching skips POSIX regcomp/regexec and checks host_matches_domain().
static int try_extract_fast_domain(const char *filter, char out[HW_EXT_MAX_DOMAIN_LEN],
                                   size_t *len_out) {
	if (!filter || filter[0] != '|' || filter[1] != '|') return 0;
	const char *p = filter + 2;
	size_t len = strlen(p);
	if (len > 0 && p[len - 1] == '^') len--;
	if (len == 0 || len >= HW_EXT_MAX_DOMAIN_LEN) return 0;
	if (p[0] == '.' || p[len - 1] == '.') return 0;

	char prev = '\0';
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)p[i];
		int ok = isalnum(ch) || ch == '-' || ch == '.';
		if (!ok) return 0;
		if (ch == '.' && prev == '.') return 0;
		out[i] = (char)ascii_lower(ch);
		prev = (char)ch;
	}
	out[len] = '\0';
	if (len_out) *len_out = len;
	return 1;
}

int hw_ext_dnr_compile_rule(const hw_ext_dnr_rule *spec, hw_ext_compiled_rule *out,
                            char *err, size_t err_cap) {
	if (!spec || !out) return -1;
	memset(out, 0, sizeof(*out));
	out->spec = *spec;
	if (out->spec.priority <= 0) out->spec.priority = 1;

	if (spec->url_filter[0] != '\0') {
		if (!spec->is_case_sensitive &&
		    try_extract_fast_domain(spec->url_filter, out->fast_domain, &out->fast_domain_len)) {
			out->has_fast_domain = 1;
		} else {
			char ere[4096];
			if (hw_ext_dnr_url_filter_to_ere(spec->url_filter, ere, sizeof(ere)) != 0) {
				if (err && err_cap) snprintf(err, err_cap, "urlFilter too long to compile");
				return -1;
			}
			int cflags = REG_EXTENDED | REG_NOSUB | (spec->is_case_sensitive ? 0 : REG_ICASE);
			int rc = regcomp(&out->url_re, ere, cflags);
			if (rc != 0) {
				if (err && err_cap) regerror(rc, &out->url_re, err, err_cap);
				return -1;
			}
			out->has_url_re = 1;
		}
	}

	if (spec->regex_filter[0] != '\0') {
		int cflags = REG_EXTENDED | REG_NOSUB | (spec->is_case_sensitive ? 0 : REG_ICASE);
		int rc = regcomp(&out->regex_re, spec->regex_filter, cflags);
		if (rc != 0) {
			if (err && err_cap) regerror(rc, &out->regex_re, err, err_cap);
			hw_ext_dnr_free_compiled_rule(out);
			return -1;
		}
		out->has_regex_re = 1;
	}
	return 0;
}

void hw_ext_dnr_free_compiled_rule(hw_ext_compiled_rule *cr) {
	if (!cr) return;
	cr->has_fast_domain = 0;
	cr->fast_domain[0] = '\0';
	cr->fast_domain_len = 0;
	if (cr->has_url_re) {
		regfree(&cr->url_re);
		cr->has_url_re = 0;
	}
	if (cr->has_regex_re) {
		regfree(&cr->regex_re);
		cr->has_regex_re = 0;
	}
}

int hw_ext_dnr_rule_matches_ex(const hw_ext_compiled_rule *cr, const char *url,
                               const char *host, const char *initiator_host,
                               uint32_t method_mask, uint32_t resource_type) {
	if (!cr || !url) return 0;
	const hw_ext_dnr_rule *r = &cr->spec;

	if (r->resource_types_mask != 0 && (resource_type & r->resource_types_mask) == 0) {
		return 0;
	}
	if (r->excluded_resource_types_mask != 0 && (resource_type & r->excluded_resource_types_mask) != 0) {
		return 0;
	}
	if (r->request_methods_mask != 0 && (method_mask & r->request_methods_mask) == 0) {
		return 0;
	}

	if (cr->has_fast_domain) {
		if (!host || !*host ||
		    !host_matches_domain_len(host, strlen(host), cr->fast_domain, cr->fast_domain_len)) {
			return 0;
		}
	}

	if (r->request_domain_count > 0) {
		if (!host || !*host || !domain_list_matches(r->request_domains, r->request_domain_count, host)) {
			return 0;
		}
	}
	if (r->excluded_request_domain_count > 0 && host && *host) {
		if (domain_list_matches(r->excluded_request_domains, r->excluded_request_domain_count, host)) {
			return 0;
		}
	}
	if (r->initiator_domain_count > 0) {
		if (!initiator_host || !*initiator_host ||
		    !domain_list_matches(r->initiator_domains, r->initiator_domain_count, initiator_host)) {
			return 0;
		}
	}
	if (r->excluded_initiator_domain_count > 0 && initiator_host && *initiator_host) {
		if (domain_list_matches(r->excluded_initiator_domains, r->excluded_initiator_domain_count, initiator_host)) {
			return 0;
		}
	}

	if (!cr->has_fast_domain && cr->has_url_re && regexec(&cr->url_re, url, 0, NULL, 0) != 0) {
		return 0;
	}
	if (cr->has_regex_re && regexec(&cr->regex_re, url, 0, NULL, 0) != 0) {
		return 0;
	}
	return 1;
}

int hw_ext_dnr_rule_matches(const hw_ext_compiled_rule *cr, const char *url,
                            const char *host, uint32_t resource_type) {
	return hw_ext_dnr_rule_matches_ex(cr, url, host, NULL, 0, resource_type);
}

static int wildcard_match(const char *pat, const char *str) {
	const char *star = NULL;
	const char *retry = NULL;
	while (*str) {
		if (*pat == '*') {
			star = pat++;
			retry = str;
		} else if (*pat == *str) {
			pat++;
			str++;
		} else if (star) {
			pat = star + 1;
			str = ++retry;
		} else {
			return 0;
		}
	}
	while (*pat == '*') pat++;
	return *pat == '\0';
}

int hw_ext_url_match_pattern(const char *pattern, const char *url) {
	if (!pattern || !url || !*pattern || !*url) return 0;
	if (strcmp(pattern, "<all_urls>") == 0) {
		return strstr(url, "://") != NULL;
	}

	const char *sep = strstr(pattern, "://");
	if (!sep) return 0;
	size_t p_scheme_len = (size_t)(sep - pattern);
	const char *phost = sep + 3;
	const char *ppath = strchr(phost, '/');
	size_t p_host_len = ppath ? (size_t)(ppath - phost) : strlen(phost);
	if (!ppath) ppath = "/*";

	const char *usep = strstr(url, "://");
	if (!usep) return 0;
	size_t u_scheme_len = (size_t)(usep - url);
	if (!(p_scheme_len == 1 && pattern[0] == '*')) {
		if (p_scheme_len != u_scheme_len) return 0;
		for (size_t i = 0; i < p_scheme_len; i++) {
			if (tolower((unsigned char)pattern[i]) != tolower((unsigned char)url[i])) return 0;
		}
	} else {
		// Chrome '*' scheme matches http and https only.
		if (!((u_scheme_len == 4 && strncasecmp(url, "http", 4) == 0) ||
		      (u_scheme_len == 5 && strncasecmp(url, "https", 5) == 0))) {
			return 0;
		}
	}

	char uhost[256];
	if (hw_ext_extract_host(url, uhost, sizeof(uhost)) != 0) return 0;

	char phost_buf[256];
	if (p_host_len >= sizeof(phost_buf)) return 0;
	memcpy(phost_buf, phost, p_host_len);
	phost_buf[p_host_len] = '\0';
	for (size_t i = 0; i < p_host_len; i++) {
		phost_buf[i] = (char)tolower((unsigned char)phost_buf[i]);
	}

	if (strcmp(phost_buf, "*") != 0) {
		if (phost_buf[0] == '*' && phost_buf[1] == '.') {
			if (!host_matches_domain(uhost, phost_buf + 2)) return 0;
		} else if (strcmp(uhost, phost_buf) != 0) {
			return 0;
		}
	}

	const char *uhost_start = usep + 3;
	const char *upath = strchr(uhost_start, '/');
	const char *upath_full = upath ? upath : "/";
	return wildcard_match(ppath, upath_full);
}
