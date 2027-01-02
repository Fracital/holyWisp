/*
 * server/reviq.c - Rev.IQ auto-injector and default transparent ad-network domain list.
 */
#include "reviq.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *const REVIQ_DEFAULT_DOMAINS[HW_REVIQ_DEFAULT_DOMAIN_COUNT] = {
    // Rev.IQ & consent/CMP
    "*.rev.iq",
    "rev.iq",
    "*.r9x.in",
    "gvl.inth.app",
    "user.consent.rocks",
    "*.escalated.io",
    // Google Ad Manager / AdSense / DoubleClick / GPT / GA4
    "*.doubleclick.net",
    "doubleclick.net",
    "*.googlesyndication.com",
    "googlesyndication.com",
    "*.googleadservices.com",
    "*.googletagmanager.com",
    "*.googletagservices.com",
    "*.google-analytics.com",
    "*.analytics.google.com",
    "*.adtrafficquality.google",
    "imasdk.googleapis.com",
    "*.2mdn.net",
    "*.ampproject.org",
    // Header bidding / SSPs / Exchanges / Identity
    "*.adnxs.com",
    "*.adnxs-simple.com",
    "*.pubmatic.com",
    "*.rubiconproject.com",
    "*.openx.net",
    "*.criteo.com",
    "*.criteo.net",
    "*.amazon-adsystem.com",
    "*.casalemedia.com",
    "*.indexww.com",
    "*.33across.com",
    "*.3lift.com",
    "*.smartadserver.com",
    "*.sharethrough.com",
    "*.triplelift.com",
    "*.yieldmo.com",
    "*.lijit.com",
    "*.sonobi.com",
    "*.gumgum.com",
    "*.media.net",
    "*.taboola.com",
    "*.outbrain.com",
    "*.teads.tv",
    "*.magnite.com",
    "*.bidswitch.net",
    "*.id5-sync.com",
    "id5-sync.com",
    "*.rlcdn.com",
    "*.adsrvr.org",
    "*.kargo.com",
    "*.risecodes.com",
    "*.onlinemediasolutions.com",
    "*.pubx.ai",
    "*.inmobi.com",
    "*.missena.io",
    "*.sparteo.com",
    "*.smilewanted.com",
    "*.trustedstack.com",
    "*.richaudience.com",
    "*.nexx360.io",
    "*.omni-dex.io",
    "*.servenobids.com",
    "*.yellowblue.io",
    "*.dotomi.com",
    "*.cootlogix.com",
    "*.marphezis.com",
    "*.bbvms.com",
    "bids.ws",
    "*.bids.ws",
    "*.genieesspv.jp",
    "*.gssprt.jp",
    "*.iionads.com",
    "*.apester.com",
    "*.flashtalking.com",
    "*.adform.net",
    "*.serving-sys.com",
    "*.adroll.com",
    "*.stackadapt.com",
    // Diagnostic
    "httpbin.org",
};

#define REVIQ_MAX_FILE_BYTES (256u * 1024u)
#define REVIQ_TAG_MAX        1024
#define REVIQ_AD_HASH_SLOTS  256u

