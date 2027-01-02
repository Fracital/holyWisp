/*
 * apps/estrogen_gate.c - Native C11 Estrogen firewall PoW, HMAC clearance cookie
 * (`__estrogen_fw`), bot UA detector, and per-host decoy cloaking module (`use estrogen_gate;`).
 *
 * Implements HW_APP_ABI_VERSION 1 (include/holywisp/app.h) with 100% wire parity to
 * `@sysce/estrogen` (npm/estrogen/src/firewall/server.ts + pow.ts), using holyWisp's
 * in-tree SHA-256, HMAC-SHA256, constant-time compare, and CSPRNG.
 */
#include "holywisp/aead.h"
#include "holywisp/app.h"
#include "holywisp/hw.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define EG_DEFAULT_DIFFICULTY 14
#define EG_DEFAULT_CHAL_TTL_S 120
#define EG_DEFAULT_COOKIE_TTL 86400
#define EG_DEFAULT_MAX_SCORE  45
#define EG_REPLAY_RING_SIZE   8192

typedef struct eg_replay_slot {
	char nonce[17];
	int64_t expires_ms;
} eg_replay_slot;

typedef struct eg_state {
	char secret[256];
	size_t secret_len;
	int difficulty;
	int challenge_ttl_s;
	int cookie_max_age_s;
	int max_score;
	int64_t (*wall_sec)(void *ud);
	void *clock_ud;
	pthread_mutex_t replay_mu;
	eg_replay_slot replay_ring[EG_REPLAY_RING_SIZE];
	size_t replay_cursor;
} eg_state;

static int64_t eg_now_ms(const eg_state *st) {
	if (st && st->wall_sec) return st->wall_sec(st->clock_ud) * 1000LL;
	return (int64_t)time(NULL) * 1000LL;
}

static void hex_encode_lower(const uint8_t *in, size_t len, char *out) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < len; i++) {
		out[i * 2] = hex[in[i] >> 4];
		out[i * 2 + 1] = hex[in[i] & 0x0f];
	}
	out[len * 2] = '\0';
}

static const uint8_t EG_HEX_LOWER_LUT[256] = {
    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
    ['8'] = 1, ['9'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1,
};

static int is_valid_hex16(const char *s) {
	if (!s) return 0;
	for (int i = 0; i < 16; i++) {
		if (!EG_HEX_LOWER_LUT[(unsigned char)s[i]]) return 0;
	}
	return s[16] == '\0';
}

static int is_valid_hex64(const char *s) {
	if (!s) return 0;
	for (int i = 0; i < 64; i++) {
		if (!EG_HEX_LOWER_LUT[(unsigned char)s[i]]) return 0;
	}
	return s[64] == '\0';
}

static void compute_ua_hash16(const char *ua, char out17[17]) {
	uint8_t digest[HW_SHA256_LEN];
	const char *u = ua ? ua : "";
	hw_sha256(u, strlen(u), digest);
	hex_encode_lower(digest, 8, out17); // first 16 lowercase hex chars
}

static void sign_challenge(const eg_state *st, const char *ray_id, const char *nonce, int difficulty, int64_t issued_at,
                           int64_t expires_at, char out65[65]) {
	char msg[256];
	int n = snprintf(msg, sizeof(msg), "ch:%s:%s:%d:%lld:%lld", ray_id, nonce, difficulty, (long long)issued_at,
	                 (long long)expires_at);
	uint8_t mac[HW_SHA256_LEN];
	hw_hmac_sha256((const uint8_t *)st->secret, st->secret_len, msg, (size_t)(n > 0 ? n : 0), mac);
	hex_encode_lower(mac, HW_SHA256_LEN, out65);
}

static void sign_clearance(const eg_state *st, const char *ray_id, int64_t exp_ms, const char *ua_hash,
                           char out65[65]) {
	char msg[256];
	int n = snprintf(msg, sizeof(msg), "cl:%s:%lld:%s", ray_id, (long long)exp_ms, ua_hash);
	uint8_t mac[HW_SHA256_LEN];
	hw_hmac_sha256((const uint8_t *)st->secret, st->secret_len, msg, (size_t)(n > 0 ? n : 0), mac);
	hex_encode_lower(mac, HW_SHA256_LEN, out65);
}

static int pow_has_leading_zeros(const char *ray_id, const char *nonce, uint64_t counter, int difficulty) {
	if (difficulty <= 0) return 1;
	if (difficulty > 256) return 0;
	char msg[128];
	int n = snprintf(msg, sizeof(msg), "%s:%s:%llu", ray_id, nonce, (unsigned long long)counter);
	if (n <= 0 || (size_t)n >= sizeof(msg)) return 0;
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(msg, (size_t)n, digest);
	int full_bytes = difficulty / 8;
	int rem_bits = difficulty % 8;
	for (int i = 0; i < full_bytes; i++) {
		if (digest[i] != 0) return 0;
	}
	if (rem_bits > 0) {
		uint8_t mask = (uint8_t)(0xffu << (8 - rem_bits));
		if ((digest[full_bytes] & mask) != 0) return 0;
	}
	return 1;
}

static const char *req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	unsigned char n0 = (unsigned char)name[0];
	unsigned char nl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (size_t i = 0; i < req->header_count; i++) {
		const char *hn = req->headers[i].name;
		if (!hn) continue;
		unsigned char h0 = (unsigned char)hn[0];
		if (h0 >= 'A' && h0 <= 'Z') h0 = (unsigned char)(h0 + 32);
		if (h0 == nl && strcasecmp(hn, name) == 0) return req->headers[i].value;
	}
	return NULL;
}

