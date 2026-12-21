/*
 * server/holt_guard.c - native Holt client guard (_cv cookie v0x03) and stateless Wisp ticket
 * verification (holt-wisp-v1).
 */
#include "holt_guard.h"

#include "holywisp/aead.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static void secure_zero(void *p, size_t n) {
	volatile uint8_t *v = (volatile uint8_t *)p;
	while (n--) *v++ = 0;
}

static int b64url_val(unsigned char c) {
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '-') return 62;
	if (c == '_') return 63;
	return -1;
}

static int b64url_encode(const uint8_t *in, size_t len, char *out, size_t out_cap) {
	static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	size_t o = 0;
	for (size_t i = 0; i < len; i += 3) {
		uint32_t v = ((uint32_t)in[i]) << 16;
		if (i + 1 < len) v |= ((uint32_t)in[i + 1]) << 8;
		if (i + 2 < len) v |= (uint32_t)in[i + 2];
		if (o + 4 >= out_cap) return -1;
		out[o++] = T[(v >> 18) & 63];
		out[o++] = T[(v >> 12) & 63];
		if (i + 1 < len) out[o++] = T[(v >> 6) & 63];
		if (i + 2 < len) out[o++] = T[v & 63];
	}
	if (o >= out_cap) return -1;
	out[o] = '\0';
	return (int)o;
}

static int b64url_decode(const char *in, size_t len, uint8_t *out, size_t out_cap) {
	while (len > 0 && in[len - 1] == '=') len--;
	size_t i = 0, o = 0;
	while (i < len) {
		size_t rem = len - i;
		if (rem == 1) return -1;
		int a = b64url_val((unsigned char)in[i]);
		int b = b64url_val((unsigned char)in[i + 1]);
		if (a < 0 || b < 0) return -1;
		if (o >= out_cap) return -1;
		out[o++] = (uint8_t)((a << 2) | (b >> 4));
		if (rem >= 3) {
			int c = b64url_val((unsigned char)in[i + 2]);
			if (c < 0) return -1;
			if (o >= out_cap) return -1;
			out[o++] = (uint8_t)(((b & 0x0f) << 4) | (c >> 2));
			if (rem >= 4) {
				int d = b64url_val((unsigned char)in[i + 3]);
				if (d < 0) return -1;
				if (o >= out_cap) return -1;
				out[o++] = (uint8_t)(((c & 0x03) << 6) | d);
			}
		}
		i += 4;
	}
	return (int)o;
}

static int is_b64url_char(char c) {
	return isalnum((unsigned char)c) || c == '-' || c == '_';
}

static int strcasestr_ascii(const char *hay, const char *needle) {
	if (!hay || !needle || !*needle) return 0;
	size_t nlen = strlen(needle);
	for (const char *p = hay; *p; p++) {
		size_t i = 0;
		while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nlen) return 1;
	}
	return 0;
}

static void derive_domain_key(const char *secret, const char *domain, uint8_t key_out[32]) {
	hw_hmac_sha256((const uint8_t *)secret, strlen(secret), domain, strlen(domain), key_out);
}

const char *hw_holt_resolve_secret(const char *site_secret) {
	if (site_secret && *site_secret) return site_secret;
	const char *env = getenv("HOLT_GUARD_SECRET");
	if (env && *env) return env;
	env = getenv("HOLT_CV_SECRET");
	if (env && *env) return env;
	env = getenv("HOLT_SECRET");
	if (env && *env) return env;
	return NULL;
}