static const unsigned char REVIQ_LOWER[256] = {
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

// Bit 0: token char [A-Za-z0-9._-]; Bit 1: script base extra ('/', ':'); Bit 2: HTML tag delimiter;
// Bit 3: HTML inject trigger ('<', 'd'/'D', 'h'/'H' since valid script_base always starts with "https://").
static const unsigned char REVIQ_CHAR_LUT[256] = {
    ['\t'] = 4, ['\n'] = 4, ['\r'] = 4, [' '] = 4,  ['-'] = 1, ['.'] = 1, ['/'] = 6, [':'] = 2, ['<'] = 8,
    ['>'] = 4,  ['0'] = 1,  ['1'] = 1,  ['2'] = 1,  ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
    ['8'] = 1,  ['9'] = 1,  ['A'] = 1,  ['B'] = 1,  ['C'] = 1, ['D'] = 9, ['E'] = 1, ['F'] = 1, ['G'] = 1,
    ['H'] = 9,  ['I'] = 1,  ['J'] = 1,  ['K'] = 1,  ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1,
    ['Q'] = 1,  ['R'] = 1,  ['S'] = 1,  ['T'] = 1,  ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1,
    ['Z'] = 1,  ['_'] = 1,  ['a'] = 1,  ['b'] = 1,  ['c'] = 1, ['d'] = 9, ['e'] = 1, ['f'] = 1, ['g'] = 1,
    ['h'] = 9,  ['i'] = 1,  ['j'] = 1,  ['k'] = 1,  ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1,
    ['q'] = 1,  ['r'] = 1,  ['s'] = 1,  ['t'] = 1,  ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1,
    ['z'] = 1,
};

typedef struct reviq_ad_slot {
	uint64_t hash;
	const char *domain;
	uint8_t len;
	uint8_t flags; // bit 0: matches subdomains (wildcard), bit 1: matches exact
} reviq_ad_slot;

static pthread_once_t g_ad_hash_once = PTHREAD_ONCE_INIT;
static reviq_ad_slot g_ad_hash[REVIQ_AD_HASH_SLOTS];

static inline uint64_t reviq_hash_lower(const char *s, size_t len) {
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= REVIQ_LOWER[(unsigned char)s[i]];
		h *= 1099511628211ULL;
	}
	return h;
}

static void init_ad_hash(void) {
	for (int i = 0; i < HW_REVIQ_DEFAULT_DOMAIN_COUNT; i++) {
		const char *pat = REVIQ_DEFAULT_DOMAINS[i];
		if (strcmp(pat, "httpbin.org") == 0) continue;
		uint8_t flag = 2u; // exact
		if (pat[0] == '*' && pat[1] == '.') {
			pat += 2;
			flag = 3u; // wildcard matches exact and subdomains
		}
		size_t len = strlen(pat);
		uint64_t h = reviq_hash_lower(pat, len);
		size_t slot = (size_t)h & (REVIQ_AD_HASH_SLOTS - 1u);
		for (;;) {
			reviq_ad_slot *s = &g_ad_hash[slot];
			if (!s->domain) {
				s->hash = h;
				s->domain = pat;
				s->len = (uint8_t)len;
				s->flags = flag;
				break;
			}
			if (s->hash == h && s->len == len && memcmp(s->domain, pat, len) == 0) {
				s->flags |= flag;
				break;
			}
			slot = (slot + 1u) & (REVIQ_AD_HASH_SLOTS - 1u);
		}
	}
}

static int hostlist_contains_exact(const hw_hostlist *dst, const char *cmp, size_t clen) {
	unsigned char c0 = clen ? ((unsigned char)cmp[0] | 0x20u) : 0u;
	for (int i = 0; i < dst->count; i++) {
		if (dst->len[i] == clen && (clen == 0 || ((unsigned char)dst->pool[dst->off[i]] | 0x20u) == c0) &&
		    strncasecmp(dst->pool + dst->off[i], cmp, clen) == 0) {
			return 1;
		}
	}
	return 0;
}

int hw_reviq_apply_default_domains(hw_hostlist *dst) {
	if (!dst) {
		errno = EINVAL;
		return -1;
	}
	for (int i = 0; i < HW_REVIQ_DEFAULT_DOMAIN_COUNT; i++) {
		const char *pat = REVIQ_DEFAULT_DOMAINS[i];
		const char *cmp = (pat[0] == '*' && pat[1] == '.') ? pat + 1 : pat;
		size_t clen = strlen(cmp);
		if (hostlist_contains_exact(dst, cmp, clen)) continue;
		if (hw_hostlist_add(dst, pat) != 0) return -1;
	}
	return 0;
}