static int ci_contains(const char *hay, const char *needle) {
	if (!hay || !needle) return 0;
	size_t nlen = strlen(needle);
	if (nlen == 0) return 1;
	for (const char *p = hay; *p; p++) {
		size_t i = 0;
		while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nlen) return 1;
	}
	return 0;
}

static int is_blocked_ua(const hw_app_http_req *req) {
	const char *ua = NULL;
	const char *accept = NULL;
	const char *lang = NULL;
	const char *sfm = NULL;
	if (req && req->headers) {
		for (size_t i = 0; i < req->header_count; i++) {
			const char *n = req->headers[i].name;
			if (!n) continue;
			unsigned char c0 = (unsigned char)n[0] | 0x20u;
			if (c0 == 'u' && !ua && strcasecmp(n, "User-Agent") == 0) {
				ua = req->headers[i].value;
			} else if (c0 == 'a') {
				if (!accept && strcasecmp(n, "Accept") == 0)
					accept = req->headers[i].value;
				else if (!lang && strcasecmp(n, "Accept-Language") == 0)
					lang = req->headers[i].value;
			} else if (c0 == 's' && !sfm && strcasecmp(n, "Sec-Fetch-Mode") == 0) {
				sfm = req->headers[i].value;
			}
		}
	}
	if (!ua || !*ua) return 1;
	static const char *const k_bots[] = {
	    "curl/",      "wget/",  "python-requests", "httpx/",     "go-http-client", "axios/",
	    "node-fetch", "undici", "headlesschrome",  "playwright", "puppeteer",      "selenium",
	    "scrapy",     "zgrab",  "masscan",         "nikto",
	};
	for (size_t i = 0; i < HW_ARRAY_LEN(k_bots); i++) {
		if (ci_contains(ua, k_bots[i])) return 1;
	}
	if (accept && strcmp(accept, "*/*") == 0 && !lang && !sfm) return 1;
	return 0;
}

static int is_exempt_path(const char *path) {
	if (!path || path[0] != '/') return 0;
	switch (path[1]) {
	case '.':
		return strncmp(path, "/.well-known/", 13) == 0;
	case 'h':
		return strcmp(path, "/health") == 0;
	case 'f':
		return strcmp(path, "/favicon.ico") == 0 || strcmp(path, "/favicon.svg") == 0;
	case 'i':
		return strcmp(path, "/icon.svg") == 0;
	case 'r':
		return strcmp(path, "/robots.txt") == 0 || strncmp(path, "/roblox/tix/", 12) == 0 ||
		       strcmp(path, "/roblox/tix") == 0;
	case 'a':
		return strcmp(path, "/ads.txt") == 0 || strncmp(path, "/assets/", 8) == 0 || strncmp(path, "/api/", 5) == 0;
	case 's':
		return strcmp(path, "/sw.js") == 0;
	case '_':
		return strcmp(path, "/_/v") == 0 || strncmp(path, "/_astro/", 8) == 0;
	case 'p':
		return strncmp(path, "/pipe/", 6) == 0;
	case 'w':
		return strncmp(path, "/wisp/", 6) == 0;
	case 'v':
		return strncmp(path, "/vendor/", 8) == 0;
	case 'l':
		return strncmp(path, "/libs/", 6) == 0;
	default:
		return 0;
	}
}

