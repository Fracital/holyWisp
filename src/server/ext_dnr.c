/*
 * src/server/ext_dnr.c - Chrome declarativeNetRequest rule compiler, matcher, and match patterns.
 *
 * Implements Chrome's documented urlFilter grammar (||domain^, |prefix, suffix|, *, ^ separator),
 * POSIX ERE regexFilter, requestDomains/excludedRequestDomains, resourceTypes bitmasks, and
 * priority + action precedence (allow/allowAllRequests > block > upgradeScheme > redirect > modifyHeaders).
 */
#include "ext_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const unsigned char HW_ASCII_LOWER[256] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
    0x40, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
    0x60, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x7b, 0x7c, 0x7d, 0x7e, 0x7f,
    0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
    0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f,
    0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
    0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
    0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf,
    0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf,
    0xe0, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};

// Bit 0: valid fast-domain char ([A-Za-z0-9.-]); Bit 1: POSIX ERE metacharacter;
// Bit 2: URL authority delimiter ('\0', '/', '?', '#', '@', ':').
static const unsigned char HW_DNR_CHAR_LUT[256] = {
    [0] = 4,   ['/'] = 4, ['?'] = 6, ['#'] = 4, ['@'] = 4, [':'] = 4,
    ['.'] = 3, ['-'] = 1, ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
    ['8'] = 1, ['9'] = 1, ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1,
    ['I'] = 1, ['J'] = 1, ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1,
    ['S'] = 1, ['T'] = 1, ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['a'] = 1, ['b'] = 1,
    ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1,
    ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1,
    ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1, ['+'] = 2, ['*'] = 2, ['^'] = 2, ['$'] = 2, ['{'] = 2, ['}'] = 2,
    ['('] = 2, [')'] = 2, ['|'] = 2, ['['] = 2, [']'] = 2, ['\\'] = 2,
};

static inline unsigned char ascii_lower(unsigned char c) {
	return HW_ASCII_LOWER[c];
}

static inline int ascii_eq_ci_len(const char *a, const char *lit, size_t n) {
	for (size_t i = 0; i < n; i++) {
		if (HW_ASCII_LOWER[(unsigned char)a[i]] != (unsigned char)lit[i]) return 0;
	}
	return a[n] == '\0';
}

uint32_t hw_ext_resource_type_from_str(const char *name) {
	if (!name) return 0;
	unsigned char c0 = HW_ASCII_LOWER[(unsigned char)name[0]];
	switch (c0) {
	case 'm':
		if (ascii_eq_ci_len(name, "main_frame", 10)) return HW_EXT_RES_MAIN_FRAME;
		if (ascii_eq_ci_len(name, "media", 5)) return HW_EXT_RES_MEDIA;
		return 0;
	case 's':
		if (ascii_eq_ci_len(name, "sub_frame", 9)) return HW_EXT_RES_SUB_FRAME;
		if (ascii_eq_ci_len(name, "stylesheet", 10)) return HW_EXT_RES_STYLESHEET;
		if (ascii_eq_ci_len(name, "script", 6)) return HW_EXT_RES_SCRIPT;
		return 0;
	case 'i':
		return ascii_eq_ci_len(name, "image", 5) ? HW_EXT_RES_IMAGE : 0;
	case 'f':
		return ascii_eq_ci_len(name, "font", 4) ? HW_EXT_RES_FONT : 0;
	case 'o':
		if (ascii_eq_ci_len(name, "object", 6)) return HW_EXT_RES_OBJECT;
		if (ascii_eq_ci_len(name, "other", 5)) return HW_EXT_RES_OTHER;
		return 0;
	case 'x':
		return ascii_eq_ci_len(name, "xmlhttprequest", 14) ? HW_EXT_RES_XMLHTTPREQUEST : 0;
	case 'p':
		return ascii_eq_ci_len(name, "ping", 4) ? HW_EXT_RES_PING : 0;
	case 'c':
		return ascii_eq_ci_len(name, "csp_report", 10) ? HW_EXT_RES_CSP_REPORT : 0;
	case 'w':
		return ascii_eq_ci_len(name, "websocket", 9) ? HW_EXT_RES_WEBSOCKET : 0;
	default:
		return 0;
	}
}