int hw_reviq_is_ad_domain(const char *host, size_t host_len) {
	if (!host || host_len == 0) return 0;
	while (host_len > 0 && host[host_len - 1] == '.') host_len--;
	if (host_len == 0) return 0;

	pthread_once(&g_ad_hash_once, init_ad_hash);

	// Lowercase into stack buffer when host fits; otherwise fall back to lowercase on demand.
	char low_buf[HW_REVIQ_HOST_LEN];
	const char *hstr = host;
	if (host_len <= sizeof(low_buf)) {
		for (size_t i = 0; i < host_len; i++) low_buf[i] = (char)REVIQ_LOWER[(unsigned char)host[i]];
		hstr = low_buf;
	}

	// Probe full host first (exact or wildcard), then parent suffixes (wildcard only).
	int is_exact = 1;
	size_t start = 0;
	while (start < host_len) {
		size_t slen = host_len - start;
		if (slen <= 255u) {
			const char *sub = hstr + start;
			uint64_t h = 14695981039346656037ULL;
			if (hstr == low_buf) {
				for (size_t i = 0; i < slen; i++) {
					h ^= (unsigned char)sub[i];
					h *= 1099511628211ULL;
				}
			} else {
				h = reviq_hash_lower(sub, slen);
			}
			size_t slot = (size_t)h & (REVIQ_AD_HASH_SLOTS - 1u);
			for (;;) {
				const reviq_ad_slot *s = &g_ad_hash[slot];
				if (!s->domain) break;
				if (s->hash == h && s->len == slen) {
					if ((is_exact || (s->flags & 1u)) &&
					    (hstr == low_buf ? memcmp(s->domain, sub, slen) == 0
					                     : strncasecmp(s->domain, sub, slen) == 0)) {
						return 1;
					}
				}
				slot = (slot + 1u) & (REVIQ_AD_HASH_SLOTS - 1u);
			}
		}
		const char *dot = memchr(hstr + start, '.', host_len - start);
		if (!dot) break;
		start = (size_t)(dot - hstr) + 1u;
		is_exact = 0;
	}
	return 0;
}

void hw_reviq_cfg_defaults(hw_reviq_cfg *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	memcpy(cfg->script_base, HW_REVIQ_DEFAULT_SCRIPT_BASE, sizeof(HW_REVIQ_DEFAULT_SCRIPT_BASE));
}

static inline int valid_token_len(const char *s, size_t *len_out) {
	if (!s || !s[0]) return 0;
	size_t i = 0;
	for (; s[i]; i++) {
		if ((REVIQ_CHAR_LUT[(unsigned char)s[i]] & 1u) == 0) return 0;
	}
	if (len_out) *len_out = i;
	return 1;
}

int hw_reviq_valid_token(const char *s) {
	return valid_token_len(s, NULL);
}

static int valid_script_base_len(const char *url, size_t *len_out) {
	if (!url || memcmp(url, "https://", 8) != 0) return 0;
	size_t i = 8;
	for (; url[i]; i++) {
		if (i >= HW_REVIQ_SCRIPT_BASE_LEN) return 0;
		if ((REVIQ_CHAR_LUT[(unsigned char)url[i]] & 3u) == 0) return 0;
	}
	if (i <= 8) return 0;
	if (len_out) *len_out = i;
	return 1;
}

static int normalize_host_pattern_len(const char *in, char out[HW_REVIQ_HOST_LEN], size_t *len_out, int allow_wildcard) {
	if (!in || !in[0]) return -1;
	const char *p = in;
	int wildcard = 0;
	if (allow_wildcard && p[0] == '*' && p[1] == '.') {
		wildcard = 1;
		p += 2;
	}
	size_t plen = strlen(p);
	// Incoming HTTP Host headers may carry an explicit `:port` (e.g. `fracit.al:443`).
	if (!allow_wildcard) {
		const char *colon = memchr(p, ':', plen);
		if (colon && colon > p && colon[1] != '\0') {
			const char *last = colon;
			for (const char *q = colon + 1; q < p + plen; q++) {
				if (*q == ':') last = q;
			}
			int all_digits = 1;
			for (const char *d = last + 1; d < p + plen; d++) {
				if (*d < '0' || *d > '9') {
					all_digits = 0;
					break;
				}
			}
			if (all_digits && last > p && last[1] != '\0') plen = (size_t)(last - p);
		}
	}
	if (plen == 0) return -1;
	size_t min_pos = wildcard ? 2u : 0u;
	size_t total = plen + min_pos;
	if (total == 0 || total >= HW_REVIQ_HOST_LEN) return -1;
	size_t pos = 0;
	if (wildcard) {
		out[pos++] = '*';
		out[pos++] = '.';
	}
	for (size_t i = 0; i < plen; i++) {
		unsigned char ch = (unsigned char)p[i];
		if ((REVIQ_CHAR_LUT[ch] & 1u) == 0) return -1;
		out[pos++] = (char)REVIQ_LOWER[ch];
	}
	while (pos > min_pos && out[pos - 1] == '.') pos--;
	if (pos <= min_pos) return -1;
	out[pos] = '\0';
	if (len_out) *len_out = pos;
	return 0;
}

