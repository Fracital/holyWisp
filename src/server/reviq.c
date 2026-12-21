/*
 * server/reviq.c - Rev.IQ auto-injector and default transparent ad-network domain list.
 */
#include "reviq.h"

#include <ctype.h>
#include <errno.h>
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

static int hostlist_contains_exact(const hw_hostlist *dst, const char *pat) {
	const char *cmp = (pat[0] == '*' && pat[1] == '.') ? pat + 1 : pat;
	size_t clen = strlen(cmp);
	for (int i = 0; i < dst->count; i++) {
		if (dst->len[i] == clen && strncasecmp(dst->pool + dst->off[i], cmp, clen) == 0) return 1;
	}
	return 0;
}

int hw_reviq_apply_default_domains(hw_hostlist *dst) {
	if (!dst) {
		errno = EINVAL;
		return -1;
	}
	for (int i = 0; i < HW_REVIQ_DEFAULT_DOMAIN_COUNT; i++) {
		if (hostlist_contains_exact(dst, REVIQ_DEFAULT_DOMAINS[i])) continue;
		if (hw_hostlist_add(dst, REVIQ_DEFAULT_DOMAINS[i]) != 0) return -1;
	}
	return 0;
}

int hw_reviq_is_ad_domain(const char *host, size_t host_len) {
	if (!host || host_len == 0) return 0;
	while (host_len > 0 && host[host_len - 1] == '.') host_len--;
	if (host_len == 0) return 0;
	for (int i = 0; i < HW_REVIQ_DEFAULT_DOMAIN_COUNT; i++) {
		const char *pat = REVIQ_DEFAULT_DOMAINS[i];
		if (strcmp(pat, "httpbin.org") == 0) continue;
		if (pat[0] == '*' && pat[1] == '.') {
			const char *suf = pat + 2;
			size_t slen = strlen(suf);
			if (host_len == slen && strncasecmp(host, suf, slen) == 0) return 1;
			if (host_len > slen + 1 && host[host_len - slen - 1] == '.' &&
			    strncasecmp(host + host_len - slen, suf, slen) == 0) {
				return 1;
			}
		} else {
			size_t plen = strlen(pat);
			if (host_len == plen && strncasecmp(host, pat, plen) == 0) return 1;
		}
	}
	return 0;
}

void hw_reviq_cfg_defaults(hw_reviq_cfg *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	snprintf(cfg->script_base, sizeof(cfg->script_base), "%s", HW_REVIQ_DEFAULT_SCRIPT_BASE);
}

static int is_token_char(unsigned char ch) {
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' ||
	       ch == '.';
}

int hw_reviq_valid_token(const char *s) {
	if (!s || !s[0]) return 0;
	for (size_t i = 0; s[i]; i++) {
		if (!is_token_char((unsigned char)s[i])) return 0;
	}
	return 1;
}

static int valid_script_base(const char *url) {
	if (!url) return 0;
	if (strncmp(url, "https://", 8) != 0) return 0;
	size_t len = strlen(url);
	if (len <= 8 || len >= HW_REVIQ_SCRIPT_BASE_LEN) return 0;
	for (size_t i = 8; i < len; i++) {
		unsigned char ch = (unsigned char)url[i];
		if (!is_token_char(ch) && ch != '/' && ch != ':') return 0;
	}
	return 1;
}

static int normalize_host_pattern(const char *in, char out[HW_REVIQ_HOST_LEN], int allow_wildcard) {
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
		const char *colon = strrchr(p, ':');
		if (colon && colon > p && colon[1] != '\0') {
			int all_digits = 1;
			for (const char *d = colon + 1; *d; d++) {
				if (*d < '0' || *d > '9') {
					all_digits = 0;
					break;
				}
			}
			if (all_digits) plen = (size_t)(colon - p);
		}
	}
	if (plen == 0) return -1;
	for (size_t i = 0; i < plen; i++) {
		if (!is_token_char((unsigned char)p[i])) return -1;
	}
	size_t total = plen + (wildcard ? 2u : 0u);
	if (total == 0 || total >= HW_REVIQ_HOST_LEN) return -1;
	size_t pos = 0;
	if (wildcard) {
		out[pos++] = '*';
		out[pos++] = '.';
	}
	for (size_t i = 0; i < plen; i++) out[pos++] = (char)tolower((unsigned char)p[i]);
	while (pos > (wildcard ? 2u : 0u) && out[pos - 1] == '.') pos--;
	if (pos <= (wildcard ? 2u : 0u)) return -1;
	out[pos] = '\0';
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
	if (!hw_reviq_valid_token(site_id) || strlen(site_id) >= sizeof(cfg->default_site_id)) {
		errno = EINVAL;
		return -1;
	}
	snprintf(cfg->default_site_id, sizeof(cfg->default_site_id), "%s", site_id);
	return 0;
}