static int verify_clearance_cookie(const eg_state *st, const hw_app_http_req *req) {
	const char *cookie = req_hdr(req, "Cookie");
	if (!cookie) return 0;

	const char *p = cookie;
	while (*p) {
		while (*p == ' ' || *p == ';') p++;
		if (strncmp(p, "__estrogen_fw=", 14) == 0) {
			p += 14;
			const char *end = strchr(p, ';');
			size_t len = end ? (size_t)(end - p) : strlen(p);
			if (len > 0 && len < 160) {
				char tok[160];
				memcpy(tok, p, len);
				tok[len] = '\0';
				// Token: <rayId>.<exp>.<uaHash>.<mac>
				char *d1 = strchr(tok, '.');
				char *d2 = d1 ? strchr(d1 + 1, '.') : NULL;
				char *d3 = d2 ? strchr(d2 + 1, '.') : NULL;
				if (d1 && d2 && d3 && !strchr(d3 + 1, '.')) {
					*d1 = '\0';
					*d2 = '\0';
					*d3 = '\0';
					const char *ray_id = tok;
					const char *exp_s = d1 + 1;
					const char *ua_h = d2 + 1;
					const char *mac = d3 + 1;
					if (is_valid_hex16(ray_id) && is_valid_hex16(ua_h) && is_valid_hex64(mac)) {
						char *eptr = NULL;
						long long exp_ms = strtoll(exp_s, &eptr, 10);
						if (eptr != exp_s && *eptr == '\0' && exp_ms >= eg_now_ms(st)) {
							char want_ua[17];
							compute_ua_hash16(req_hdr(req, "User-Agent"), want_ua);
							if (hw_ct_equal((const uint8_t *)ua_h, (const uint8_t *)want_ua, 16)) {
								char want_mac[65];
								sign_clearance(st, ray_id, (int64_t)exp_ms, ua_h, want_mac);
								if (hw_ct_equal((const uint8_t *)mac, (const uint8_t *)want_mac, 64)) return 1;
							}
						}
					}
				}
			}
		}
		const char *semi = strchr(p, ';');
		if (!semi) break;
		p = semi + 1;
	}
	return 0;
}

static int replay_check_and_mark(eg_state *st, const char *nonce, int64_t now_ms, int64_t expires_ms) {
	pthread_mutex_lock(&st->replay_mu);
	for (size_t i = 0; i < EG_REPLAY_RING_SIZE; i++) {
		if (st->replay_ring[i].nonce[0] && st->replay_ring[i].expires_ms >= now_ms &&
		    strcmp(st->replay_ring[i].nonce, nonce) == 0) {
			pthread_mutex_unlock(&st->replay_mu);
			return 0; // replayed
		}
	}
	eg_replay_slot *slot = &st->replay_ring[st->replay_cursor++ % EG_REPLAY_RING_SIZE];
	memcpy(slot->nonce, nonce, 17);
	slot->expires_ms = expires_ms;
	pthread_mutex_unlock(&st->replay_mu);
	return 1;
}

// Tiny JSON field extractors for /__estrogen_fw/verify payload.
static int json_get_str(const char *body, const char *key, char *out, size_t cap) {
	size_t klen = strlen(key);
	if (klen + 3 > 64) return -1;
	char pat[64];
	pat[0] = '"';
	memcpy(pat + 1, key, klen);
	pat[1 + klen] = '"';
	pat[2 + klen] = '\0';
	const char *p = strstr(body, pat);
	if (!p) return -1;
	p += klen + 2;
	while (*p == ' ' || *p == '\t' || *p == ':') p++;
	if (*p != '"') return -1;
	p++;
	size_t n = 0;
	while (*p && *p != '"' && n + 1 < cap) {
		if (*p == '\\' && p[1]) p++;
		out[n++] = *p++;
	}
	if (*p != '"') return -1;
	out[n] = '\0';
	return 0;
}