uint32_t hw_ext_request_method_from_str(const char *name) {
	if (!name) return 0;
	unsigned char c0 = HW_ASCII_LOWER[(unsigned char)name[0]];
	switch (c0) {
	case 'g':
		return (HW_ASCII_LOWER[(unsigned char)name[1]] == 'e' && HW_ASCII_LOWER[(unsigned char)name[2]] == 't' &&
		        name[3] == '\0')
		           ? HW_EXT_METHOD_GET
		           : 0;
	case 'p':
		if (ascii_eq_ci_len(name, "post", 4)) return HW_EXT_METHOD_POST;
		if (ascii_eq_ci_len(name, "put", 3)) return HW_EXT_METHOD_PUT;
		if (ascii_eq_ci_len(name, "patch", 5)) return HW_EXT_METHOD_PATCH;
		return 0;
	case 'd':
		return ascii_eq_ci_len(name, "delete", 6) ? HW_EXT_METHOD_DELETE : 0;
	case 'h':
		return ascii_eq_ci_len(name, "head", 4) ? HW_EXT_METHOD_HEAD : 0;
	case 'o':
		return ascii_eq_ci_len(name, "options", 7) ? HW_EXT_METHOD_OPTIONS : 0;
	default:
		return 0;
	}
}

const char *hw_ext_dnr_action_name(enum hw_ext_dnr_action_type action) {
	switch (action) {
	case HW_EXT_DNR_ALLOW:
		return "allow";
	case HW_EXT_DNR_ALLOW_ALL_REQUESTS:
		return "allowAllRequests";
	case HW_EXT_DNR_BLOCK:
		return "block";
	case HW_EXT_DNR_UPGRADE_SCHEME:
		return "upgradeScheme";
	case HW_EXT_DNR_REDIRECT:
		return "redirect";
	case HW_EXT_DNR_MODIFY_HEADERS:
		return "modifyHeaders";
	case HW_EXT_DNR_NONE:
	default:
		return "none";
	}
}