int hw_reviq_cfg_set_default_site(hw_reviq_cfg *cfg, const char *site_id) {
	if (!cfg) {
		errno = EINVAL;
		return -1;
	}
	if (!site_id || !site_id[0]) {
		cfg->default_site_id[0] = '\0';
		return 0;
	}
	size_t slen = 0;
	if (!valid_token_len(site_id, &slen) || slen >= sizeof(cfg->default_site_id)) {
		errno = EINVAL;
		return -1;
	}
	memcpy(cfg->default_site_id, site_id, slen + 1);
	return 0;
}

int hw_reviq_cfg_set_script_base(hw_reviq_cfg *cfg, const char *url) {
	size_t ulen = 0;
	if (!cfg || !valid_script_base_len(url, &ulen)) {
		errno = EINVAL;
		return -1;
	}
	memcpy(cfg->script_base, url, ulen + 1);
	return 0;
}

int hw_reviq_cfg_add_host(hw_reviq_cfg *cfg, const char *host, const char *site_id) {
	if (!cfg || !host) {
		errno = EINVAL;
		return -1;
	}
	char norm_host[HW_REVIQ_HOST_LEN];
	size_t hlen = 0;
	if (normalize_host_pattern_len(host, norm_host, &hlen, 1) != 0) {
		errno = EINVAL;
		return -1;
	}
	int disabled = 0;
	size_t slen = 0;
	if (!site_id || !site_id[0] || strcasecmp(site_id, "off") == 0 || strcasecmp(site_id, "disabled") == 0) {
		disabled = 1;
	} else if (!valid_token_len(site_id, &slen) || slen >= HW_REVIQ_SITE_ID_LEN) {
		errno = EINVAL;
		return -1;
	}

	int idx = -1;
	for (int i = 0; i < cfg->host_count; i++) {
		if (strcmp(cfg->hosts[i].host, norm_host) == 0) {
			idx = i;
			break;
		}
	}
	if (idx < 0) {
		if (cfg->host_count >= HW_REVIQ_MAX_HOSTS) {
			errno = ENOSPC;
			return -1;
		}
		idx = cfg->host_count++;
	}
	memcpy(cfg->hosts[idx].host, norm_host, hlen + 1);
	cfg->hosts[idx].disabled = disabled;
	if (disabled) {
		cfg->hosts[idx].site_id[0] = '\0';
	} else {
		memcpy(cfg->hosts[idx].site_id, site_id, slen + 1);
	}
	return 0;
}

static char *trim_span(char *s) {
	while (*s == ' ' || *s == '\t') s++;
	size_t len = strlen(s);
	while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
		s[--len] = '\0';
	}
	return s;
}