int hw_holt_ua_family(const char *ua, char *out, size_t cap) {
	if (!out || cap < 16) return -1;
	const char *s = ua ? ua : "";
	const char *browser = strcasestr_ascii(s, "Edg/")                                         ? "edge"
	                      : strcasestr_ascii(s, "OPR/")                                       ? "opera"
	                      : strcasestr_ascii(s, "Firefox/")                                   ? "ff"
	                      : (strcasestr_ascii(s, "Chrome/") || strcasestr_ascii(s, "CriOS/")) ? "cr"
	                      : strcasestr_ascii(s, "Safari/")                                    ? "sf"
	                                                                                          : "other";
	const char *os = strcasestr_ascii(s, "CrOS") ? "cros"
	                 : (strcasestr_ascii(s, "iPhone") || strcasestr_ascii(s, "iPad") || strcasestr_ascii(s, "iPod"))
	                     ? "ios"
	                 : strcasestr_ascii(s, "Android")                                        ? "and"
	                 : strcasestr_ascii(s, "Windows")                                        ? "win"
	                 : (strcasestr_ascii(s, "Macintosh") || strcasestr_ascii(s, "Mac OS X")) ? "mac"
	                 : strcasestr_ascii(s, "Linux")                                          ? "lin"
	                                                                                         : "other";
	int n = snprintf(out, cap, "%s|%s", browser, os);
	return (n >= 0 && (size_t)n < cap) ? 0 : -1;
}

static void ua_hash_bytes(const char *ua, const uint8_t key[32], uint8_t out8[8]) {
	char fam[32];
	char msg[48];
	uint8_t digest[32];
	if (hw_holt_ua_family(ua, fam, sizeof(fam)) != 0) snprintf(fam, sizeof(fam), "other|other");
	int n = snprintf(msg, sizeof(msg), "ua:%s", fam);
	hw_hmac_sha256(key, 32, msg, (size_t)(n > 0 ? n : 0), digest);
	memcpy(out8, digest, 8);
}

static int extract_referer_host(const char *referer, char *host_out, size_t cap) {
	if (!referer || !*referer || !host_out || cap == 0) return -1;
	const char *p = strstr(referer, "://");
	p = p ? p + 3 : referer;
	const char *slash = strpbrk(p, "/?#");
	size_t len = slash ? (size_t)(slash - p) : strlen(p);
	const char *at = memchr(p, '@', len);
	if (at) {
		len -= (size_t)(at + 1 - p);
		p = at + 1;
	}
	const char *colon = memchr(p, ':', len);
	if (colon) len = (size_t)(colon - p);
	if (len == 0 || len >= cap) return -1;
	for (size_t i = 0; i < len; i++) host_out[i] = (char)tolower((unsigned char)p[i]);
	host_out[len] = '\0';
	return 0;
}

static int host_matches_domain(const char *host, const char *domain) {
	size_t hlen = strlen(host);
	size_t dlen = strlen(domain);
	if (hlen == dlen) return strcasecmp(host, domain) == 0;
	if (hlen > dlen && host[hlen - dlen - 1] == '.') return strcasecmp(host + hlen - dlen, domain) == 0;
	return 0;
}

static const char *FILTER_VENDOR_DOMAINS[] = {
    "securly.com",
    "securly.io",
    "goguardian.com",
    "lightspeedsystems.com",
    "lsfilter.com",
    "relay.school",
    "catchon.com",
    "lsclassroom.com",
    "lsrelayaccess.com",
    "lsaccess.me",
    "lsurl.me",
    "bark.us",
    "gaggle.net",
    "linewize.net",
    "linewize.com",
    "familyzone.com",
    "contentkeeper.com",
    "blocksi.net",
    "appcontext.app",
    "iboss.com",
    "ibosscloud.com",
    "ibossgov.com",
    "myiboss.net",
    "ibosstest.com",
    "hapara.com",
    "lanschool.com",
    "lenovosoftware.com",
    "stone-ware.com",
    "deledao.com",
    "aristotleinsight.com",
    "smoothwall.com",
    "fortiguard.com",
    "fortinet.net",
    "brightcloud.com",
    "zscaler.com",
    "cisco.com",
    "opendns.com",
    "opendnstest.com",
    "checkumbrella.com",
    "internetbadguys.com",
    "umbrella.com",
    "paloaltonetworks.com",
    "classifier.talon-sec.com",
    "classifier-auf.talon-sec.com",
    "studentontask.com",
    "imperosoftware.com",
    "imtlazarus.com",
    "interclasscloud.com",
    "loilonote.app",
    "loilo.tv",
    "mobileguardian.com",
    "classroom.cloud",
    "netsupportsoftware.com",
    "analytics-events.apis.classlink.com",
    "analytics-log.classlink.io",
    "site.com",
};