int hw_ext_dnr_action_rank(enum hw_ext_dnr_action_type action) {
	static const int8_t RANKS[] = {
	    [HW_EXT_DNR_NONE] = 99,
	    [HW_EXT_DNR_ALLOW] = 0,
	    [HW_EXT_DNR_ALLOW_ALL_REQUESTS] = 0,
	    [HW_EXT_DNR_BLOCK] = 1,
	    [HW_EXT_DNR_UPGRADE_SCHEME] = 2,
	    [HW_EXT_DNR_REDIRECT] = 3,
	    [HW_EXT_DNR_MODIFY_HEADERS] = 4,
	};
	unsigned idx = (unsigned)action;
	return (idx < sizeof(RANKS) / sizeof(RANKS[0])) ? RANKS[idx] : 99;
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

static inline const char *find_scheme_sep(const char *s) {
	// Fast-path common http:// and https:// prefixes with zero LUT loads.
	if (((unsigned char)s[0] | 0x20u) == 'h' && ((unsigned char)s[1] | 0x20u) == 't' &&
	    ((unsigned char)s[2] | 0x20u) == 't' && ((unsigned char)s[3] | 0x20u) == 'p') {
		if (s[4] == ':' && s[5] == '/' && s[6] == '/') return s + 4;
		if (((unsigned char)s[4] | 0x20u) == 's' && s[5] == ':' && s[6] == '/' && s[7] == '/') return s + 5;
	}
	return strstr(s, "://");
}

int hw_ext_extract_host(const char *url, char *out, size_t cap) {
	if (!url || !out || cap == 0) return -1;
	const char *sep = find_scheme_sep(url);
	if (!sep) return -1;
	const char *p = sep + 3;

	// Single-pass authority scan using bit 2 of HW_DNR_CHAR_LUT to skip hostname bytes in 1 branch.
	const char *scan = p;
	const char *colon = NULL;
	for (;;) {
		while ((HW_DNR_CHAR_LUT[(unsigned char)*scan] & 4u) == 0) scan++;
		unsigned char c = (unsigned char)*scan;
		if (c == '@') {
			p = scan + 1;
			colon = NULL;
			scan++;
		} else if (c == ':') {
			if (!colon) colon = scan;
			scan++;
		} else {
			break;
		}
	}
	if (p == scan) return -1;

	const char *end = scan;
	if (*p == '[') {
		const char *rb = memchr(p, ']', (size_t)(end - p));
		if (!rb) return -1;
		end = rb + 1;
	} else if (colon && colon >= p) {
		end = colon;
	}

	size_t hlen = (size_t)(end - p);
	while (hlen > 0 && p[hlen - 1] == '.') hlen--;
	if (hlen == 0 || hlen + 1u > cap) return -1;
	for (size_t i = 0; i < hlen; i++) {
		out[i] = (char)HW_ASCII_LOWER[(unsigned char)p[i]];
	}
	out[hlen] = '\0';
	return 0;
}

static inline int host_matches_domain_lower_len(const char *host, size_t hl, const char *domain_lower, size_t dl) {
	if (dl == 0 || hl < dl) return 0;
	if (hl > dl && host[hl - dl - 1] != '.') return 0;

	const char *tail = host + (hl - dl);
	// Compare backward so distinct TLDs and right-most labels reject first.
	for (size_t i = dl; i-- > 0;) {
		if (HW_ASCII_LOWER[(unsigned char)tail[i]] != (unsigned char)domain_lower[i]) return 0;
	}
	return 1;
}

static void normalize_domain_list(char list[HW_EXT_MAX_RULE_DOMAINS][HW_EXT_MAX_DOMAIN_LEN],
                                  uint8_t lens[HW_EXT_MAX_RULE_DOMAINS], size_t count) {
	for (size_t i = 0; i < count; i++) {
		char *d = list[i];
		size_t dl = strlen(d);
		while (dl > 0 && d[dl - 1] == '.') dl--;
		for (size_t j = 0; j < dl; j++) d[j] = (char)HW_ASCII_LOWER[(unsigned char)d[j]];
		d[dl] = '\0';
		lens[i] = (uint8_t)dl;
	}
}

static inline int domain_list_matches(const char list[HW_EXT_MAX_RULE_DOMAINS][HW_EXT_MAX_DOMAIN_LEN],
                                      const uint8_t lens[HW_EXT_MAX_RULE_DOMAINS], size_t count, const char *host,
                                      size_t hl) {
	for (size_t i = 0; i < count; i++) {
		if (host_matches_domain_lower_len(host, hl, list[i], lens[i])) return 1;
	}
	return 0;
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
	if (anchor_domain) {
		static const char pfx[] = "^[a-zA-Z-]+://([a-zA-Z0-9-]+\\.)*";
		size_t pfx_len = sizeof(pfx) - 1u;
		if (pos + pfx_len + 1u > cap) return -1;
		memcpy(out, pfx, pfx_len);
		pos = pfx_len;
	} else if (anchor_start) {
		if (pos + 2u > cap) return -1;
		out[pos++] = '^';
	}

	static const char sep[] = "([^A-Za-z0-9_.%-]|$)";
	size_t sep_len = sizeof(sep) - 1u;
	for (size_t i = 0; i < flen; i++) {
		unsigned char ch = (unsigned char)p[i];
		if (ch == '*') {
			if (pos + 3u > cap) return -1;
			out[pos++] = '.';
			out[pos++] = '*';
		} else if (ch == '^') {
			if (pos + sep_len + 1u > cap) return -1;
			memcpy(out + pos, sep, sep_len);
			pos += sep_len;
		} else if (HW_DNR_CHAR_LUT[ch] & 2u) {
			if (pos + 3u > cap) return -1;
			out[pos++] = '\\';
			out[pos++] = (char)ch;
		} else {
			if (pos + 2u > cap) return -1;
			out[pos++] = (char)ch;
		}
	}

	if (anchor_end) {
		if (pos + 2u > cap) return -1;
		out[pos++] = '$';
	}
	out[pos] = '\0';
	return 0;
}

// Detect pure domain-anchor patterns (`||domain^` or `||domain` with no `*`, extra `^`,
// path, or trailing `|`) so matching skips POSIX regcomp/regexec and checks host_matches_domain().
static int try_extract_fast_domain(const char *filter, char out[HW_EXT_MAX_DOMAIN_LEN], size_t *len_out) {
	if (!filter || filter[0] != '|' || filter[1] != '|') return 0;
	const char *p = filter + 2;
	size_t len = strlen(p);
	if (len > 0 && p[len - 1] == '^') len--;
	if (len == 0 || len >= HW_EXT_MAX_DOMAIN_LEN) return 0;
	if (p[0] == '.' || p[len - 1] == '.') return 0;

	unsigned char prev = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)p[i];
		if ((HW_DNR_CHAR_LUT[ch] & 1u) == 0) return 0;
		if (ch == '.' && prev == '.') return 0;
		out[i] = (char)HW_ASCII_LOWER[ch];
		prev = ch;
	}
	out[len] = '\0';
	if (len_out) *len_out = len;
	return 1;
}