int hw_reviq_cfg_set_script_base(hw_reviq_cfg *cfg, const char *url) {
	if (!cfg || !valid_script_base(url)) {
		errno = EINVAL;
		return -1;
	}
	snprintf(cfg->script_base, sizeof(cfg->script_base), "%s", url);
	return 0;
}

int hw_reviq_cfg_add_host(hw_reviq_cfg *cfg, const char *host, const char *site_id) {
	if (!cfg || !host) {
		errno = EINVAL;
		return -1;
	}
	char norm_host[HW_REVIQ_HOST_LEN];
	if (normalize_host_pattern(host, norm_host, 1) != 0) {
		errno = EINVAL;
		return -1;
	}
	int disabled = 0;
	if (!site_id || !site_id[0] || strcasecmp(site_id, "off") == 0 || strcasecmp(site_id, "disabled") == 0) {
		disabled = 1;
	} else if (!hw_reviq_valid_token(site_id) || strlen(site_id) >= HW_REVIQ_SITE_ID_LEN) {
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
	snprintf(cfg->hosts[idx].host, sizeof(cfg->hosts[idx].host), "%s", norm_host);
	cfg->hosts[idx].disabled = disabled;
	if (disabled) {
		cfg->hosts[idx].site_id[0] = '\0';
	} else {
		snprintf(cfg->hosts[idx].site_id, sizeof(cfg->hosts[idx].site_id), "%s", site_id);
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
	char *buf = calloc((size_t)sz + 1, 1);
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
	int rc = hw_reviq_cfg_load_text(cfg, buf);
	free(buf);
	return rc;
}

int hw_reviq_resolve_site_id(const hw_reviq_cfg *cfg, const char *host, char *out_site_id, size_t cap) {
	if (!cfg || !out_site_id || cap == 0) {
		errno = EINVAL;
		return -1;
	}
	out_site_id[0] = '\0';
	if (!cfg->enabled) return 0;

	char norm_host[HW_REVIQ_HOST_LEN];
	int has_host = 0;
	if (host && host[0]) {
		if (normalize_host_pattern(host, norm_host, 0) != 0) {
			errno = EINVAL;
			return -1;
		}
		has_host = 1;
	}

	const hw_reviq_host_entry *matched = NULL;
	if (has_host) {
		size_t hlen = strlen(norm_host);
		// Exact match takes precedence over wildcard match.
		for (int i = 0; i < cfg->host_count; i++) {
			const hw_reviq_host_entry *e = &cfg->hosts[i];
			if (e->host[0] != '*' && strcmp(e->host, norm_host) == 0) {
				matched = e;
				break;
			}
		}
		if (!matched) {
			for (int i = 0; i < cfg->host_count; i++) {
				const hw_reviq_host_entry *e = &cfg->hosts[i];
				if (e->host[0] == '*' && e->host[1] == '.') {
					const char *suffix = e->host + 1; // ".example.com"
					size_t slen = strlen(suffix);
					if (hlen > slen && strcmp(norm_host + hlen - slen, suffix) == 0) {
						matched = e;
						break;
					}
				}
			}
		}
	}

	const char *site_id = NULL;
	if (matched) {
		if (matched->disabled) return 0;
		site_id = matched->site_id;
	} else {
		site_id = cfg->default_site_id;
	}
	if (!site_id || !site_id[0]) return 0;
	if (!hw_reviq_valid_token(site_id)) {
		errno = EINVAL;
		return -1;
	}
	size_t slen = strlen(site_id);
	if (slen + 1 > cap) {
		errno = ENOSPC;
		return -1;
	}
	memcpy(out_site_id, site_id, slen + 1);
	return 1;
}

static int mem_icontains(const uint8_t *hay, size_t hay_len, const char *needle) {
	size_t nlen = strlen(needle);
	if (nlen == 0 || nlen > hay_len) return 0;
	unsigned char f_lo = (unsigned char)tolower((unsigned char)needle[0]);
	unsigned char f_hi = (unsigned char)toupper((unsigned char)needle[0]);
	size_t limit = hay_len - nlen;
	for (size_t i = 0; i <= limit; i++) {
		if (hay[i] != f_lo && hay[i] != f_hi) continue;
		size_t j = 1;
		while (j < nlen && tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle[j])) j++;
		if (j == nlen) return 1;
	}
	return 0;
}

static int is_tag_delim(uint8_t ch) {
	return ch == '>' || ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '/';
}

// Find injection byte offset in html: right after <head ...> (skipping <header>), or right before
// </head>. Returns 1 with *pos set if found, 0 if neither tag exists.
static int find_head_inject_pos(const uint8_t *html, size_t html_len, size_t *pos) {
	// Pass 1: opening <head> or <head ...>
	for (size_t i = 0; i + 6 <= html_len; i++) {
		if (html[i] != '<') continue;
		if (tolower((unsigned char)html[i + 1]) == 'h' && tolower((unsigned char)html[i + 2]) == 'e' &&
		    tolower((unsigned char)html[i + 3]) == 'a' && tolower((unsigned char)html[i + 4]) == 'd' &&
		    is_tag_delim(html[i + 5])) {
			// Advance to closing '>' respecting single/double quoted attributes.
			uint8_t quote = 0;
			for (size_t j = i + 5; j < html_len; j++) {
				uint8_t ch = html[j];
				if (quote) {
					if (ch == quote) quote = 0;
				} else if (ch == '"' || ch == '\'') {
					quote = ch;
				} else if (ch == '>') {
					*pos = j + 1;
					return 1;
				}
			}
			// Unterminated <head tag: do not inject inside broken markup.
			return 0;
		}
	}

	// Pass 2: closing </head>
	for (size_t i = 0; i + 7 <= html_len; i++) {
		if (html[i] != '<' || html[i + 1] != '/') continue;
		if (tolower((unsigned char)html[i + 2]) == 'h' && tolower((unsigned char)html[i + 3]) == 'e' &&
		    tolower((unsigned char)html[i + 4]) == 'a' && tolower((unsigned char)html[i + 5]) == 'd') {
			size_t j = i + 6;
			while (j < html_len && (html[j] == ' ' || html[j] == '\t' || html[j] == '\r' || html[j] == '\n')) j++;
			if (j < html_len && html[j] == '>') {
				*pos = i;
				return 1;
			}
		}
	}
	return 0;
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

	char site_id[HW_REVIQ_SITE_ID_LEN];
	int r = hw_reviq_resolve_site_id(cfg, host, site_id, sizeof(site_id));
	if (r <= 0) return r;

	char norm_host[HW_REVIQ_HOST_LEN];
	int has_host = 0;
	if (host && host[0]) {
		if (normalize_host_pattern(host, norm_host, 0) != 0) {
			errno = EINVAL;
			return -1;
		}
		has_host = 1;
	}

	const char *base = cfg->script_base[0] ? cfg->script_base : HW_REVIQ_DEFAULT_SCRIPT_BASE;
	if (!valid_script_base(base)) {
		errno = EINVAL;
		return -1;
	}

	// Idempotency: skip if a Rev.IQ tag or script base is already present.
	if (mem_icontains(html, html_len, "data-reviq-site") || mem_icontains(html, html_len, base)) return 0;

	size_t inject_pos = 0;
	if (!find_head_inject_pos(html, html_len, &inject_pos)) return 0;

	char tag[REVIQ_TAG_MAX];
	int n;
	if (has_host) {
		n = snprintf(tag, sizeof(tag),
		             "<script async src=\"%s?id=%s\" data-reviq-site=\"%s\" data-reviq-host=\"%s\"></script>", base,
		             site_id, site_id, norm_host);
	} else {
		n = snprintf(tag, sizeof(tag), "<script async src=\"%s?id=%s\" data-reviq-site=\"%s\"></script>", base, site_id,
		             site_id);
	}
	if (n <= 0 || (size_t)n >= sizeof(tag)) {
		errno = ENOSPC;
		return -1;
	}
	size_t tag_len = (size_t)n;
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
	memcpy(buf + inject_pos, tag, tag_len);
	memcpy(buf + inject_pos + tag_len, html + inject_pos, html_len - inject_pos);
	buf[new_len] = '\0';

	*out = buf;
	*out_len = new_len;
	return 1;
}