int hw_holt_is_filter_vendor_referer(const char *referer) {
	char host[256];
	if (extract_referer_host(referer, host, sizeof(host)) != 0) return 0;
	size_t n = sizeof(FILTER_VENDOR_DOMAINS) / sizeof(FILTER_VENDOR_DOMAINS[0]);
	for (size_t i = 0; i < n; i++) {
		if (host_matches_domain(host, FILTER_VENDOR_DOMAINS[i])) return 1;
	}
	return 0;
}

static const char *SCRAPER_UA_TOKENS[] = {
    "curl",
    "wget",
    "python-requests",
    "python-urllib",
    "aiohttp",
    "httpx",
    "go-http-client",
    "java/",
    "okhttp",
    "axios",
    "node-fetch",
    "undici",
    "got/",
    "libwww-perl",
    "scrapy",
    "headlesschrome",
    "phantomjs",
    "slimerjs",
    "playwright",
    "puppeteer",
    "selenium",
    "webdriver",
    "cypress",
    "electron/",
    "ahrefsbot",
    "semrushbot",
    "mj12bot",
    "dotbot",
    "petalbot",
    "bytespider",
    "gptbot",
    "claudebot",
    "ccbot",
    "facebookexternalhit",
    "twitterbot",
    "discordbot",
    "slackbot",
    "whatsapp",
    "telegrambot",
    "mediapartners-google",
    "googlebot",
    "bingbot",
    "yandexbot",
    "baiduspider",
    "duckduckbot",
};

int hw_holt_is_obvious_scraper_ua(const char *ua) {
	if (!ua || !*ua) return 0;
	size_t n = sizeof(SCRAPER_UA_TOKENS) / sizeof(SCRAPER_UA_TOKENS[0]);
	for (size_t i = 0; i < n; i++) {
		if (strcasestr_ascii(ua, SCRAPER_UA_TOKENS[i])) return 1;
	}
	return 0;
}

int hw_holt_is_bypass_path(const char *path) {
	if (!path || !*path) return 0;
	if (strncmp(path, "/_holt/", 7) == 0 || strcmp(path, "/_holt") == 0) return 1;
	if (strncmp(path, "/.well-known/", 13) == 0) return 1;
	const char *q = strchr(path, '?');
	size_t plen = q ? (size_t)(q - path) : strlen(path);
	if ((plen == 7 && strncmp(path, "/health", 7) == 0) || (plen == 6 && strncmp(path, "/stats", 6) == 0) ||
	    (plen == 18 && strncmp(path, "/webtransport.json", 18) == 0) ||
	    (plen == 11 && strncmp(path, "/robots.txt", 11) == 0) ||
	    (plen == 12 && strncmp(path, "/favicon.ico", 12) == 0)) {
		return 1;
	}
	const char *slash = NULL;
	const char *dot = NULL;
	for (size_t i = 0; i < plen; i++) {
		if (path[i] == '/') slash = path + i;
		if (path[i] == '.') dot = path + i;
	}
	if (!dot || (slash && dot < slash)) return 0;
	size_t elen = (size_t)((path + plen) - dot);
	static const char *const EXTS[] = {
	    ".js",  ".mjs", ".css",  ".png",   ".jpg", ".jpeg", ".gif", ".webp",
	    ".svg", ".ico", ".woff", ".woff2", ".ttf", ".wasm", ".map", ".json",
	};
	for (size_t i = 0; i < sizeof(EXTS) / sizeof(EXTS[0]); i++) {
		if (strlen(EXTS[i]) == elen && strncasecmp(dot, EXTS[i], elen) == 0) return 1;
	}
	return 0;
}