int hw_reviq_cfg_load_text(hw_reviq_cfg *cfg, const char *text) {
	if (!cfg || !text) {
		errno = EINVAL;
		return -1;
	}
	hw_reviq_cfg tmp;
	hw_reviq_cfg_defaults(&tmp);

	const char *p = text;
	while (*p) {
		const char *end = p;
		while (*end && *end != '\n') end++;
		size_t len = (size_t)(end - p);
		if (len >= 1024) {
			errno = EINVAL;
			return -1;
		}
		char line[1024];
		memcpy(line, p, len);
		line[len] = '\0';
		p = *end ? end + 1 : end;

		char *s = trim_span(line);
		if (!s[0] || s[0] == '#') continue;

		char *eq = strchr(s, '=');
		if (!eq) {
			errno = EINVAL;
			return -1;
		}
		*eq = '\0';
		char *key = trim_span(s);
		char *val = trim_span(eq + 1);
		if (!key[0]) {
			errno = EINVAL;
			return -1;
		}

		if (strcasecmp(key, "enabled") == 0) {
			if (strcasecmp(val, "1") == 0 || strcasecmp(val, "true") == 0 || strcasecmp(val, "yes") == 0 ||
			    strcasecmp(val, "on") == 0) {
				tmp.enabled = 1;
			} else if (strcasecmp(val, "0") == 0 || strcasecmp(val, "false") == 0 || strcasecmp(val, "no") == 0 ||
			           strcasecmp(val, "off") == 0) {
				tmp.enabled = 0;
			} else {
				errno = EINVAL;
				return -1;
			}
		} else if (strcasecmp(key, "site_id") == 0 || strcasecmp(key, "default_site_id") == 0) {
			if (hw_reviq_cfg_set_default_site(&tmp, val) != 0) return -1;
		} else if (strcasecmp(key, "script_base") == 0) {
			if (hw_reviq_cfg_set_script_base(&tmp, val) != 0) return -1;
		} else if (strncasecmp(key, "host.", 5) == 0 && key[5]) {
			if (hw_reviq_cfg_add_host(&tmp, key + 5, val) != 0) return -1;
		} else {
			errno = EINVAL;
			return -1;
		}
	}

	*cfg = tmp;
	return 0;
}

int hw_reviq_cfg_load_file(hw_reviq_cfg *cfg, const char *path) {
	if (!cfg || !path) {
		errno = EINVAL;
		return -1;
	}
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return -1;
	}
	long sz = ftell(f);
	if (sz < 0 || (size_t)sz > REVIQ_MAX_FILE_BYTES) {
		fclose(f);
		errno = EFBIG;
		return -1;
	}
	if (fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return -1;
	}
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		errno = ENOMEM;
		return -1;
	}
	size_t nread = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
	int err = ferror(f);
	fclose(f);
	if (err || nread != (size_t)sz) {
		free(buf);
		errno = EIO;
		return -1;
	}
	buf[nread] = '\0';
	int rc = hw_reviq_cfg_load_text(cfg, buf);
	free(buf);
	return rc;
}

static int resolve_site_id_norm(const hw_reviq_cfg *cfg, const char *norm_host, size_t hlen, int has_host,
                                char *out_site_id, size_t cap, size_t *out_len) {
	const hw_reviq_host_entry *matched = NULL;
	if (has_host) {
		// Single pass: exact match returns immediately; track first wildcard match as fallback.
		for (int i = 0; i < cfg->host_count; i++) {
			const hw_reviq_host_entry *e = &cfg->hosts[i];
			if (e->host[0] != '*') {
				if (strcmp(e->host, norm_host) == 0) {
					matched = e;
					break;
				}
			} else if (!matched && e->host[1] == '.') {
				const char *suffix = e->host + 1; // ".example.com"
				size_t slen = strlen(suffix);
				if (hlen > slen && memcmp(norm_host + hlen - slen, suffix, slen) == 0) {
					matched = e;
				}
			}
		}
	}

	const char *site_id = matched ? (matched->disabled ? NULL : matched->site_id) : cfg->default_site_id;
	if (!site_id || !site_id[0]) return 0;
	size_t slen = 0;
	if (!valid_token_len(site_id, &slen)) {
		errno = EINVAL;
		return -1;
	}
	if (slen + 1 > cap) {
		errno = ENOSPC;
		return -1;
	}
	memcpy(out_site_id, site_id, slen + 1);
	if (out_len) *out_len = slen;
	return 1;
}

