/*
 * server/holt_guard.c - native Holt client guard (_cv cookie v0x03) and stateless Wisp ticket
 * verification (holt-wisp-v1).
 */
#include "holt_guard.h"

#include "holywisp/aead.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static const char HEX_LOWER[] = "0123456789abcdef";

static const int8_t B64URL_DEC[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, -1, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61,
    -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
    22, 23, 24, 25, -1, -1, -1, -1, 63, -1, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44,
    45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static inline unsigned char ascii_lower(unsigned char c) {
	return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static void secure_zero(void *p, size_t n) {
	volatile uint8_t *v = (volatile uint8_t *)p;
	while (n--) *v++ = 0;
}

static inline int b64url_val(unsigned char c) {
	return B64URL_DEC[c];
}

static inline int is_b64url_char(unsigned char c) {
	return B64URL_DEC[c] >= 0;
}

static int b64url_encode(const uint8_t *in, size_t len, char *out, size_t out_cap) {
	static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	size_t need = ((len / 3u) * 4u) + ((len % 3u) ? (len % 3u) + 1u : 0u);
	if (need >= out_cap) return -1;
	size_t i = 0, o = 0;
	while (i + 3u <= len) {
		uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | (uint32_t)in[i + 2];
		out[o] = T[(v >> 18) & 63u];
		out[o + 1] = T[(v >> 12) & 63u];
		out[o + 2] = T[(v >> 6) & 63u];
		out[o + 3] = T[v & 63u];
		i += 3u;
		o += 4u;
	}
	if (i < len) {
		uint32_t v = (uint32_t)in[i] << 16;
		if (i + 1u < len) v |= (uint32_t)in[i + 1] << 8;
		out[o++] = T[(v >> 18) & 63u];
		out[o++] = T[(v >> 12) & 63u];
		if (i + 1u < len) out[o++] = T[(v >> 6) & 63u];
	}
	out[o] = '\0';
	return (int)o;
}

static int b64url_decode(const char *in, size_t len, uint8_t *out, size_t out_cap) {
	while (len > 0 && in[len - 1] == '=') len--;
	size_t i = 0, o = 0;
	while (i + 4u <= len) {
		int a = b64url_val((unsigned char)in[i]);
		int b = b64url_val((unsigned char)in[i + 1]);
		int c = b64url_val((unsigned char)in[i + 2]);
		int d = b64url_val((unsigned char)in[i + 3]);
		if ((a | b | c | d) < 0) return -1;
		if (o + 3u > out_cap) return -1;
		out[o] = (uint8_t)((a << 2) | (b >> 4));
		out[o + 1] = (uint8_t)(((b & 0x0f) << 4) | (c >> 2));
		out[o + 2] = (uint8_t)(((c & 0x03) << 6) | d);
		i += 4u;
		o += 3u;
	}
	size_t rem = len - i;
	if (rem == 1u) return -1;
	if (rem >= 2u) {
		int a = b64url_val((unsigned char)in[i]);
		int b = b64url_val((unsigned char)in[i + 1]);
		if ((a | b) < 0 || o >= out_cap) return -1;
		out[o++] = (uint8_t)((a << 2) | (b >> 4));
		if (rem == 3u) {
			int c = b64url_val((unsigned char)in[i + 2]);
			if (c < 0 || o >= out_cap) return -1;
			out[o++] = (uint8_t)(((b & 0x0f) << 4) | (c >> 2));
		}
	}
	return (int)o;
}

static inline int mem_contains(const char *hay, size_t hlen, const char *needle, size_t nlen) {
	if (nlen == 0) return 1;
	if (nlen > hlen) return 0;
	const char *p = hay;
	size_t rem = hlen - nlen + 1u;
	int first = (unsigned char)needle[0];
	while (rem > 0) {
		const char *hit = memchr(p, first, rem);
		if (!hit) return 0;
		if (nlen == 1u || memcmp(hit + 1, needle + 1, nlen - 1u) == 0) return 1;
		size_t adv = (size_t)(hit - p) + 1u;
		p += adv;
		rem -= adv;
	}
	return 0;
}

static inline const char *to_lower_buf(const char *src, size_t len, char stack_buf[512], char **heap_out) {
	*heap_out = NULL;
	char *dst = stack_buf;
	if (len >= 512u) {
		dst = malloc(len + 1u);
		if (!dst) return NULL;
		*heap_out = dst;
	}
	for (size_t i = 0; i < len; i++) dst[i] = (char)ascii_lower((unsigned char)src[i]);
	dst[len] = '\0';
	return dst;
}

static inline void copy_reason(char dst[32], const char *src, size_t len) {
	memcpy(dst, src, len);
	dst[len] = '\0';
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

static size_t ua_family_len(const char *ua, char *out, size_t cap) {
	if (!out || cap < 16) return 0;
	const char *s = ua ? ua : "";
	size_t slen = strlen(s);
	char stack_low[512];
	char *heap_low = NULL;
	const char *low = to_lower_buf(s, slen, stack_low, &heap_low);
	if (!low) return 0;

	// Single pass recording highest-priority browser/OS flags in exact original precedence order.
	unsigned bflags = 0; // bit0=edge, bit1=opera, bit2=ff, bit3=cr, bit4=sf
	unsigned oflags = 0; // bit0=cros, bit1=ios, bit2=and, bit3=win, bit4=mac, bit5=lin
	for (size_t i = 0; i < slen; i++) {
		const char *p = low + i;
		size_t rem = slen - i;
		if (rem < 4u) break;
		switch ((unsigned char)*p) {
		case 'a':
			if (!(oflags & 4u) && rem >= 7u && memcmp(p, "android", 7) == 0) oflags |= 4u;
			break;
		case 'c':
			if (!(oflags & 1u) && memcmp(p, "cros", 4) == 0) oflags |= 1u;
			if (!(bflags & 8u) && ((rem >= 7u && memcmp(p, "chrome/", 7) == 0) ||
			                       (rem >= 6u && memcmp(p, "crios/", 6) == 0))) {
				bflags |= 8u;
			}
			break;
		case 'e':
			if (!(bflags & 1u) && memcmp(p, "edg/", 4) == 0) bflags |= 1u;
			break;
		case 'f':
			if (!(bflags & 4u) && rem >= 8u && memcmp(p, "firefox/", 8) == 0) bflags |= 4u;
			break;
		case 'i':
			if (!(oflags & 2u) && ((rem >= 6u && memcmp(p, "iphone", 6) == 0) ||
			                       memcmp(p, "ipad", 4) == 0 || memcmp(p, "ipod", 4) == 0)) {
				oflags |= 2u;
			}
			break;
		case 'l':
			if (!(oflags & 32u) && rem >= 5u && memcmp(p, "linux", 5) == 0) oflags |= 32u;
			break;
		case 'm':
			if (!(oflags & 16u) && ((rem >= 9u && memcmp(p, "macintosh", 9) == 0) ||
			                        (rem >= 8u && memcmp(p, "mac os x", 8) == 0))) {
				oflags |= 16u;
			}
			break;
		case 'o':
			if (!(bflags & 2u) && memcmp(p, "opr/", 4) == 0) bflags |= 2u;
			break;
		case 's':
			if (!(bflags & 16u) && rem >= 7u && memcmp(p, "safari/", 7) == 0) bflags |= 16u;
			break;
		case 'w':
			if (!(oflags & 8u) && rem >= 7u && memcmp(p, "windows", 7) == 0) oflags |= 8u;
			break;
		default:
			break;
		}
	}

	if (heap_low) free(heap_low);

	const char *browser = "other";
	size_t blen = 5;
	if (bflags & 1u) {
		browser = "edge";
		blen = 4;
	} else if (bflags & 2u) {
		browser = "opera";
		blen = 5;
	} else if (bflags & 4u) {
		browser = "ff";
		blen = 2;
	} else if (bflags & 8u) {
		browser = "cr";
		blen = 2;
	} else if (bflags & 16u) {
		browser = "sf";
		blen = 2;
	}

	const char *os = "other";
	size_t olen = 5;
	if (oflags & 1u) {
		os = "cros";
		olen = 4;
	} else if (oflags & 2u) {
		os = "ios";
		olen = 3;
	} else if (oflags & 4u) {
		os = "and";
		olen = 3;
	} else if (oflags & 8u) {
		os = "win";
		olen = 3;
	} else if (oflags & 16u) {
		os = "mac";
		olen = 3;
	} else if (oflags & 32u) {
		os = "lin";
		olen = 3;
	}

	size_t total = blen + 1u + olen;
	if (total >= cap) return 0;
	memcpy(out, browser, blen);
	out[blen] = '|';
	memcpy(out + blen + 1u, os, olen);
	out[total] = '\0';
	return total;
}

int hw_holt_ua_family(const char *ua, char *out, size_t cap) {
	return ua_family_len(ua, out, cap) > 0 ? 0 : -1;
}

static void ua_hash_bytes(const char *ua, const uint8_t key[32], uint8_t out8[8]) {
	char msg[48];
	uint8_t digest[32];
	memcpy(msg, "ua:", 3);
	size_t flen = ua_family_len(ua, msg + 3, sizeof(msg) - 3);
	if (flen == 0) {
		memcpy(msg + 3, "other|other", 12);
		flen = 11;
	}
	hw_hmac_sha256(key, 32, msg, 3u + flen, digest);
	memcpy(out8, digest, 8);
}

static int extract_referer_host(const char *referer, char *host_out, size_t cap, size_t *len_out) {
	if (!referer || !*referer || !host_out || cap == 0) return -1;
	const char *p = strstr(referer, "://");
	p = p ? p + 3 : referer;
	const char *end = p;
	while (*end && *end != '/' && *end != '?' && *end != '#') end++;
	size_t len = (size_t)(end - p);
	const char *at = memchr(p, '@', len);
	if (at) {
		len -= (size_t)(at + 1 - p);
		p = at + 1;
	}
	const char *colon = memchr(p, ':', len);
	if (colon) len = (size_t)(colon - p);
	if (len == 0 || len >= cap) return -1;
	for (size_t i = 0; i < len; i++) host_out[i] = (char)ascii_lower((unsigned char)p[i]);
	host_out[len] = '\0';
	*len_out = len;
	return 0;
}

// Host is already lowercased.
static inline int host_matches_domain_l(const char *host, size_t hlen, const char *domain, size_t dlen) {
	if (hlen < dlen) return 0;
	if (hlen > dlen && host[hlen - dlen - 1] != '.') return 0;
	return memcmp(host + hlen - dlen, domain, dlen) == 0;
}

#define MATCH_DOM(lit) \
	if (host_matches_domain_l(host, hlen, lit, sizeof(lit) - 1u)) return 1

int hw_holt_is_filter_vendor_referer(const char *referer) {
	char host[256];
	size_t hlen = 0;
	if (extract_referer_host(referer, host, sizeof(host), &hlen) != 0) return 0;

	switch (host[hlen - 1]) {
	case 'm':
		if (hlen < 5u || memcmp(host + hlen - 4u, ".com", 4u) != 0) return 0;
		switch (host[hlen - 5u]) {
		case 'a':
			MATCH_DOM("hapara.com");
			break;
		case 'c':
			MATCH_DOM("classifier.talon-sec.com");
			MATCH_DOM("classifier-auf.talon-sec.com");
			break;
		case 'd':
			MATCH_DOM("ibosscloud.com");
			MATCH_DOM("brightcloud.com");
			MATCH_DOM("fortiguard.com");
			MATCH_DOM("interclasscloud.com");
			break;
		case 'e':
			MATCH_DOM("site.com");
			MATCH_DOM("linewize.com");
			MATCH_DOM("familyzone.com");
			MATCH_DOM("stone-ware.com");
			MATCH_DOM("lenovosoftware.com");
			MATCH_DOM("imperosoftware.com");
			MATCH_DOM("netsupportsoftware.com");
			break;
		case 'k':
			MATCH_DOM("studentontask.com");
			MATCH_DOM("analytics-events.apis.classlink.com");
			break;
		case 'l':
			MATCH_DOM("smoothwall.com");
			MATCH_DOM("lanschool.com");
			break;
		case 'm':
			MATCH_DOM("lsclassroom.com");
			break;
		case 'n':
			MATCH_DOM("catchon.com");
			MATCH_DOM("goguardian.com");
			MATCH_DOM("mobileguardian.com");
			break;
		case 'o':
			MATCH_DOM("cisco.com");
			MATCH_DOM("deledao.com");
			break;
		case 'r':
			MATCH_DOM("zscaler.com");
			MATCH_DOM("lsfilter.com");
			MATCH_DOM("contentkeeper.com");
			break;
		case 's':
			MATCH_DOM("iboss.com");
			MATCH_DOM("opendns.com");
			MATCH_DOM("lsrelayaccess.com");
			MATCH_DOM("internetbadguys.com");
			MATCH_DOM("paloaltonetworks.com");
			MATCH_DOM("lightspeedsystems.com");
			break;
		case 't':
			MATCH_DOM("ibosstest.com");
			MATCH_DOM("opendnstest.com");
			MATCH_DOM("aristotleinsight.com");
			break;
		case 'u':
			MATCH_DOM("imtlazarus.com");
			break;
		case 'v':
			MATCH_DOM("ibossgov.com");
			break;
		case 'y':
			MATCH_DOM("securly.com");
			break;
		default:
			break;
		}
		return 0;
	case 'o':
		MATCH_DOM("securly.io");
		MATCH_DOM("analytics-log.classlink.io");
		return 0;
	case 't':
		MATCH_DOM("gaggle.net");
		MATCH_DOM("linewize.net");
		MATCH_DOM("blocksi.net");
		MATCH_DOM("myiboss.net");
		MATCH_DOM("fortinet.net");
		return 0;
	case 'l':
		MATCH_DOM("relay.school");
		return 0;
	case 'e':
		MATCH_DOM("lsaccess.me");
		MATCH_DOM("lsurl.me");
		return 0;
	case 's':
		MATCH_DOM("bark.us");
		return 0;
	case 'p':
		MATCH_DOM("appcontext.app");
		MATCH_DOM("loilonote.app");
		return 0;
	case 'v':
		MATCH_DOM("loilo.tv");
		return 0;
	case 'd':
		MATCH_DOM("classroom.cloud");
		return 0;
	default:
		return 0;
	}
}

#undef MATCH_DOM

#define MATCH_TOK(lit) \
	if (rem >= sizeof(lit) - 1u && memcmp(p, lit, sizeof(lit) - 1u) == 0) return 1

int hw_holt_is_obvious_scraper_ua(const char *ua) {
	if (!ua || !*ua) return 0;
	size_t ulen = strlen(ua);
	char stack_low[512];
	char *heap_low = NULL;
	const char *low = to_lower_buf(ua, ulen, stack_low, &heap_low);
	if (!low) return 0;

	int found = 0;
	for (size_t i = 0; i < ulen; i++) {
		const char *p = low + i;
		size_t rem = ulen - i;
		if (rem < 4u) break;
		switch ((unsigned char)*p) {
		case 'a':
			if (rem >= 5u && memcmp(p, "axios", 5) == 0) goto hit;
			if (rem >= 7u && memcmp(p, "aiohttp", 7) == 0) goto hit;
			if (rem >= 9u && memcmp(p, "ahrefsbot", 9) == 0) goto hit;
			break;
		case 'b':
			if (rem >= 7u && memcmp(p, "bingbot", 7) == 0) goto hit;
			if (rem >= 10u && memcmp(p, "bytespider", 10) == 0) goto hit;
			if (rem >= 11u && memcmp(p, "baiduspider", 11) == 0) goto hit;
			break;
		case 'c':
			if (memcmp(p, "curl", 4) == 0) goto hit;
			if (rem >= 5u && memcmp(p, "ccbot", 5) == 0) goto hit;
			if (rem >= 7u && memcmp(p, "cypress", 7) == 0) goto hit;
			if (rem >= 9u && memcmp(p, "claudebot", 9) == 0) goto hit;
			break;
		case 'd':
			if (rem >= 6u && memcmp(p, "dotbot", 6) == 0) goto hit;
			if (rem >= 10u && memcmp(p, "discordbot", 10) == 0) goto hit;
			if (rem >= 11u && memcmp(p, "duckduckbot", 11) == 0) goto hit;
			break;
		case 'e':
			if (rem >= 9u && memcmp(p, "electron/", 9) == 0) goto hit;
			break;
		case 'f':
			if (rem >= 19u && memcmp(p, "facebookexternalhit", 19) == 0) goto hit;
			break;
		case 'g':
			if (memcmp(p, "got/", 4) == 0) goto hit;
			if (rem >= 6u && memcmp(p, "gptbot", 6) == 0) goto hit;
			if (rem >= 9u && memcmp(p, "googlebot", 9) == 0) goto hit;
			if (rem >= 14u && memcmp(p, "go-http-client", 14) == 0) goto hit;
			break;
		case 'h':
			if (rem >= 5u && memcmp(p, "httpx", 5) == 0) goto hit;
			if (rem >= 14u && memcmp(p, "headlesschrome", 14) == 0) goto hit;
			break;
		case 'j':
			if (rem >= 5u && memcmp(p, "java/", 5) == 0) goto hit;
			break;
		case 'l':
			if (rem >= 11u && memcmp(p, "libwww-perl", 11) == 0) goto hit;
			break;
		case 'm':
			if (rem >= 7u && memcmp(p, "mj12bot", 7) == 0) goto hit;
			if (rem >= 20u && memcmp(p, "mediapartners-google", 20) == 0) goto hit;
			break;
		case 'n':
			if (rem >= 10u && memcmp(p, "node-fetch", 10) == 0) goto hit;
			break;
		case 'o':
			if (rem >= 6u && memcmp(p, "okhttp", 6) == 0) goto hit;
			break;
		case 'p':
			if (rem >= 8u && memcmp(p, "petalbot", 8) == 0) goto hit;
			if (rem >= 9u && (memcmp(p, "phantomjs", 9) == 0 || memcmp(p, "puppeteer", 9) == 0)) goto hit;
			if (rem >= 10u && memcmp(p, "playwright", 10) == 0) goto hit;
			if (rem >= 13u && memcmp(p, "python-urllib", 13) == 0) goto hit;
			if (rem >= 15u && memcmp(p, "python-requests", 15) == 0) goto hit;
			break;
		case 's':
			if (rem >= 6u && memcmp(p, "scrapy", 6) == 0) goto hit;
			if (rem >= 8u && (memcmp(p, "slimerjs", 8) == 0 || memcmp(p, "selenium", 8) == 0 ||
			                  memcmp(p, "slackbot", 8) == 0)) {
				goto hit;
			}
			if (rem >= 10u && memcmp(p, "semrushbot", 10) == 0) goto hit;
			break;
		case 't':
			if (rem >= 10u && memcmp(p, "twitterbot", 10) == 0) goto hit;
			if (rem >= 11u && memcmp(p, "telegrambot", 11) == 0) goto hit;
			break;
		case 'u':
			if (rem >= 6u && memcmp(p, "undici", 6) == 0) goto hit;
			break;
		case 'w':
			if (memcmp(p, "wget", 4) == 0) goto hit;
			if (rem >= 8u && memcmp(p, "whatsapp", 8) == 0) goto hit;
			if (rem >= 9u && memcmp(p, "webdriver", 9) == 0) goto hit;
			break;
		case 'y':
			if (rem >= 9u && memcmp(p, "yandexbot", 9) == 0) goto hit;
			break;
		default:
			break;
		}
	}
	goto done;
hit:
	found = 1;
done:
	if (heap_low) free(heap_low);
	return found;
}

#undef MATCH_TOK

static inline int ext_eq_lower(const char *dot, const char *lit, size_t n) {
	for (size_t i = 1; i < n; i++) {
		if (ascii_lower((unsigned char)dot[i]) != (unsigned char)lit[i]) return 0;
	}
	return 1;
}

int hw_holt_is_bypass_path(const char *path) {
	if (!path || !*path) return 0;
	if (path[0] == '/') {
		if (path[1] == '_' && strncmp(path, "/_holt", 6) == 0 && (path[6] == '/' || path[6] == '\0')) return 1;
		if (path[1] == '.' && strncmp(path, "/.well-known/", 13) == 0) return 1;
	}

	const char *slash = NULL;
	const char *dot = NULL;
	size_t plen = 0;
	for (; path[plen] && path[plen] != '?'; plen++) {
		if (path[plen] == '/') {
			slash = path + plen;
		} else if (path[plen] == '.') {
			dot = path + plen;
		}
	}
	switch (plen) {
	case 6:
		if (memcmp(path, "/stats", 6) == 0) return 1;
		break;
	case 7:
		if (memcmp(path, "/health", 7) == 0) return 1;
		break;
	case 11:
		if (memcmp(path, "/robots.txt", 11) == 0) return 1;
		break;
	case 12:
		if (memcmp(path, "/favicon.ico", 12) == 0) return 1;
		break;
	case 18:
		if (memcmp(path, "/webtransport.json", 18) == 0) return 1;
		break;
	default:
		break;
	}
	if (!dot || (slash && dot < slash)) return 0;
	size_t elen = (size_t)((path + plen) - dot);
	switch (elen) {
	case 3:
		return ext_eq_lower(dot, ".js", 3);
	case 4:
		switch (ascii_lower((unsigned char)dot[1])) {
		case 'c':
			return ext_eq_lower(dot, ".css", 4);
		case 'g':
			return ext_eq_lower(dot, ".gif", 4);
		case 'i':
			return ext_eq_lower(dot, ".ico", 4);
		case 'j':
			return ext_eq_lower(dot, ".jpg", 4);
		case 'm':
			return ext_eq_lower(dot, ".mjs", 4) || ext_eq_lower(dot, ".map", 4);
		case 'p':
			return ext_eq_lower(dot, ".png", 4);
		case 's':
			return ext_eq_lower(dot, ".svg", 4);
		case 't':
			return ext_eq_lower(dot, ".ttf", 4);
		default:
			return 0;
		}
	case 5:
		switch (ascii_lower((unsigned char)dot[1])) {
		case 'j':
			return ext_eq_lower(dot, ".jpeg", 5) || ext_eq_lower(dot, ".json", 5);
		case 'w':
			return ext_eq_lower(dot, ".webp", 5) || ext_eq_lower(dot, ".woff", 5) || ext_eq_lower(dot, ".wasm", 5);
		default:
			return 0;
		}
	case 6:
		return ext_eq_lower(dot, ".woff2", 6);
	default:
		return 0;
	}
}

int hw_holt_read_cv_cookie(const char *cookie_hdr, char *out, size_t cap) {
	if (!cookie_hdr || !*cookie_hdr || !out || cap == 0) return -1;
	const char *p = cookie_hdr;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (!*p) break;
		const char *eq = NULL;
		const char *semi = p;
		while (*semi && *semi != ';') {
			if (!eq && *semi == '=') eq = semi;
			semi++;
		}
		if (eq) {
			size_t nlen = (size_t)(eq - p);
			while (nlen > 0 && (p[nlen - 1] == ' ' || p[nlen - 1] == '\t')) nlen--;
			if (nlen == 3 && p[0] == '_' && p[1] == 'c' && p[2] == 'v') {
				const char *v = eq + 1;
				while (*v == ' ' || *v == '\t') v++;
				const char *vend = semi;
				while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
				size_t vlen = (size_t)(vend - v);
				if (vlen == 0 || vlen >= cap) return -1;
				memcpy(out, v, vlen);
				out[vlen] = '\0';
				return 0;
			}
		}
		if (!*semi) break;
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
	out->kind = 0;
	out->exp_sec = 0;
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

static inline char *append_u8_dec(char *p, unsigned v) {
	if (v >= 100u) {
		unsigned d = v / 100u;
		*p++ = (char)('0' + d);
		v -= d * 100u;
		d = v / 10u;
		*p++ = (char)('0' + d);
		*p++ = (char)('0' + (v - d * 10u));
	} else if (v >= 10u) {
		unsigned d = v / 10u;
		*p++ = (char)('0' + d);
		*p++ = (char)('0' + (v - d * 10u));
	} else {
		*p++ = (char)('0' + v);
	}
	return p;
}

static int parse_ipv4_fast(const char *s, unsigned out[4]) {
	const char *p = s;
	for (int i = 0; i < 4; i++) {
		unsigned char ch = (unsigned char)*p;
		if (ch < '0' || ch > '9') return 0;
		unsigned v = 0;
		int digits = 0;
		while ((ch = (unsigned char)*p) >= '0' && ch <= '9') {
			v = v * 10u + (unsigned)(ch - '0');
			if (v > 255u) return 0;
			p++;
			digits++;
			if (digits > 10) return 0;
		}
		out[i] = v;
		if (i < 3) {
			if (*p != '.') return 0;
			p++;
		} else if (*p != '\0') {
			return 0;
		}
	}
	return 1;
}

static inline int hex_val(unsigned char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int parse_hex_groups(const char *s, const char *end, uint16_t out[8], size_t *count_out) {
	size_t n = 0;
	const char *p = s;
	while (p < end) {
		if (n >= 8u) return -1;
		int hv = hex_val((unsigned char)*p);
		if (hv < 0) return -1;
		unsigned v = (unsigned)hv;
		p++;
		while (p < end && *p != ':') {
			hv = hex_val((unsigned char)*p);
			if (hv < 0) return -1;
			v = (v << 4) | (unsigned)hv;
			if (v > 0xffffu) return -1;
			p++;
		}
		out[n++] = (uint16_t)v;
		if (p < end) {
			if (*p != ':') return -1;
			p++;
		}
	}
	*count_out = n;
	return 0;
}

static inline void append_u16_hex4(char *dst, uint16_t v) {
	dst[0] = HEX_LOWER[(v >> 12) & 0x0fu];
	dst[1] = HEX_LOWER[(v >> 8) & 0x0fu];
	dst[2] = HEX_LOWER[(v >> 4) & 0x0fu];
	dst[3] = HEX_LOWER[v & 0x0fu];
}

int hw_holt_normalize_wisp_net(const char *raw_ip, char *out, size_t cap) {
	if (!raw_ip || !out || cap < 32) return -1;
	while (*raw_ip == ' ' || *raw_ip == '\t') raw_ip++;
	const char *ip = raw_ip;
	if (strncasecmp(ip, "::ffff:", 7) == 0) ip += 7;
	unsigned oct[4];
	if (parse_ipv4_fast(ip, oct)) {
		char *p = out;
		p = append_u8_dec(p, oct[0]);
		*p++ = '.';
		p = append_u8_dec(p, oct[1]);
		*p++ = '.';
		p = append_u8_dec(p, oct[2]);
		memcpy(p, ".0/24", 6);
		return 0;
	}
	size_t len = strlen(ip);
	while (len > 0 && (ip[len - 1] == ' ' || ip[len - 1] == '\t')) len--;
	if (len == 0 || len >= 128u) return -1;
	if (!memchr(ip, ':', len)) return -1;

	const char *end = ip + len;
	const char *dbl = NULL;
	for (size_t i = 0; i + 1u < len; i++) {
		if (ip[i] == ':' && ip[i + 1u] == ':') {
			dbl = ip + i;
			break;
		}
	}

	uint16_t groups[8] = {0};
	if (dbl) {
		for (const char *q = dbl + 2; q + 1u < end; q++) {
			if (q[0] == ':' && q[1] == ':') return -1;
		}
		uint16_t lg[8] = {0}, rg[8] = {0};
		size_t ln = 0, rn = 0;
		if (parse_hex_groups(ip, dbl, lg, &ln) != 0) return -1;
		if (parse_hex_groups(dbl + 2, end, rg, &rn) != 0) return -1;
		if (ln + rn > 8u) return -1;
		for (size_t i = 0; i < ln; i++) groups[i] = lg[i];
		for (size_t i = 0; i < rn; i++) groups[8u - rn + i] = rg[i];
	} else {
		size_t idx = 0;
		if (parse_hex_groups(ip, end, groups, &idx) != 0 || idx != 8u) return -1;
	}

	append_u16_hex4(out, groups[0]);
	out[4] = ':';
	append_u16_hex4(out + 5, groups[1]);
	out[9] = ':';
	append_u16_hex4(out + 10, groups[2]);
	out[14] = ':';
	append_u16_hex4(out + 15, groups[3]);
	memcpy(out + 19, "::/64", 6);
	return 0;
}

static void wisp_ip_tag(const char *ip, const uint8_t key[32], char tag_out[16]) {
	char msg[80];
	memcpy(msg, "ip:", 3);
	if (!ip || hw_holt_normalize_wisp_net(ip, msg + 3, sizeof(msg) - 3) != 0) {
		tag_out[0] = '*';
		tag_out[1] = '\0';
		return;
	}
	uint8_t digest[32];
	hw_hmac_sha256(key, 32, msg, 3u + strlen(msg + 3), digest);
	for (int i = 0; i < 6; i++) {
		tag_out[i * 2] = HEX_LOWER[digest[i] >> 4];
		tag_out[i * 2 + 1] = HEX_LOWER[digest[i] & 0x0fu];
	}
	tag_out[12] = '\0';
}

int hw_holt_extract_wisp_ticket(const char *uri, char *token_out, size_t token_cap) {
	if (!uri || !token_out || token_cap == 0) return 0;
	const char *p = uri;
	while ((p = strstr(p, "/s/")) != NULL) {
		const char *s = p + 3;
		size_t b = 0;
		while (is_b64url_char((unsigned char)s[b])) b++;
		if (b >= 16 && b <= 180 && s[b] == '.') {
			size_t m = 0;
			while (is_b64url_char((unsigned char)s[b + 1 + m])) m++;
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
	if (hw_holt_ua_family(user_agent, ua_fam, sizeof(ua_fam)) != 0) memcpy(ua_fam, "other|other", 12);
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

	size_t tn = (size_t)blen + 1u + (size_t)mlen;
	if (tn >= token_cap) return -1;
	memcpy(token_out, body_b64, (size_t)blen);
	token_out[blen] = '.';
	memcpy(token_out + blen + 1, mac_b64, (size_t)mlen);
	token_out[tn] = '\0';
	if (exp_ms_out) *exp_ms_out = exp_sec * 1000;
	if (nonce_out && nonce_cap > 0) {
		size_t nlen = strlen(nonce);
		if (nlen >= nonce_cap) nlen = nonce_cap - 1u;
		memcpy(nonce_out, nonce, nlen);
		nonce_out[nlen] = '\0';
	}
	return 0;
}

static int parse_pos_i64(const char *s, int64_t *out) {
	if (!s || !*s) return -1;
	int64_t v = 0;
	for (const char *p = s; *p; p++) {
		unsigned char ch = (unsigned char)*p;
		if (ch < '0' || ch > '9') return -1;
		int64_t d = (int64_t)(ch - '0');
		if (v > (INT64_MAX - d) / 10) return -1;
		v = v * 10 + d;
	}
	if (v <= 0) return -1;
	*out = v;
	return 0;
}

void hw_holt_verify_wisp_ticket(const char *raw_token, const char *secret, const char *user_agent, const char *ip,
                                int check_ip, int64_t now_ms, hw_holt_ticket_result *out) {
	memset(out, 0, sizeof(*out));
	if (!raw_token || !*raw_token || !secret || !*secret) {
		copy_reason(out->reason, "missing", 7);
		return;
	}
	const char *dot = strchr(raw_token, '.');
	if (!dot || strchr(dot + 1, '.') != NULL) {
		copy_reason(out->reason, "format", 6);
		return;
	}
	size_t blen = (size_t)(dot - raw_token);
	size_t mlen = strlen(dot + 1);
	if (blen < 16 || blen > 180 || mlen < 40 || mlen > 46) {
		copy_reason(out->reason, "format", 6);
		return;
	}
	uint8_t got_mac[48];
	if (b64url_decode(dot + 1, mlen, got_mac, sizeof(got_mac)) != 32) {
		copy_reason(out->reason, "sig", 3);
		return;
	}

	uint8_t key[32];
	derive_domain_key(secret, "holt-wisp-v1", key);
	uint8_t want_mac[32];
	hw_hmac_sha256(key, 32, raw_token, blen, want_mac);
	if (!hw_ct_equal(got_mac, want_mac, 32)) {
		secure_zero(key, sizeof(key));
		copy_reason(out->reason, "sig", 3);
		return;
	}

	uint8_t decoded[192];
	int dlen = b64url_decode(raw_token, blen, decoded, sizeof(decoded) - 1);
	if (dlen <= 0) {
		secure_zero(key, sizeof(key));
		copy_reason(out->reason, "format", 6);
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
	if (pc != 5 || strchr(parts[4], ',') != NULL || parts[0][0] != '1' || parts[0][1] != '\0' || !*parts[4]) {
		secure_zero(key, sizeof(key));
		copy_reason(out->reason, "format", 6);
		return;
	}
	int64_t exp_sec = 0;
	if (parse_pos_i64(parts[1], &exp_sec) != 0) {
		secure_zero(key, sizeof(key));
		copy_reason(out->reason, "format", 6);
		return;
	}
	if (now_ms <= 0) {
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		now_ms = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	}
	if (exp_sec <= now_ms / 1000) {
		secure_zero(key, sizeof(key));
		copy_reason(out->reason, "expired", 7);
		return;
	}
	if (user_agent != NULL) {
		char want_ua[32];
		(void)hw_holt_ua_family(user_agent, want_ua, sizeof(want_ua));
		if (strcmp(parts[2], want_ua) != 0) {
			secure_zero(key, sizeof(key));
			copy_reason(out->reason, "ua", 2);
			return;
		}
	}
	int ip_match = 1;
	if ((parts[3][0] != '*' || parts[3][1] != '\0') && ip && *ip) {
		char want_tag[16];
		wisp_ip_tag(ip, key, want_tag);
		ip_match = hw_ct_equal(parts[3], want_tag, strlen(want_tag) + 1u) ? 1 : 0;
	}
	secure_zero(key, sizeof(key));
	if (check_ip && !ip_match) {
		copy_reason(out->reason, "ip", 2);
		return;
	}
	out->ok = 1;
	out->ip_match = ip_match;
	out->exp_ms = exp_sec * 1000;
	size_t nlen = strlen(parts[4]);
	if (nlen >= sizeof(out->nonce)) nlen = sizeof(out->nonce) - 1u;
	memcpy(out->nonce, parts[4], nlen);
	out->nonce[nlen] = '\0';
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
	if (!buf || sizeof(HTML) > cap) return -1;
	memcpy(buf, HTML, sizeof(HTML));
	return (int)(sizeof(HTML) - 1u);
}

int hw_holt_render_gate_html(const char *mount_prefix, char *buf, size_t cap) {
	static const char PRE[] =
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
	    "<script src=\"";
	static const char SUF[] = "/rt.js\"></script></body></html>";
	const char *mp = (mount_prefix && *mount_prefix) ? mount_prefix : "/_holt/api/t";
	size_t mlen = strlen(mp);
	size_t total = (sizeof(PRE) - 1u) + mlen + (sizeof(SUF) - 1u);
	if (!buf || total >= cap) return -1;
	char *dst = buf;
	memcpy(dst, PRE, sizeof(PRE) - 1u);
	dst += sizeof(PRE) - 1u;
	memcpy(dst, mp, mlen);
	dst += mlen;
	memcpy(dst, SUF, sizeof(SUF));
	return (int)total;
}

static size_t html_escape_str(const char *src, char *dst, size_t cap) {
	if (!dst || cap == 0) return 0;
	size_t o = 0;
	if (src) {
		const char *p = src;
		while (*p && o + 6 < cap) {
			const char *run = p;
			while (*p && *p != '&' && *p != '<' && *p != '>' && *p != '"' && *p != '\'') p++;
			size_t rlen = (size_t)(p - run);
			if (rlen > 0) {
				size_t room = cap - 1 - o;
				if (rlen > room) rlen = room;
				memcpy(dst + o, run, rlen);
				o += rlen;
				if (rlen < (size_t)(p - run)) break;
			}
			if (!*p || o + 6 >= cap) break;
			switch (*p++) {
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
				break;
			}
		}
	}
	dst[o] = '\0';
	return o;
}

int hw_holt_render_blocked_html(const char *host, const char *category, char *buf, size_t cap) {
	if (!buf || cap == 0) return -1;
	static const char P1[] =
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
	    "<p>Access to <code>";
	static const char P2[] = "</code> is blocked by the network content filter.</p><p>Reason: <code>";
	static const char P3[] = "</code></p></div></body></html>";

	char esc_host[256];
	char esc_cat[256];
	size_t hl = html_escape_str((host && *host) ? host : "requested site", esc_host, sizeof(esc_host));
	size_t cl = html_escape_str((category && *category) ? category : "Restricted content", esc_cat, sizeof(esc_cat));
	size_t total = (sizeof(P1) - 1u) + hl + (sizeof(P2) - 1u) + cl + (sizeof(P3) - 1u);
	if (total >= cap) return -1;
	char *dst = buf;
	memcpy(dst, P1, sizeof(P1) - 1u);
	dst += sizeof(P1) - 1u;
	memcpy(dst, esc_host, hl);
	dst += hl;
	memcpy(dst, P2, sizeof(P2) - 1u);
	dst += sizeof(P2) - 1u;
	memcpy(dst, esc_cat, cl);
	dst += cl;
	memcpy(dst, P3, sizeof(P3));
	return (int)total;
}