int hw_holt_read_cv_cookie(const char *cookie_hdr, char *out, size_t cap) {
	if (!cookie_hdr || !*cookie_hdr || !out || cap == 0) return -1;
	const char *p = cookie_hdr;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (!*p) break;
		const char *eq = strchr(p, '=');
		const char *semi = strchr(p, ';');
		if (!eq || (semi && semi < eq)) {
			if (!semi) break;
			p = semi + 1;
			continue;
		}
		size_t nlen = (size_t)(eq - p);
		while (nlen > 0 && (p[nlen - 1] == ' ' || p[nlen - 1] == '\t')) nlen--;
		if (nlen == 3 && strncmp(p, "_cv", 3) == 0) {
			const char *v = eq + 1;
			while (*v == ' ' || *v == '\t') v++;
			const char *vend = semi ? semi : (v + strlen(v));
			while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
			size_t vlen = (size_t)(vend - v);
			if (vlen == 0 || vlen >= cap) return -1;
			memcpy(out, v, vlen);
			out[vlen] = '\0';
			return 0;
		}
		if (!semi) break;
		p = semi + 1;
	}
	return -1;
}

int hw_holt_seal_cv_cookie(const char *secret, uint8_t kind, uint32_t exp_sec, const char *user_agent, char *val_out,
                           size_t val_cap) {
	if (!secret || !*secret || !val_out || val_cap < 88) return -1;
	uint8_t key[32];
	derive_domain_key(secret, "holt-cv-v3", key);

	uint8_t iv[HW_AEAD_NONCE];
	uint8_t plain[HW_HOLT_CV_PLAIN_LEN];
	if (hw_sys_random(iv, sizeof(iv)) != 0 || hw_sys_random(plain + 13, sizeof(plain) - 13) != 0) {
		secure_zero(key, sizeof(key));
		secure_zero(plain, sizeof(plain));
		return -1;
	}
	plain[0] = kind;
	plain[1] = (uint8_t)(exp_sec >> 24);
	plain[2] = (uint8_t)(exp_sec >> 16);
	plain[3] = (uint8_t)(exp_sec >> 8);
	plain[4] = (uint8_t)(exp_sec);
	ua_hash_bytes(user_agent, key, plain + 5);

	uint8_t raw[HW_HOLT_CV_RAW_LEN];
	uint8_t aad[1] = {HW_HOLT_CV_VERSION};
	raw[0] = HW_HOLT_CV_VERSION;
	memcpy(raw + 1, iv, HW_AEAD_NONCE);
	hw_chacha20poly1305_seal(key, iv, aad, sizeof(aad), plain, sizeof(plain), raw + 1 + HW_AEAD_NONCE);
	secure_zero(key, sizeof(key));
	secure_zero(plain, sizeof(plain));
	return b64url_encode(raw, sizeof(raw), val_out, val_cap) >= 0 ? 0 : -1;
}

int hw_holt_open_cv_cookie(const char *secret, const char *val, const char *user_agent, uint32_t now_sec,
                           hw_holt_cv_result *out) {
	if (!secret || !*secret || !val || !*val || !out) return -1;
	memset(out, 0, sizeof(*out));
	uint8_t raw[HW_HOLT_CV_RAW_LEN + 8];
	int n = b64url_decode(val, strlen(val), raw, sizeof(raw));
	if (n != HW_HOLT_CV_RAW_LEN || raw[0] != HW_HOLT_CV_VERSION) return -1;

	uint8_t key[32];
	uint8_t plain[HW_HOLT_CV_PLAIN_LEN];
	uint8_t aad[1] = {HW_HOLT_CV_VERSION};
	derive_domain_key(secret, "holt-cv-v3", key);
	/* hw_chacha20poly1305_open expects len = ciphertext + 16-byte tag. */
	if (hw_chacha20poly1305_open(key, raw + 1, aad, sizeof(aad), raw + 1 + HW_AEAD_NONCE,
	                             HW_HOLT_CV_PLAIN_LEN + HW_AEAD_TAG, plain) != 0) {
		secure_zero(key, sizeof(key));
		return -1;
	}
	uint8_t kind = plain[0];
	uint32_t exp_sec = ((uint32_t)plain[1] << 24) | ((uint32_t)plain[2] << 16) | ((uint32_t)plain[3] << 8) |
	                   (uint32_t)plain[4];
	if (kind != HW_HOLT_CV_PASS && kind != HW_HOLT_CV_DTEMP && kind != HW_HOLT_CV_DPERM) {
		secure_zero(key, sizeof(key));
		secure_zero(plain, sizeof(plain));
		return -1;
	}
	if (now_sec == 0) now_sec = (uint32_t)time(NULL);
	if (exp_sec <= now_sec) {
		secure_zero(key, sizeof(key));
		secure_zero(plain, sizeof(plain));
		return -1;
	}
	uint8_t want_ua[8];
	ua_hash_bytes(user_agent, key, want_ua);
	int ua_ok = hw_ct_equal(plain + 5, want_ua, 8);
	secure_zero(key, sizeof(key));
	secure_zero(plain, sizeof(plain));
	if (!ua_ok) return -1;

	out->kind = kind;
	out->exp_sec = exp_sec;
	return 0;
}