int hw_reviq_resolve_site_id(const hw_reviq_cfg *cfg, const char *host, char *out_site_id, size_t cap) {
	if (!cfg || !out_site_id || cap == 0) {
		errno = EINVAL;
		return -1;
	}
	out_site_id[0] = '\0';
	if (!cfg->enabled) return 0;

	char norm_host[HW_REVIQ_HOST_LEN];
	size_t hlen = 0;
	int has_host = 0;
	if (host && host[0]) {
		if (normalize_host_pattern_len(host, norm_host, &hlen, 0) != 0) {
			errno = EINVAL;
			return -1;
		}
		has_host = 1;
	}
	return resolve_site_id_norm(cfg, norm_host, hlen, has_host, out_site_id, cap, NULL);
}

static inline int eq_ci_at(const uint8_t *buf, const char *needle_low, size_t nlen) {
	for (size_t j = 1; j < nlen; j++) {
		if (REVIQ_LOWER[buf[j]] != (unsigned char)needle_low[j]) return 0;
	}
	return 1;
}

// Single-pass scan over HTML: checks idempotency markers ("data-reviq-site" and script_base)
// while locating the first <head ...> (preferred) or </head> injection offset.
// Returns 1 if safe to inject with *pos set, 0 if marker already present or no head tag found.
static int scan_html_for_inject(const uint8_t *html, size_t html_len, const char *base, size_t base_len, size_t *pos) {
	static const char marker[] = "data-reviq-site";
	const size_t marker_len = sizeof(marker) - 1u;

	char base_low[HW_REVIQ_SCRIPT_BASE_LEN];
	for (size_t i = 0; i < base_len; i++) base_low[i] = (char)REVIQ_LOWER[(unsigned char)base[i]];

	int found_open = 0;
	int open_unterminated = 0;
	size_t open_pos = 0;
	int found_close = 0;
	size_t close_pos = 0;

	// Phase 1: locate <head ...> or </head> while checking markers.
	size_t i = 0;
	while (i < html_len) {
		while (i < html_len && (REVIQ_CHAR_LUT[html[i]] & 8u) == 0) i++;
		if (i >= html_len) break;
		uint8_t c = html[i];
		if (c == '<') {
			if (i + 6 <= html_len && REVIQ_LOWER[html[i + 1]] == 'h' && REVIQ_LOWER[html[i + 2]] == 'e' &&
			    REVIQ_LOWER[html[i + 3]] == 'a' && REVIQ_LOWER[html[i + 4]] == 'd' &&
			    (REVIQ_CHAR_LUT[html[i + 5]] & 4u)) {
				// Advance to closing '>' respecting single/double quoted attributes.
				uint8_t quote = 0;
				size_t j = i + 5;
				while (j < html_len) {
					uint8_t ch = html[j];
					if (quote) {
						if (ch == quote) quote = 0;
					} else if (ch == '"' || ch == '\'') {
						quote = ch;
					} else if (ch == '>') {
						open_pos = j + 1;
						found_open = 1;
						i = open_pos;
						break;
					}
					j++;
				}
				if (found_open) break;
				// Unterminated <head tag: do not inject inside broken markup.
				open_unterminated = 1;
				return 0;
			}
			if (!found_close && i + 7 <= html_len && html[i + 1] == '/' && REVIQ_LOWER[html[i + 2]] == 'h' &&
			    REVIQ_LOWER[html[i + 3]] == 'e' && REVIQ_LOWER[html[i + 4]] == 'a' &&
			    REVIQ_LOWER[html[i + 5]] == 'd') {
				size_t j = i + 6;
				while (j < html_len && (html[j] == ' ' || html[j] == '\t' || html[j] == '\r' || html[j] == '\n')) j++;
				if (j < html_len && html[j] == '>') {
					close_pos = i;
					found_close = 1;
				}
			}
		} else if ((c | 0x20u) == 'd') {
			if (i + marker_len <= html_len && eq_ci_at(html + i, marker, marker_len)) return 0;
		} else {
			if (i + base_len <= html_len && eq_ci_at(html + i, base_low, base_len)) return 0;
		}
		i++;
	}

	if (open_unterminated || (!found_open && !found_close)) return 0;

	// Phase 2 (after <head> found): skip '<' checks and scan only for 'd'/'D' and 'h'/'H' markers.
	if (found_open) {
		size_t min_len = base_len < marker_len ? base_len : marker_len;
		while (i + min_len <= html_len) {
			uint8_t cl = html[i] | 0x20u;
			if (cl == 'd') {
				if (i + marker_len <= html_len && eq_ci_at(html + i, marker, marker_len)) return 0;
			} else if (cl == 'h') {
				if (i + base_len <= html_len && eq_ci_at(html + i, base_low, base_len)) return 0;
			}
			i++;
		}
		*pos = open_pos;
		return 1;
	}
	*pos = close_pos;
	return 1;
}