int hw_ext_dnr_compile_rule(const hw_ext_dnr_rule *spec, hw_ext_compiled_rule *out, char *err, size_t err_cap) {
	if (!spec || !out) return -1;
	memset(out, 0, sizeof(*out));
	out->spec = *spec;
	if (out->spec.priority <= 0) out->spec.priority = 1;
	normalize_domain_list(out->spec.request_domains, out->request_domain_len, out->spec.request_domain_count);
	normalize_domain_list(out->spec.excluded_request_domains, out->excluded_request_domain_len,
	                      out->spec.excluded_request_domain_count);
	normalize_domain_list(out->spec.initiator_domains, out->initiator_domain_len, out->spec.initiator_domain_count);
	normalize_domain_list(out->spec.excluded_initiator_domains, out->excluded_initiator_domain_len,
	                      out->spec.excluded_initiator_domain_count);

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

int hw_ext_dnr_rule_matches_ex(const hw_ext_compiled_rule *cr, const char *url, const char *host,
                               const char *initiator_host, uint32_t method_mask, uint32_t resource_type) {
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

	size_t hl = 0;
	int have_hl = 0;
	if (cr->has_fast_domain) {
		if (!host || !*host) return 0;
		hl = strlen(host);
		have_hl = 1;
		if (!host_matches_domain_lower_len(host, hl, cr->fast_domain, cr->fast_domain_len)) {
			return 0;
		}
	}

	if (r->request_domain_count > 0) {
		if (!host || !*host) return 0;
		if (!have_hl) {
			hl = strlen(host);
			have_hl = 1;
		}
		if (!domain_list_matches(r->request_domains, cr->request_domain_len, r->request_domain_count, host, hl)) {
			return 0;
		}
	}
	if (r->excluded_request_domain_count > 0 && host && *host) {
		if (!have_hl) {
			hl = strlen(host);
			have_hl = 1;
		}
		if (domain_list_matches(r->excluded_request_domains, cr->excluded_request_domain_len,
		                        r->excluded_request_domain_count, host, hl)) {
			return 0;
		}
	}
	if (r->initiator_domain_count > 0) {
		if (!initiator_host || !*initiator_host) return 0;
		size_t il = strlen(initiator_host);
		if (!domain_list_matches(r->initiator_domains, cr->initiator_domain_len, r->initiator_domain_count,
		                         initiator_host, il)) {
			return 0;
		}
	}
	if (r->excluded_initiator_domain_count > 0 && initiator_host && *initiator_host) {
		size_t il = strlen(initiator_host);
		if (domain_list_matches(r->excluded_initiator_domains, cr->excluded_initiator_domain_len,
		                        r->excluded_initiator_domain_count, initiator_host, il)) {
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

int hw_ext_dnr_rule_matches(const hw_ext_compiled_rule *cr, const char *url, const char *host, uint32_t resource_type) {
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
	if (pattern[0] == '<' && strcmp(pattern, "<all_urls>") == 0) {
		return find_scheme_sep(url) != NULL;
	}

	const char *sep = find_scheme_sep(pattern);
	if (!sep) return 0;
	size_t p_scheme_len = (size_t)(sep - pattern);
	const char *phost = sep + 3;
	const char *ppath = strchr(phost, '/');
	size_t p_host_len = ppath ? (size_t)(ppath - phost) : strlen(phost);
	if (!ppath) ppath = "/*";

	const char *usep = find_scheme_sep(url);
	if (!usep) return 0;
	size_t u_scheme_len = (size_t)(usep - url);
	if (!(p_scheme_len == 1 && pattern[0] == '*')) {
		if (p_scheme_len != u_scheme_len) return 0;
		for (size_t i = 0; i < p_scheme_len; i++) {
			if (HW_ASCII_LOWER[(unsigned char)pattern[i]] != HW_ASCII_LOWER[(unsigned char)url[i]]) return 0;
		}
	} else {
		// Chrome '*' scheme matches http and https only.
		if (!((u_scheme_len == 4 || u_scheme_len == 5) && HW_ASCII_LOWER[(unsigned char)url[0]] == 'h' &&
		      HW_ASCII_LOWER[(unsigned char)url[1]] == 't' && HW_ASCII_LOWER[(unsigned char)url[2]] == 't' &&
		      HW_ASCII_LOWER[(unsigned char)url[3]] == 'p' &&
		      (u_scheme_len == 4 || HW_ASCII_LOWER[(unsigned char)url[4]] == 's'))) {
			return 0;
		}
	}

	// Extract lowercased URL host inline without re-scanning scheme.
	const char *p = usep + 3;
	const char *scan = p;
	const char *colon = NULL;
	const char *upath = NULL;
	for (;;) {
		unsigned char c = (unsigned char)*scan;
		if (c == '\0' || c == '?' || c == '#') break;
		if (c == '/') {
			upath = scan;
			break;
		}
		if (c == '@') {
			p = scan + 1;
			colon = NULL;
		} else if (c == ':' && !colon) {
			colon = scan;
		}
		scan++;
	}
	if (p == scan) return 0;
	const char *uend = scan;
	if (*p == '[') {
		const char *rb = memchr(p, ']', (size_t)(uend - p));
		if (!rb) return 0;
		uend = rb + 1;
	} else if (colon && colon >= p) {
		uend = colon;
	}
	size_t u_host_len = (size_t)(uend - p);
	while (u_host_len > 0 && p[u_host_len - 1] == '.') u_host_len--;
	if (u_host_len == 0 || u_host_len >= 256u) return 0;

	char uhost[256];
	for (size_t i = 0; i < u_host_len; i++) {
		uhost[i] = (char)HW_ASCII_LOWER[(unsigned char)p[i]];
	}
	uhost[u_host_len] = '\0';

	if (p_host_len >= 256u) return 0;
	char phost_buf[256];
	for (size_t i = 0; i < p_host_len; i++) {
		phost_buf[i] = (char)HW_ASCII_LOWER[(unsigned char)phost[i]];
	}
	phost_buf[p_host_len] = '\0';

	if (!(p_host_len == 1 && phost_buf[0] == '*')) {
		if (p_host_len >= 2 && phost_buf[0] == '*' && phost_buf[1] == '.') {
			if (!host_matches_domain_lower_len(uhost, u_host_len, phost_buf + 2, p_host_len - 2u)) return 0;
		} else if (u_host_len != p_host_len || memcmp(uhost, phost_buf, p_host_len) != 0) {
			return 0;
		}
	}

	return wildcard_match(ppath, upath ? upath : "/");
}