int hw_holt_normalize_wisp_net(const char *raw_ip, char *out, size_t cap) {
	if (!raw_ip || !out || cap < 32) return -1;
	while (*raw_ip == ' ' || *raw_ip == '\t') raw_ip++;
	const char *ip = raw_ip;
	if (strncasecmp(ip, "::ffff:", 7) == 0) ip += 7;
	unsigned a = 0, b = 0, c = 0, d = 0;
	char extra = 0;
	if (sscanf(ip, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) == 4 && a <= 255u && b <= 255u && c <= 255u && d <= 255u) {
		int n = snprintf(out, cap, "%u.%u.%u.0/24", a, b, c);
		return (n >= 0 && (size_t)n < cap) ? 0 : -1;
	}
	if (!strchr(ip, ':')) return -1;
	uint16_t groups[8] = {0};
	char buf[128];
	size_t len = strlen(ip);
	while (len > 0 && (ip[len - 1] == ' ' || ip[len - 1] == '\t')) len--;
	if (len == 0 || len >= sizeof(buf)) return -1;
	memcpy(buf, ip, len);
	buf[len] = '\0';

	char *dbl = strstr(buf, "::");
	if (dbl) {
		if (strstr(dbl + 2, "::")) return -1;
		*dbl = '\0';
		char *left = buf;
		char *right = dbl + 2;
		uint16_t lg[8] = {0}, rg[8] = {0};
		size_t ln = 0, rn = 0;
		for (char *p = left; *p;) {
			if (ln >= 8) return -1;
			char *end = NULL;
			unsigned long v = strtoul(p, &end, 16);
			if (end == p || v > 0xffffu || (*end != ':' && *end != '\0')) return -1;
			lg[ln++] = (uint16_t)v;
			p = (*end == ':') ? end + 1 : end;
		}
		for (char *p = right; *p;) {
			if (rn >= 8) return -1;
			char *end = NULL;
			unsigned long v = strtoul(p, &end, 16);
			if (end == p || v > 0xffffu || (*end != ':' && *end != '\0')) return -1;
			rg[rn++] = (uint16_t)v;
			p = (*end == ':') ? end + 1 : end;
		}
		if (ln + rn > 8) return -1;
		for (size_t i = 0; i < ln; i++) groups[i] = lg[i];
		for (size_t i = 0; i < rn; i++) groups[8 - rn + i] = rg[i];
	} else {
		size_t idx = 0;
		for (char *p = buf; *p;) {
			if (idx >= 8) return -1;
			char *end = NULL;
			unsigned long v = strtoul(p, &end, 16);
			if (end == p || v > 0xffffu || (*end != ':' && *end != '\0')) return -1;
			groups[idx++] = (uint16_t)v;
			p = (*end == ':') ? end + 1 : end;
		}
		if (idx != 8) return -1;
	}
	int n = snprintf(out, cap, "%04x:%04x:%04x:%04x::/64", groups[0], groups[1], groups[2], groups[3]);
	return (n >= 0 && (size_t)n < cap) ? 0 : -1;
}