int hw_reviq_inject_head(const hw_reviq_cfg *cfg, const char *host, const uint8_t *html, size_t html_len, uint8_t **out,
                         size_t *out_len) {
	if (!out || !out_len) {
		errno = EINVAL;
		return -1;
	}
	*out = NULL;
	*out_len = 0;

	if (!cfg || !cfg->enabled || !html || html_len == 0) return 0;

	// Normalize host once and reuse for both site resolution and data-reviq-host attribute.
	char norm_host[HW_REVIQ_HOST_LEN];
	size_t hlen = 0;
	int has_host = 0;
	if (host && host[0]) {
		if (normalize_host_pattern_len(host, norm_host, &hlen, 0) != 0) {
			errno = EINVAL;
			return -1;
		}
		has_host = 1;
	}

	char site_id[HW_REVIQ_SITE_ID_LEN];
	size_t site_len = 0;
	int r = resolve_site_id_norm(cfg, norm_host, hlen, has_host, site_id, sizeof(site_id), &site_len);
	if (r <= 0) return r;

	const char *base = cfg->script_base[0] ? cfg->script_base : HW_REVIQ_DEFAULT_SCRIPT_BASE;
	size_t base_len = 0;
	if (!valid_script_base_len(base, &base_len)) {
		errno = EINVAL;
		return -1;
	}

	size_t inject_pos = 0;
	if (!scan_html_for_inject(html, html_len, base, base_len, &inject_pos)) return 0;

	// Format tag with direct memcpy instead of snprintf.
	static const char pfx[] = "<script async src=\"";
	static const char mid1[] = "?id=";
	static const char mid2[] = "\" data-reviq-site=\"";
	static const char mid3[] = "\" data-reviq-host=\"";
	static const char sfx[] = "\"></script>";

	size_t tag_len = (sizeof(pfx) - 1u) + base_len + (sizeof(mid1) - 1u) + site_len + (sizeof(mid2) - 1u) + site_len +
	                 (has_host ? ((sizeof(mid3) - 1u) + hlen) : 0u) + (sizeof(sfx) - 1u);
	if (tag_len >= REVIQ_TAG_MAX) {
		errno = ENOSPC;
		return -1;
	}
	if (html_len > SIZE_MAX - tag_len - 1) {
		errno = EOVERFLOW;
		return -1;
	}

	size_t new_len = html_len + tag_len;
	uint8_t *buf = malloc(new_len + 1);
	if (!buf) {
		errno = ENOMEM;
		return -1;
	}
	memcpy(buf, html, inject_pos);
	uint8_t *w = buf + inject_pos;
	memcpy(w, pfx, sizeof(pfx) - 1u);
	w += sizeof(pfx) - 1u;
	memcpy(w, base, base_len);
	w += base_len;
	memcpy(w, mid1, sizeof(mid1) - 1u);
	w += sizeof(mid1) - 1u;
	memcpy(w, site_id, site_len);
	w += site_len;
	memcpy(w, mid2, sizeof(mid2) - 1u);
	w += sizeof(mid2) - 1u;
	memcpy(w, site_id, site_len);
	w += site_len;
	if (has_host) {
		memcpy(w, mid3, sizeof(mid3) - 1u);
		w += sizeof(mid3) - 1u;
		memcpy(w, norm_host, hlen);
		w += hlen;
	}
	memcpy(w, sfx, sizeof(sfx) - 1u);
	w += sizeof(sfx) - 1u;
	memcpy(w, html + inject_pos, html_len - inject_pos);
	buf[new_len] = '\0';

	*out = buf;
	*out_len = new_len;
	return 1;
}