static int json_get_i64(const char *body, const char *key, int64_t *out) {
	size_t klen = strlen(key);
	if (klen + 3 > 64) return -1;
	char pat[64];
	pat[0] = '"';
	memcpy(pat + 1, key, klen);
	pat[1 + klen] = '"';
	pat[2 + klen] = '\0';
	const char *p = strstr(body, pat);
	if (!p) return -1;
	p += klen + 2;
	while (*p == ' ' || *p == '\t' || *p == ':') p++;
	char *end = NULL;
	long long v = strtoll(p, &end, 10);
	if (end == p) return -1;
	*out = (int64_t)v;
	return 0;
}

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
	}
}

static void *eg_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	eg_state *st = calloc(1, sizeof(*st));
	if (!st) return NULL;
	pthread_mutex_init(&st->replay_mu, NULL);
	st->difficulty = EG_DEFAULT_DIFFICULTY;
	st->challenge_ttl_s = EG_DEFAULT_CHAL_TTL_S;
	st->cookie_max_age_s = EG_DEFAULT_COOKIE_TTL;
	st->max_score = EG_DEFAULT_MAX_SCORE;
	if (host) {
		st->wall_sec = host->wall_sec;
		st->clock_ud = host->clock_ud;
	}
	const char *sec = (host && host->arg && host->arg[0]) ? host->arg : getenv("ESTROGEN_FIREWALL_SECRET");
	if (sec && sec[0]) {
		size_t slen = strlen(sec);
		if (slen < 16) {
			if (err && err_cap) snprintf(err, err_cap, "ESTROGEN_FIREWALL_SECRET must be at least 16 bytes");
			pthread_mutex_destroy(&st->replay_mu);
			free(st);
			return NULL;
		}
		snprintf(st->secret, sizeof(st->secret), "%s", sec);
		st->secret_len = strlen(st->secret);
	} else {
		uint8_t rnd[32];
		if (hw_sys_random(rnd, sizeof(rnd)) != 0) {
			if (err && err_cap) snprintf(err, err_cap, "CSPRNG failed");
			pthread_mutex_destroy(&st->replay_mu);
			free(st);
			return NULL;
		}
		hex_encode_lower(rnd, sizeof(rnd), st->secret);
		st->secret_len = 64;
	}
	return st;
}

static int eg_handle_verify(eg_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	add_hdr(resp, "Cache-Control: no-store");
	if (is_blocked_ua(req) || !req->body || req->body_len == 0 || req->body_len > 8192) {
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"reason\":\"blocked\"}\n");
		return 1;
	}
	char body[8193];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	char ray_id[32], nonce[32], sig[128], verdict[32] = "";
	int64_t counter = -1, difficulty = 0, issued_at = 0, expires_at = 0, score = 0;
	if (json_get_str(body, "rayId", ray_id, sizeof(ray_id)) != 0 ||
	    json_get_str(body, "nonce", nonce, sizeof(nonce)) != 0 ||
	    json_get_str(body, "signature", sig, sizeof(sig)) != 0 || json_get_i64(body, "counter", &counter) != 0 ||
	    json_get_i64(body, "difficulty", &difficulty) != 0 || json_get_i64(body, "issuedAt", &issued_at) != 0 ||
	    json_get_i64(body, "expiresAt", &expires_at) != 0) {
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"reason\":\"malformed\"}\n");
		return 1;
	}
	(void)json_get_str(body, "verdict", verdict, sizeof(verdict));
	(void)json_get_i64(body, "score", &score);

	int64_t now_ms = eg_now_ms(st);
	if (!is_valid_hex16(ray_id) || !is_valid_hex16(nonce) || !is_valid_hex64(sig) || counter < 0 ||
	    difficulty < st->difficulty || expires_at < now_ms || strcmp(verdict, "bot") == 0 || score > st->max_score ||
	    strstr(body, "\"trusted\":false") != NULL) {
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"reason\":\"rejected\"}\n");
		return 1;
	}

	char want_sig[65];
	sign_challenge(st, ray_id, nonce, (int)difficulty, issued_at, expires_at, want_sig);
	if (!hw_ct_equal((const uint8_t *)sig, (const uint8_t *)want_sig, 64)) {
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"reason\":\"bad_sig\"}\n");
		return 1;
	}
	if (!pow_has_leading_zeros(ray_id, nonce, (uint64_t)counter, (int)difficulty)) {
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"reason\":\"bad_pow\"}\n");
		return 1;
	}
	if (!replay_check_and_mark(st, nonce, now_ms, expires_at)) {
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"reason\":\"replayed\"}\n");
		return 1;
	}

	char ua_hash[17], mac[65];
	compute_ua_hash16(req_hdr(req, "User-Agent"), ua_hash);
	int64_t exp_ms = now_ms + (int64_t)st->cookie_max_age_s * 1000LL;
	sign_clearance(st, ray_id, exp_ms, ua_hash, mac);

	char set_cookie[512];
	snprintf(set_cookie, sizeof(set_cookie),
	         "Set-Cookie: __estrogen_fw=%s.%lld.%s.%s; Path=/; Max-Age=%d; HttpOnly; SameSite=Lax; Secure", ray_id,
	         (long long)exp_ms, ua_hash, mac, st->cookie_max_age_s);
	add_hdr(resp, set_cookie);

	char ok_json[128];
	snprintf(ok_json, sizeof(ok_json), "{\"ok\":true,\"rayId\":\"%s\"}\n", ray_id);
	hw_app_http_resp_set_json(resp, 200, ok_json);
	return 1;
}