static void wisp_ip_tag(const char *ip, const uint8_t key[32], char tag_out[16]) {
	char net[64];
	if (!ip || hw_holt_normalize_wisp_net(ip, net, sizeof(net)) != 0) {
		snprintf(tag_out, 16, "*");
		return;
	}
	char msg[80];
	int n = snprintf(msg, sizeof(msg), "ip:%s", net);
	uint8_t digest[32];
	hw_hmac_sha256(key, 32, msg, (size_t)(n > 0 ? n : 0), digest);
	for (int i = 0; i < 6; i++) snprintf(tag_out + i * 2, 3, "%02x", digest[i]);
	tag_out[12] = '\0';
}

int hw_holt_extract_wisp_ticket(const char *uri, char *token_out, size_t token_cap) {
	if (!uri || !token_out || token_cap == 0) return 0;
	const char *p = uri;
	while ((p = strstr(p, "/s/")) != NULL) {
		const char *s = p + 3;
		size_t b = 0;
		while (is_b64url_char(s[b])) b++;
		if (b >= 16 && b <= 180 && s[b] == '.') {
			size_t m = 0;
			while (is_b64url_char(s[b + 1 + m])) m++;
			char after = s[b + 1 + m];
			if (m >= 40 && m <= 46 && (after == '\0' || after == '/' || after == '?')) {
				size_t tlen = b + 1 + m;
				if (tlen >= token_cap) return 0;
				memcpy(token_out, s, tlen);
				token_out[tlen] = '\0';
				return 1;
			}
		}
		p += 3;
	}
	return 0;
}

int hw_holt_mint_wisp_ticket(const char *secret, const char *user_agent, const char *ip, uint32_t ttl_sec,
                             int64_t now_ms, char *token_out, size_t token_cap, int64_t *exp_ms_out, char *nonce_out,
                             size_t nonce_cap) {
	if (!secret || !*secret || !token_out || token_cap < 128) return -1;
	if (ttl_sec == 0) ttl_sec = 1800;
	if (ttl_sec < 30) ttl_sec = 30;
	if (ttl_sec > 86400) ttl_sec = 86400;
	if (now_ms <= 0) {
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		now_ms = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	}
	int64_t exp_sec = (now_ms / 1000) + (int64_t)ttl_sec;
	uint8_t key[32];
	derive_domain_key(secret, "holt-wisp-v1", key);

	char ua_fam[32];
	if (hw_holt_ua_family(user_agent, ua_fam, sizeof(ua_fam)) != 0) snprintf(ua_fam, sizeof(ua_fam), "other|other");
	char ip_tag[16];
	wisp_ip_tag(ip, key, ip_tag);

	uint8_t nraw[6];
	if (hw_sys_random(nraw, sizeof(nraw)) != 0) {
		secure_zero(key, sizeof(key));
		return -1;
	}
	char nonce[16];
	if (b64url_encode(nraw, sizeof(nraw), nonce, sizeof(nonce)) < 0) {
		secure_zero(key, sizeof(key));
		return -1;
	}

	char body_plain[128];
	int pn = snprintf(body_plain, sizeof(body_plain), "1,%lld,%s,%s,%s", (long long)exp_sec, ua_fam, ip_tag, nonce);
	if (pn <= 0 || (size_t)pn >= sizeof(body_plain)) {
		secure_zero(key, sizeof(key));
		return -1;
	}
	char body_b64[192];
	int blen = b64url_encode((const uint8_t *)body_plain, (size_t)pn, body_b64, sizeof(body_b64));
	if (blen < 0) {
		secure_zero(key, sizeof(key));
		return -1;
	}
	uint8_t mac[32];
	hw_hmac_sha256(key, 32, body_b64, (size_t)blen, mac);
	secure_zero(key, sizeof(key));
	char mac_b64[64];
	int mlen = b64url_encode(mac, sizeof(mac), mac_b64, sizeof(mac_b64));
	if (mlen < 0) return -1;

	int tn = snprintf(token_out, token_cap, "%s.%s", body_b64, mac_b64);
	if (tn < 0 || (size_t)tn >= token_cap) return -1;
	if (exp_ms_out) *exp_ms_out = exp_sec * 1000;
	if (nonce_out && nonce_cap > 0) snprintf(nonce_out, nonce_cap, "%s", nonce);
	return 0;
}

void hw_holt_verify_wisp_ticket(const char *raw_token, const char *secret, const char *user_agent, const char *ip,
                                int check_ip, int64_t now_ms, hw_holt_ticket_result *out) {
	memset(out, 0, sizeof(*out));
	if (!raw_token || !*raw_token || !secret || !*secret) {
		snprintf(out->reason, sizeof(out->reason), "missing");
		return;
	}
	const char *dot = strchr(raw_token, '.');
	if (!dot || strchr(dot + 1, '.') != NULL) {
		snprintf(out->reason, sizeof(out->reason), "format");
		return;
	}
	size_t blen = (size_t)(dot - raw_token);
	size_t mlen = strlen(dot + 1);
	if (blen < 16 || blen > 180 || mlen < 40 || mlen > 46) {
		snprintf(out->reason, sizeof(out->reason), "format");
		return;
	}
	uint8_t got_mac[48];
	if (b64url_decode(dot + 1, mlen, got_mac, sizeof(got_mac)) != 32) {
		snprintf(out->reason, sizeof(out->reason), "sig");
		return;
	}

	uint8_t key[32];
	derive_domain_key(secret, "holt-wisp-v1", key);
	uint8_t want_mac[32];
	hw_hmac_sha256(key, 32, raw_token, blen, want_mac);
	if (!hw_ct_equal(got_mac, want_mac, 32)) {
		secure_zero(key, sizeof(key));
		snprintf(out->reason, sizeof(out->reason), "sig");
		return;
	}

	uint8_t decoded[192];
	int dlen = b64url_decode(raw_token, blen, decoded, sizeof(decoded) - 1);
	if (dlen <= 0) {
		secure_zero(key, sizeof(key));
		snprintf(out->reason, sizeof(out->reason), "format");
		return;
	}
	decoded[dlen] = '\0';

	char *parts[5] = {0};
	int pc = 0;
	char *p = (char *)decoded;
	parts[pc++] = p;
	while (*p && pc < 5) {
		if (*p == ',') {
			*p = '\0';
			parts[pc++] = p + 1;
		}
		p++;
	}
	if (pc != 5 || strchr(parts[4], ',') != NULL || strcmp(parts[0], "1") != 0 || !*parts[4]) {
		secure_zero(key, sizeof(key));
		snprintf(out->reason, sizeof(out->reason), "format");
		return;
	}
	char *end = NULL;
	long long exp_sec = strtoll(parts[1], &end, 10);
	if (!end || *end != '\0' || exp_sec <= 0) {
		secure_zero(key, sizeof(key));
		snprintf(out->reason, sizeof(out->reason), "format");
		return;
	}
	if (now_ms <= 0) {
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		now_ms = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	}
	if (exp_sec <= now_ms / 1000) {
		secure_zero(key, sizeof(key));
		snprintf(out->reason, sizeof(out->reason), "expired");
		return;
	}
	if (user_agent != NULL) {
		char want_ua[32];
		hw_holt_ua_family(user_agent, want_ua, sizeof(want_ua));
		if (strcmp(parts[2], want_ua) != 0) {
			secure_zero(key, sizeof(key));
			snprintf(out->reason, sizeof(out->reason), "ua");
			return;
		}
	}
	int ip_match = 1;
	if (strcmp(parts[3], "*") != 0 && ip && *ip) {
		char want_tag[16];
		wisp_ip_tag(ip, key, want_tag);
		ip_match = hw_ct_equal(parts[3], want_tag, strlen(want_tag) + 1) ? 1 : 0;
	}
	secure_zero(key, sizeof(key));
	if (check_ip && !ip_match) {
		snprintf(out->reason, sizeof(out->reason), "ip");
		return;
	}
	out->ok = 1;
	out->ip_match = ip_match;
	out->exp_ms = exp_sec * 1000;
	snprintf(out->nonce, sizeof(out->nonce), "%s", parts[4]);
}