static int eg_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	eg_state *st = state;
	if (!st || !req || !req->path || !resp) return 0;

	if (strcmp(req->path, "/__estrogen_fw/verify") == 0 && strcmp(req->method, "POST") == 0) {
		return eg_handle_verify(st, req, resp);
	}
	if (is_exempt_path(req->path)) return 0;
	if (verify_clearance_cookie(st, req)) return 0; // verified human: pass through to site/upstream

	uint8_t rnd[16];
	if (hw_sys_random(rnd, sizeof(rnd)) != 0) {
		hw_app_http_resp_set_json(resp, 503, "{\"ok\":false,\"reason\":\"rng_failed\"}\n");
		return 1;
	}
	char ray_id[17], nonce[17], sig[65];
	hex_encode_lower(rnd, 8, ray_id);
	hex_encode_lower(rnd + 8, 8, nonce);

	char ray_hdr[48];
	snprintf(ray_hdr, sizeof(ray_hdr), "X-Ray-Id: %s", ray_id);
	add_hdr(resp, "Cache-Control: no-store");
	add_hdr(resp, ray_hdr);

	if (is_blocked_ua(req)) {
		char deny[256];
		int n = snprintf(deny, sizeof(deny),
		                 "<!doctype html><title>Access denied</title><p>Access denied (Ray ID: %s)</p>\n", ray_id);
		resp->status = 403;
		memcpy(resp->content_type, "text/html; charset=utf-8", sizeof("text/html; charset=utf-8"));
		hw_app_http_resp_set_body(resp, deny, (size_t)(n > 0 ? n : 0));
		return 1;
	}

	int64_t issued = eg_now_ms(st);
	int64_t expires = issued + (int64_t)st->challenge_ttl_s * 1000LL;
	sign_challenge(st, ray_id, nonce, st->difficulty, issued, expires, sig);

	char html[1024];
	int n = snprintf(html, sizeof(html),
	                 "<!doctype html><html><head><meta charset=\"utf-8\"><title>Just a moment...</title></head>"
	                 "<body><noscript>Enable JavaScript to continue.</noscript>"
	                 "<script>window.__EG_CHAL={rayId:\"%s\",nonce:\"%s\",difficulty:%d,issuedAt:%lld,expiresAt:%lld,"
	                 "signature:\"%s\",verifyPath:\"/__estrogen_fw/verify\"};</script></body></html>\n",
	                 ray_id, nonce, st->difficulty, (long long)issued, (long long)expires, sig);
	resp->status = 403;
	memcpy(resp->content_type, "text/html; charset=utf-8", sizeof("text/html; charset=utf-8"));
	hw_app_http_resp_set_body(resp, html, (size_t)(n > 0 ? n : 0));
	return 1;
}

static void eg_destroy(void *state) {
	eg_state *st = state;
	if (!st) return;
	pthread_mutex_destroy(&st->replay_mu);
	free(st);
}

static const hw_app_module K_ESTROGEN_GATE_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "estrogen_gate",
    .default_mounts = {NULL},
    .default_mount_count = 0, // intercepts all non-exempt paths on the vhost
    .init = eg_init,
    .on_http = eg_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = eg_destroy,
};

const hw_app_module *hw_app_estrogen_gate_v1(void) {
	return &K_ESTROGEN_GATE_MODULE;
}