int hw_holt_render_cover_html(char *buf, size_t cap) {
	static const char HTML[] =
	    "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
	    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
	    "<title>Study Reference Notes</title>"
	    "<style>body{font-family:system-ui,-apple-system,sans-serif;max-width:720px;margin:3rem auto;"
	    "padding:0 1.25rem;color:#1e293b;background:#f8fafc}"
	    ".card{background:#fff;border:1px solid #e2e8f0;border-radius:10px;padding:1.5rem}"
	    "p{color:#475569;line-height:1.6}</style></head>"
	    "<body><div class=\"card\"><h1>Study Reference Notes</h1>"
	    "<p>Concise reference outlines and reading guides for independent study.</p>"
	    "<p>Select a topic from your syllabus to continue reading.</p></div></body></html>";
	int n = snprintf(buf, cap, "%s", HTML);
	return (n >= 0 && (size_t)n < cap) ? n : -1;
}

int hw_holt_render_gate_html(const char *mount_prefix, char *buf, size_t cap) {
	const char *mp = (mount_prefix && *mount_prefix) ? mount_prefix : "/_holt/api/t";
	int n = snprintf(buf, cap,
	                 "<!doctype html><html lang=\"en\" data-hg-g=\"1\"><head><meta charset=\"utf-8\">"
	                 "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
	                 "<title>Checking browser</title>"
	                 "<style>body{font-family:system-ui,-apple-system,sans-serif;max-width:720px;margin:3rem auto;"
	                 "padding:0 1.25rem;color:#1e293b;background:#f8fafc}"
	                 ".card{background:#fff;border:1px solid #e2e8f0;border-radius:10px;padding:1.5rem}"
	                 "p{color:#475569;line-height:1.6}</style></head>"
	                 "<body><div class=\"card\"><h1>Checking browser</h1>"
	                 "<p id=\"hg-s\">Please wait while your browser is verified.</p>"
	                 "<noscript><p>Enable JavaScript to continue.</p></noscript></div>"
	                 "<script src=\"%s/rt.js\"></script></body></html>",
	                 mp);
	return (n >= 0 && (size_t)n < cap) ? n : -1;
}

static void html_escape_str(const char *src, char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	size_t o = 0;
	if (src) {
		for (const char *p = src; *p && o + 6 < cap; p++) {
			switch (*p) {
			case '&':
				memcpy(dst + o, "&amp;", 5);
				o += 5;
				break;
			case '<':
				memcpy(dst + o, "&lt;", 4);
				o += 4;
				break;
			case '>':
				memcpy(dst + o, "&gt;", 4);
				o += 4;
				break;
			case '"':
				memcpy(dst + o, "&quot;", 6);
				o += 6;
				break;
			case '\'':
				memcpy(dst + o, "&#39;", 5);
				o += 5;
				break;
			default:
				dst[o++] = *p;
				break;
			}
		}
	}
	dst[o] = '\0';
}

int hw_holt_render_blocked_html(const char *host, const char *category, char *buf, size_t cap) {
	if (!buf || cap == 0) return -1;
	char esc_host[256];
	char esc_cat[256];
	html_escape_str((host && *host) ? host : "requested site", esc_host, sizeof(esc_host));
	html_escape_str((category && *category) ? category : "Restricted content", esc_cat, sizeof(esc_cat));
	int n = snprintf(buf, cap,
	                 "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
	                 "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
	                 "<title>Access Blocked</title>"
	                 "<style>body{font-family:system-ui,-apple-system,sans-serif;max-width:640px;margin:4rem auto;"
	                 "padding:0 1.25rem;color:#0f172a;background:#f8fafc}"
	                 ".card{background:#fff;border:1px solid #fecaca;border-radius:10px;padding:1.75rem}"
	                 "h1{margin:0 0 .75rem;color:#b91c1c;font-size:1.35rem}"
	                 "p{color:#475569;line-height:1.6;margin:.5rem 0}"
	                 "code{background:#f1f5f9;padding:.15rem .4rem;border-radius:4px;font-size:.9em}</style></head>"
	                 "<body><div class=\"card\"><h1>Access Blocked</h1>"
	                 "<p>Access to <code>%s</code> is blocked by the network content filter.</p>"
	                 "<p>Reason: <code>%s</code></p></div></body></html>",
	                 esc_host, esc_cat);
	return (n >= 0 && (size_t)n < cap) ? n : -1;
}
