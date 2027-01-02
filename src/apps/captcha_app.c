/*
 * apps/captcha_app.c - Live HTTP Captcha & Fingerprinting service (`captcha_app`) for holyWisp.
 *
 * Wires `captcha_gen.h`, `captcha_challenge.h`, `captcha_conveyor.h`, and `fingerprint.h`
 * into a first-party holyWisp app module (`HW_APP_ABI_VERSION 1`).
 */
#include "captcha_app.h"

#include "captcha_challenge.h"

/*
 * `captcha_gen.h` and `captcha_conveyor.h` both define a struct named `hw_captcha_tile`.
 * Rename the generator's tile struct in this translation unit only so both headers can be
 * used side-by-side without modifying either header.
 */
#define hw_captcha_tile hw_captcha_gen_tile_t
#include "captcha_gen.h"
#undef hw_captcha_tile

#include "holywisp/aead.h"
#include "holywisp/hw.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include "../server/fingerprint.h"
#include "captcha_conveyor.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define CAPTCHA_APP_SECRET_LEN   32u
#define CAPTCHA_APP_PREFIX       "/captcha"
#define CAPTCHA_APP_IMAGE_PREFIX "/captcha/image/"
#define CAPTCHA_APP_MCP_PREFIX   "/_captcha"

typedef struct captcha_pending_slot {
	int used;
	int image_served;
	hw_captcha_challenge ch;
	char fp_hash[HW_FP_SHA256_HEX];
	int64_t issued_ms;
} captcha_pending_slot;

typedef struct captcha_app_state {
	uint8_t secret[64];
	size_t secret_len;
	hw_captcha_store *store;
	hw_captcha_conveyor *conveyor;
	hw_captcha_gen *gen;
	hw_fp_profile fp_profile;
	int64_t (*wall_sec)(void *ud);
	uint64_t (*now_ms)(void *ud);
	void *clock_ud;
	int64_t clearance_ttl_s;
	int allow_match_count;
	int require_pow;

	pthread_mutex_t mu;
	captcha_pending_slot pending[HW_CAPTCHA_APP_PENDING_CAP];
	size_t pending_cursor;
	uint64_t tiles_per_class[HW_CAPTCHA_CLASS_COUNT];
	uint64_t issued_total;
	uint64_t verified_ok_total;
	uint64_t verified_fail_total;
	uint64_t images_served_total;
	uint64_t images_rejected_total;
	uint64_t conveyor_empty_total;
} captcha_app_state;

// ---- Small utility helpers --------------------------------------------------------------------

static uint64_t sm64(uint64_t x) {
	x += 0x9e3779b97f4a7c15ULL;
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
	x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
	return x ^ (x >> 31);
}

static uint64_t hash_str_u64(const char *s) {
	uint64_t h = 0xcbf29ce484222325ULL;
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			h ^= (uint64_t)(*p);
			h *= 0x100000001b3ULL;
		}
	}
	return sm64(h);
}

static int64_t app_now_sec(const captcha_app_state *st) {
	if (st && st->wall_sec) return st->wall_sec(st->clock_ud);
	return (int64_t)time(NULL);
}

static int64_t app_now_ms(const captcha_app_state *st) {
	if (st && st->now_ms) return (int64_t)st->now_ms(st->clock_ud);
	return app_now_sec(st) * 1000LL;
}

static int64_t store_clock_bridge(void *ud) {
	const captcha_app_state *st = ud;
	return app_now_sec(st);
}

static void hex_encode_lower(const uint8_t *in, size_t len, char *out) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < len; i++) {
		out[i * 2] = hex[in[i] >> 4];
		out[i * 2 + 1] = hex[in[i] & 0x0fu];
	}
	out[len * 2] = '\0';
}

static const int8_t CAPP_HEX_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static int hex_decode_exact(const char *hex, uint8_t *out, size_t out_len) {
	if (!hex || !out) return -1;
	for (size_t i = 0; i < out_len; i++) {
		int hi = CAPP_HEX_VAL[(unsigned char)hex[i * 2]];
		int lo = CAPP_HEX_VAL[(unsigned char)hex[i * 2 + 1]];
		if ((hi | lo) < 0) return -1;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return hex[out_len * 2] == '\0' ? 0 : -1;
}

static int is_valid_hex_n(const char *s, size_t n) {
	if (!s) return 0;
	for (size_t i = 0; i < n; i++) {
		if (CAPP_HEX_VAL[(unsigned char)s[i]] < 0) return 0;
	}
	return s[n] == '\0';
}

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	size_t n = strlen(line);
	if (n >= HW_APP_MAX_HDR_LINE) n = HW_APP_MAX_HDR_LINE - 1;
	char *dst = resp->extra_headers[resp->extra_header_count++];
	memcpy(dst, line, n);
	dst[n] = '\0';
}

static void add_private_headers(hw_app_http_resp *resp) {
	add_hdr(resp, "Cache-Control: no-store, private");
	add_hdr(resp, "X-Content-Type-Options: nosniff");
}

static int is_loopback_ip(const char *ip) {
	if (!ip || !ip[0]) return 1;
	if (strcmp(ip, "127.0.0.1") == 0 || strcmp(ip, "::1") == 0 || strcmp(ip, "localhost") == 0) return 1;
	if (strncmp(ip, "127.", 4) == 0) return 1;
	if (strcmp(ip, "::ffff:127.0.0.1") == 0) return 1;
	return 0;
}

// ---- Minimal strict JSON body field extractors ------------------------------------------------

static const char *json_find_key(const char *json, const char *key) {
	if (!json || !key) return NULL;
	size_t klen = strlen(key);
	if (klen + 3 > 96) return NULL;
	char pat[96];
	pat[0] = '"';
	memcpy(pat + 1, key, klen);
	pat[klen + 1] = '"';
	pat[klen + 2] = '\0';
	size_t pn = klen + 2;
	const char *p = json;
	while ((p = strstr(p, pat)) != NULL) {
		const char *after = p + pn;
		while (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n') after++;
		if (*after == ':') {
			after++;
			while (*after == ' ' || *after == '\t' || *after == '\r' || *after == '\n') after++;
			return after;
		}
		p += pn;
	}
	return NULL;
}

static int json_get_str(const char *json, const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	const char *v = json_find_key(json, key);
	if (!v || *v != '"') return -1;
	v++;
	size_t n = 0;
	while (*v && *v != '"') {
		if (*v == '\\' && v[1]) v++;
		if (n + 1 >= cap) return -1;
		out[n++] = *v++;
	}
	if (*v != '"') return -1;
	out[n] = '\0';
	return 0;
}

static int json_get_i64(const char *json, const char *key, int64_t *out) {
	if (!out) return -1;
	const char *v = json_find_key(json, key);
	if (!v) return -1;
	if (*v != '-' && !isdigit((unsigned char)*v)) return -1;
	char *end = NULL;
	errno = 0;
	long long val = strtoll(v, &end, 10);
	if (errno != 0 || end == v) return -1;
	*out = (int64_t)val;
	return 0;
}

static int json_get_bool(const char *json, const char *key, int *out) {
	if (!out) return -1;
	const char *v = json_find_key(json, key);
	if (!v) return -1;
	if (strncmp(v, "true", 4) == 0 && !isalnum((unsigned char)v[4])) {
		*out = 1;
		return 0;
	}
	if (strncmp(v, "false", 5) == 0 && !isalnum((unsigned char)v[5])) {
		*out = 0;
		return 0;
	}
	return -1;
}

// Parse `"answer": [0, 3, 5]` or `"answer": 4` (or `"indices": [...]`) into hw_captcha_answer.
static int json_get_answer(const char *json, hw_captcha_answer *out) {
	if (!json || !out) return -1;
	memset(out, 0, sizeof(*out));
	const char *v = json_find_key(json, "answer");
	if (!v) v = json_find_key(json, "indices");
	if (!v) return -1;

	if (*v == '[') {
		v++;
		while (*v) {
			while (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n') v++;
			if (*v == ']') return 0;
			if (!isdigit((unsigned char)*v)) return -1;
			char *end = NULL;
			errno = 0;
			long idx = strtol(v, &end, 10);
			if (errno != 0 || end == v || idx < 0 || idx > 255) return -1;
			if (out->count >= HW_CAPTCHA_MAX_ANSWER_LEN) return -1;
			out->indices[out->count++] = (uint8_t)idx;
			v = end;
			while (*v == ' ' || *v == '\t' || *v == '\r' || *v == '\n') v++;
			if (*v == ',') {
				v++;
			} else if (*v == ']') {
				return 0;
			} else {
				return -1;
			}
		}
		return -1;
	}

	if (isdigit((unsigned char)*v)) {
		char *end = NULL;
		errno = 0;
		long idx = strtol(v, &end, 10);
		if (errno != 0 || end == v || idx < 0 || idx > 255) return -1;
		out->indices[0] = (uint8_t)idx;
		out->count = 1;
		return 0;
	}

	return -1;
}

// ---- Query parameter parser -------------------------------------------------------------------

static int query_get_param(const char *query, const char *name, char *out, size_t cap) {
	if (!query || !name || !out || cap == 0) return -1;
	size_t nlen = strlen(name);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t seglen = amp ? (size_t)(amp - p) : strlen(p);
		if (seglen > nlen && strncmp(p, name, nlen) == 0 && p[nlen] == '=') {
			size_t vlen = seglen - nlen - 1u;
			if (vlen + 1u > cap) return -1;
			memcpy(out, p + nlen + 1u, vlen);
			out[vlen] = '\0';
			return 0;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return -1;
}

// ---- Server-side HTTP fingerprinting ----------------------------------------------------------

static void fingerprint_request(const captcha_app_state *st, const hw_app_http_req *req, hw_fp_client *fp_out,
                                hw_fp_score_result *score_out) {
	memset(fp_out, 0, sizeof(*fp_out));
	memset(score_out, 0, sizeof(*score_out));

	char raw[8192];
	size_t pos = 0;
	const char *method = (req && req->method && req->method[0]) ? req->method : "GET";
	const char *path = (req && req->path && req->path[0]) ? req->path : "/";

	size_t mlen = strlen(method);
	size_t plen = strlen(path);
	const char *q = (req && req->query) ? req->query : "";
	size_t qlen = q[0] ? strlen(q) : 0;
	size_t rneed = mlen + 1u + plen + (qlen ? 1u + qlen : 0u) + 11u;
	if (rneed < sizeof(raw)) {
		memcpy(raw + pos, method, mlen);
		pos += mlen;
		raw[pos++] = ' ';
		memcpy(raw + pos, path, plen);
		pos += plen;
		if (qlen) {
			raw[pos++] = '?';
			memcpy(raw + pos, q, qlen);
			pos += qlen;
		}
		memcpy(raw + pos, " HTTP/1.1\r\n", 11);
		pos += 11;
	}

	int saw_host = 0;
	if (req && req->headers) {
		for (size_t i = 0; i < req->header_count && pos + 8 < sizeof(raw); i++) {
			const char *hn = req->headers[i].name;
			const char *hv = req->headers[i].value ? req->headers[i].value : "";
			if (!hn || !hn[0]) continue;
			if ((hn[0] == 'H' || hn[0] == 'h') && strcasecmp(hn, "Host") == 0) saw_host = 1;
			size_t hnl = strlen(hn);
			size_t hvl = strlen(hv);
			if (pos + hnl + 2u + hvl + 2u >= sizeof(raw) - 4) break;
			memcpy(raw + pos, hn, hnl);
			pos += hnl;
			raw[pos++] = ':';
			raw[pos++] = ' ';
			memcpy(raw + pos, hv, hvl);
			pos += hvl;
			raw[pos++] = '\r';
			raw[pos++] = '\n';
		}
	}
	if (!saw_host && req && req->host && req->host[0] && pos + 16 < sizeof(raw)) {
		size_t hl = strlen(req->host);
		if (pos + 6u + hl + 2u < sizeof(raw) - 4) {
			memcpy(raw + pos, "Host: ", 6);
			pos += 6;
			memcpy(raw + pos, req->host, hl);
			pos += hl;
			raw[pos++] = '\r';
			raw[pos++] = '\n';
		}
	}
	if (pos + 2 < sizeof(raw)) {
		raw[pos++] = '\r';
		raw[pos++] = '\n';
		raw[pos] = '\0';
	}

	if (hw_fp_http_parse((const uint8_t *)raw, pos, HW_FP_TRANSPORT_HTTP1, &fp_out->http) == 0) {
		(void)hw_fp_client_finalize(fp_out);
		(void)hw_fingerprint_score(fp_out, &st->fp_profile, score_out);
	} else {
		// Fallback hash if raw head could not be parsed.
		uint8_t dig[HW_SHA256_LEN];
		const char *ip = (req && req->client_ip) ? req->client_ip : "unknown";
		hw_sha256(ip, strlen(ip), dig);
		hex_encode_lower(dig, HW_SHA256_LEN, fp_out->combined_hash);
		score_out->score = 50;
		score_out->verdict = HW_FP_VERDICT_SUSPECT;
		score_out->challenge_required = 1;
	}
}

// ---- Clearance token signing & verification (bound to fp_hash) --------------------------------

static void sign_clearance_mac(const captcha_app_state *st, const char *id_hex, int64_t exp_sec, const char *fp_hash,
                               char out_hex[65]) {
	char msg[256];
	int n = snprintf(msg, sizeof(msg), "hw-captcha-cl:v1:%s:%lld:%s", id_hex, (long long)exp_sec, fp_hash);
	uint8_t mac[HW_SHA256_LEN];
	hw_hmac_sha256(st->secret, st->secret_len, msg, (size_t)(n > 0 ? n : 0), mac);
	hex_encode_lower(mac, HW_SHA256_LEN, out_hex);
	hw_memzero(mac, sizeof(mac));
}

static int format_clearance_token(const captcha_app_state *st, const char *id_hex, int64_t exp_sec, const char *fp_hash,
                                  char *out, size_t cap) {
	char mac_hex[65];
	sign_clearance_mac(st, id_hex, exp_sec, fp_hash, mac_hex);
	char fp_prefix[17];
	memcpy(fp_prefix, fp_hash, 16);
	fp_prefix[16] = '\0';
	int n = snprintf(out, cap, "%s.%lld.%s.%s", id_hex, (long long)exp_sec, fp_prefix, mac_hex);
	hw_memzero(mac_hex, sizeof(mac_hex));
	if (n <= 0 || (size_t)n >= cap) return -1;
	return 0;
}

int hw_captcha_app_verify_clearance(const void *state, const char *token, const char *fp_hash, int64_t now_sec) {
	const captcha_app_state *st = state;
	if (!st || !token || !fp_hash) return -1;
	if (!is_valid_hex_n(fp_hash, 64)) return -1;

	// Format: <id_hex:32>.<exp_sec>.<fp_prefix:16>.<mac_hex:64>
	const char *d1 = strchr(token, '.');
	if (!d1 || (size_t)(d1 - token) != 32u) return -1;
	const char *d2 = strchr(d1 + 1, '.');
	if (!d2 || d2 == d1 + 1) return -1;
	const char *d3 = strchr(d2 + 1, '.');
	if (!d3 || (size_t)(d3 - (d2 + 1)) != 16u) return -1;
	if (strlen(d3 + 1) != 64u) return -1;

	char id_hex[33];
	memcpy(id_hex, token, 32);
	id_hex[32] = '\0';
	if (!is_valid_hex_n(id_hex, 32)) return -1;

	char exp_buf[32];
	size_t exp_len = (size_t)(d2 - (d1 + 1));
	if (exp_len == 0 || exp_len >= sizeof(exp_buf)) return -1;
	memcpy(exp_buf, d1 + 1, exp_len);
	exp_buf[exp_len] = '\0';
	char *end = NULL;
	errno = 0;
	long long exp_sec = strtoll(exp_buf, &end, 10);
	if (errno != 0 || !end || *end != '\0') return -1;

	int64_t check_now = now_sec > 0 ? now_sec : app_now_sec(st);
	if (check_now > (int64_t)exp_sec) return -1;

	// Constant-time check of fp_prefix and full HMAC bound to fp_hash.
	if (!hw_ct_equal((const uint8_t *)(d2 + 1), (const uint8_t *)fp_hash, 16)) return -1;

	const char *given_mac = d3 + 1;
	if (!is_valid_hex_n(given_mac, 64)) return -1;

	char want_mac[65];
	sign_clearance_mac(st, id_hex, (int64_t)exp_sec, fp_hash, want_mac);
	int ok = hw_ct_equal((const uint8_t *)given_mac, (const uint8_t *)want_mac, 64);
	hw_memzero(want_mac, sizeof(want_mac));
	return ok ? 0 : -1;
}

// ---- Conveyor producer backed by captcha_gen --------------------------------------------------

static int conveyor_produce_tile(uint64_t seed, void *ctx, hw_captcha_tile *out) {
	captcha_app_state *st = ctx;
	if (!st || !st->gen || !out) {
		errno = EINVAL;
		return -1;
	}
	hw_captcha_gen_tile_t gt;
	memset(&gt, 0, sizeof(gt));
	if (hw_captcha_gen_tile(st->gen, seed, &gt) != 0) return -1;

	// Transfer RGBA ownership directly to the conveyor slot (zero extra copy).
	out->data = gt.rgba;
	out->len = (size_t)gt.width * (size_t)gt.height * 4u;
	out->width = (uint16_t)gt.width;
	out->height = (uint16_t)gt.height;
	out->class_id = (uint8_t)gt.label;
	out->difficulty = gt.difficulty;
	return 0;
}

// ---- Pending challenge table (mutex-protected, bounded ring) ----------------------------------

static void pending_store_locked(captcha_app_state *st, const hw_captcha_challenge *ch, const char *fp_hash,
                                 int64_t issued_ms) {
	int64_t now = app_now_sec(st);
	// Prefer an empty or expired slot before overwriting via cursor.
	size_t chosen = st->pending_cursor;
	for (size_t i = 0; i < HW_CAPTCHA_APP_PENDING_CAP; i++) {
		size_t idx = (st->pending_cursor + i) % HW_CAPTCHA_APP_PENDING_CAP;
		if (!st->pending[idx].used || st->pending[idx].ch.consumed || st->pending[idx].ch.expires_at < now) {
			chosen = idx;
			break;
		}
	}
	st->pending_cursor = (chosen + 1u) % HW_CAPTCHA_APP_PENDING_CAP;

	captcha_pending_slot *slot = &st->pending[chosen];
	hw_memzero(slot, sizeof(*slot));
	slot->used = 1;
	slot->image_served = 0;
	slot->ch = *ch;
	snprintf(slot->fp_hash, sizeof(slot->fp_hash), "%s", fp_hash ? fp_hash : "");
	slot->issued_ms = issued_ms;
}

static captcha_pending_slot *pending_find_locked(captcha_app_state *st, const char *id_hex) {
	if (!id_hex || !is_valid_hex_n(id_hex, 32)) return NULL;
	for (size_t i = 0; i < HW_CAPTCHA_APP_PENDING_CAP; i++) {
		if (st->pending[i].used &&
		    hw_ct_equal((const uint8_t *)st->pending[i].ch.id_hex, (const uint8_t *)id_hex, 32)) {
			return &st->pending[i];
		}
	}
	return NULL;
}

// ---- Render 3x3 PNG from challenge render_spec ------------------------------------------------

static int render_challenge_png(const hw_captcha_render_spec *spec, uint8_t **out_png, size_t *out_len) {
	if (!spec || !out_png || !out_len) return -1;

	uint32_t tile_sz = spec->tile_size_px;
	if (tile_sz < HW_CAPTCHA_MIN_TILE_SIZE) tile_sz = HW_CAPTCHA_DEFAULT_TILE_SIZE;
	if (tile_sz > HW_CAPTCHA_MAX_TILE_SIZE) tile_sz = HW_CAPTCHA_MAX_TILE_SIZE;
	uint32_t gap = HW_CAPTCHA_DEFAULT_GRID_GAP;
	uint32_t grid_w = tile_sz * HW_CAPTCHA_GRID_DIM + gap * (HW_CAPTCHA_GRID_DIM - 1u);
	uint32_t grid_h = grid_w;

	hw_captcha_gen_cfg gcfg = hw_captcha_gen_cfg_default();
	gcfg.tile_size = tile_sz;
	gcfg.grid_gap = gap;
	gcfg.decoy_similarity = spec->decoy_similarity;
	hw_captcha_gen *rgen = hw_captcha_gen_init(&gcfg);
	if (!rgen) return -1;

	size_t rgba_len = (size_t)grid_w * (size_t)grid_h * 4u;
	uint8_t *rgba = malloc(rgba_len);
	if (!rgba) {
		hw_captcha_gen_free(rgen);
		return -1;
	}
	// Neutral dark border background.
	uint32_t bg_px;
	const uint8_t bg_bytes[4] = {24u, 26u, 32u, 255u};
	memcpy(&bg_px, bg_bytes, sizeof(bg_px));
	uint32_t *px = (uint32_t *)rgba;
	size_t n_px = rgba_len / 4u;
	for (size_t i = 0; i < n_px; i++) px[i] = bg_px;

	int rc = 0;
	for (uint32_t i = 0; i < HW_CAPTCHA_GRID_TILES; i++) {
		hw_captcha_class cls = (hw_captcha_class)(spec->tile_classes[i] % HW_CAPTCHA_CLASS_COUNT);
		uint64_t tseed = sm64(spec->tile_seed ^ ((uint64_t)(i + 1u) * 0x9e3779b97f4a7c15ULL));
		hw_captcha_gen_tile_t gt;
		memset(&gt, 0, sizeof(gt));
		if (hw_captcha_gen_tile_class(rgen, tseed, cls, &gt) != 0) {
			rc = -1;
			break;
		}
		uint32_t row = i / HW_CAPTCHA_GRID_DIM;
		uint32_t col = i % HW_CAPTCHA_GRID_DIM;
		uint32_t ox = col * (tile_sz + gap);
		uint32_t oy = row * (tile_sz + gap);
		for (uint32_t y = 0; y < tile_sz && y < gt.height; y++) {
			uint8_t *dst = rgba + ((size_t)(oy + y) * grid_w + ox) * 4u;
			const uint8_t *src = gt.rgba + (size_t)y * gt.width * 4u;
			memcpy(dst, src, (size_t)tile_sz * 4u);
		}
		hw_captcha_tile_free(&gt);
	}

	hw_captcha_gen_free(rgen);
	if (rc == 0) {
		rc = hw_captcha_gen_png(rgba, grid_w, grid_h, out_png, out_len);
	}
	hw_memzero(rgba, rgba_len);
	free(rgba);
	return rc;
}

// ---- Route handlers ---------------------------------------------------------------------------

static int parse_family_str(const char *s, hw_captcha_family *out) {
	if (!s || !s[0] || strcmp(s, "grid-select") == 0 || strcmp(s, "count") == 0) {
		*out = HW_CAPTCHA_FAMILY_GRID_SELECT;
		return 0;
	}
	if (strcmp(s, "dot-target") == 0) {
		*out = HW_CAPTCHA_FAMILY_DOT_TARGET;
		return 0;
	}
	if (strcmp(s, "odd-one-out") == 0) {
		*out = HW_CAPTCHA_FAMILY_ODD_ONE_OUT;
		return 0;
	}
	if (strcmp(s, "sequence") == 0) {
		*out = HW_CAPTCHA_FAMILY_SEQUENCE;
		return 0;
	}
	return -1;
}

static int handle_challenge(captcha_app_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	add_private_headers(resp);

	// 1. Server-side HTTP fingerprinting (never trusts client-supplied scores).
	hw_fp_client fp;
	hw_fp_score_result fp_res;
	fingerprint_request(st, req, &fp, &fp_res);

	// 2. Pull a pre-generated tile from the conveyor belt. Zero on-demand generation bypass.
	hw_captcha_tile popped;
	memset(&popped, 0, sizeof(popped));
	if (hw_captcha_conveyor_pop(st->conveyor, &popped) != 0) {
		pthread_mutex_lock(&st->mu);
		st->conveyor_empty_total++;
		pthread_mutex_unlock(&st->mu);
		add_hdr(resp, "Retry-After: 1");
		hw_app_http_resp_set_json(resp, 503, "{\"ok\":false,\"error\":\"conveyor_empty\",\"retry_after\":1}\n");
		return 1;
	}
	uint8_t popped_class = popped.class_id;
	hw_captcha_tile_clear(&popped);

	// 3. Parse optional request JSON options.
	hw_captcha_issue_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.family = HW_CAPTCHA_FAMILY_GRID_SELECT;

	char client_key[128];
	snprintf(client_key, sizeof(client_key), "%s:%.16s", (req->client_ip && req->client_ip[0]) ? req->client_ip : "0",
	         fp.combined_hash);
	opts.client_key = client_key;

	if (req->body && req->body_len > 0 && req->body_len < 4096u) {
		char body[4096];
		memcpy(body, req->body, req->body_len);
		body[req->body_len] = '\0';

		char fam[32];
		if (json_get_str(body, "family", fam, sizeof(fam)) == 0) {
			if (parse_family_str(fam, &opts.family) != 0) {
				hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_family\"}\n");
				return 1;
			}
		}
		int64_t diff = 0;
		if (json_get_i64(body, "difficulty", &diff) == 0) {
			if (diff < 0) diff = 0;
			if (diff > 100) diff = 100;
			opts.has_difficulty = 1;
			opts.difficulty = (uint32_t)diff;
		}
		if (st->allow_match_count) {
			int64_t mc = 0;
			if (json_get_i64(body, "match_count", &mc) == 0 && mc >= 0 && mc <= 9) {
				opts.has_match_count = 1;
				opts.match_count = (uint32_t)mc;
			}
		}
	}

	// 4. Issue challenge via hw_captcha_issue.
	hw_captcha_challenge ch;
	memset(&ch, 0, sizeof(ch));
	if (hw_captcha_issue(st->store, &opts, &ch) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"issue_failed\"}\n");
		return 1;
	}

	int64_t issued_ms = app_now_ms(st);
	pthread_mutex_lock(&st->mu);
	if (popped_class < HW_CAPTCHA_CLASS_COUNT) st->tiles_per_class[popped_class]++;
	st->issued_total++;
	pending_store_locked(st, &ch, fp.combined_hash, issued_ms);
	pthread_mutex_unlock(&st->mu);

	// 5. Serialize strictly client-safe payload (never leaks solution_hash, tile_seed, or tile_classes).
	char payload_json[1024];
	int pn = hw_captcha_payload_to_json(&ch, payload_json, sizeof(payload_json));
	if (pn <= 2 || payload_json[pn - 1] != '}') {
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"serialize_failed\"}\n");
		return 1;
	}
	payload_json[pn - 1] = '\0'; // strip trailing '}' so we can append ok/fp_hash/bot_score cleanly

	char out[1536];
	snprintf(out, sizeof(out), "%s,\"ok\":true,\"bot_score\":%d,\"fp_hash\":\"%s\"}\n", payload_json, fp_res.score,
	         fp.combined_hash);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_image(captcha_app_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	add_private_headers(resp);

	size_t pfx_len = strlen(CAPTCHA_APP_IMAGE_PREFIX);
	const char *id_hex = req->path + pfx_len;
	if (!is_valid_hex_n(id_hex, 32) || !req->query) {
		pthread_mutex_lock(&st->mu);
		st->images_rejected_total++;
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"reason\":\"bad_signature\"}\n");
		return 1;
	}

	char exp_str[32];
	char sig_hex[HW_CAPTCHA_SIG_HEX_LEN];
	if (query_get_param(req->query, "exp", exp_str, sizeof(exp_str)) != 0 ||
	    query_get_param(req->query, "sig", sig_hex, sizeof(sig_hex)) != 0) {
		pthread_mutex_lock(&st->mu);
		st->images_rejected_total++;
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"reason\":\"bad_signature\"}\n");
		return 1;
	}

	char *end = NULL;
	errno = 0;
	long long exp_val = strtoll(exp_str, &end, 10);
	if (errno != 0 || !end || *end != '\0') {
		pthread_mutex_lock(&st->mu);
		st->images_rejected_total++;
		pthread_mutex_unlock(&st->mu);
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"reason\":\"bad_signature\"}\n");
		return 1;
	}

	hw_captcha_reason reason = HW_CAPTCHA_OK;
	if (hw_captcha_verify_image_ref(st->store, id_hex, (int64_t)exp_val, sig_hex, &reason) != 0) {
		pthread_mutex_lock(&st->mu);
		st->images_rejected_total++;
		pthread_mutex_unlock(&st->mu);
		char err_json[128];
		snprintf(err_json, sizeof(err_json), "{\"ok\":false,\"reason\":\"%s\"}\n", hw_captcha_reason_str(reason));
		hw_app_http_resp_set_json(resp, 403, err_json);
		return 1;
	}

	// Single-use lookup & render-spec copy under lock.
	hw_captcha_render_spec spec;
	int found_ok = 0;
	const char *reject_reason = "not_found";
	int64_t now = app_now_sec(st);

	pthread_mutex_lock(&st->mu);
	captcha_pending_slot *slot = pending_find_locked(st, id_hex);
	if (!slot) {
		reject_reason = "not_found";
		st->images_rejected_total++;
	} else if (slot->image_served || slot->ch.consumed) {
		reject_reason = "replay";
		st->images_rejected_total++;
	} else if (now > slot->ch.expires_at) {
		reject_reason = "expired";
		st->images_rejected_total++;
	} else {
		slot->image_served = 1;
		spec = slot->ch.render;
		found_ok = 1;
		st->images_served_total++;
	}
	pthread_mutex_unlock(&st->mu);

	if (!found_ok) {
		char err_json[128];
		snprintf(err_json, sizeof(err_json), "{\"ok\":false,\"reason\":\"%s\"}\n", reject_reason);
		hw_app_http_resp_set_json(resp, 403, err_json);
		return 1;
	}

	uint8_t *png = NULL;
	size_t png_len = 0;
	if (render_challenge_png(&spec, &png, &png_len) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"render_failed\"}\n");
		return 1;
	}

	resp->status = 200;
	memcpy(resp->content_type, "image/png", 10);
	int set_rc = hw_app_http_resp_set_body(resp, png, png_len);
	free(png);
	if (set_rc != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"oom\"}\n");
	}
	return 1;
}

static const char *reason_code_upper(hw_captcha_reason r) {
	switch (r) {
	case HW_CAPTCHA_OK:
		return "OK";
	case HW_CAPTCHA_REJECT_INVALID_INPUT:
		return "INVALID_INPUT";
	case HW_CAPTCHA_REJECT_EXPIRED:
		return "EXPIRED";
	case HW_CAPTCHA_REJECT_REPLAY:
		return "REPLAY";
	case HW_CAPTCHA_REJECT_ATTEMPTS_EXHAUSTED:
		return "ATTEMPTS_EXHAUSTED";
	case HW_CAPTCHA_REJECT_WRONG_ANSWER:
		return "WRONG_ANSWER";
	case HW_CAPTCHA_REJECT_MALFORMED_ANSWER:
		return "MALFORMED_ANSWER";
	case HW_CAPTCHA_REJECT_BAD_POW:
		return "BAD_POW";
	case HW_CAPTCHA_REJECT_BOT_SCORE:
		return "BOT_SCORE";
	case HW_CAPTCHA_REJECT_TOO_FAST:
		return "TOO_FAST";
	case HW_CAPTCHA_REJECT_BAD_SIGNATURE:
		return "BAD_SIGNATURE";
	case HW_CAPTCHA_REJECT_LOCKED_OUT:
		return "LOCKED_OUT";
	default:
		return "REJECTED";
	}
}

static int handle_verify(captcha_app_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int is_mcp) {
	add_private_headers(resp);

	if (!req->body || req->body_len == 0 || req->body_len >= 8192u) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"accepted\":false,\"reason\":\"invalid_input\"}\n");
		return 1;
	}

	char body[8192];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	char id_hex[HW_CAPTCHA_ID_HEX_LEN];
	if (json_get_str(body, "id", id_hex, sizeof(id_hex)) != 0 &&
	    json_get_str(body, "challengeId", id_hex, sizeof(id_hex)) != 0 &&
	    json_get_str(body, "challenge_id", id_hex, sizeof(id_hex)) != 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"accepted\":false,\"reason\":\"missing_id\"}\n");
		return 1;
	}
	if (!is_valid_hex_n(id_hex, 32)) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"accepted\":false,\"reason\":\"invalid_id\"}\n");
		return 1;
	}

	hw_captcha_answer ans;
	if (json_get_answer(body, &ans) != 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"accepted\":false,\"reason\":\"malformed_answer\"}\n");
		return 1;
	}

	// Server-side fingerprinting: ALWAYS computed from the live HTTP request.
	// Any client-reported score in the JSON body is read ONLY for telemetry and NEVER trusted.
	hw_fp_client fp;
	hw_fp_score_result fp_res;
	fingerprint_request(st, req, &fp, &fp_res);

	hw_captcha_client_facts facts;
	memset(&facts, 0, sizeof(facts));

	char client_key[128];
	snprintf(client_key, sizeof(client_key), "%s:%.16s", (req->client_ip && req->client_ip[0]) ? req->client_ip : "0",
	         fp.combined_hash);
	facts.client_key = client_key;

	// Enforce server-side bot score on public /captcha/verify (loopback MCP control skips UA check).
	facts.check_server_bot_score = is_mcp ? 0 : 1;
	facts.server_bot_score = (uint32_t)(fp_res.score > 0 ? fp_res.score : 0);

	int64_t untrusted_score = 0;
	if (json_get_i64(body, "score", &untrusted_score) == 0 || json_get_i64(body, "bot_score", &untrusted_score) == 0 ||
	    json_get_i64(body, "client_reported_score", &untrusted_score) == 0) {
		facts.client_reported_score = untrusted_score > 0 ? (uint32_t)untrusted_score : 0u;
	}

	// Optional or required PoW proof fields.
	char pow_ray_id[64] = "";
	char pow_nonce[64] = "";
	int has_ray = (json_get_str(body, "pow_ray_id", pow_ray_id, sizeof(pow_ray_id)) == 0 ||
	               json_get_str(body, "rayId", pow_ray_id, sizeof(pow_ray_id)) == 0);
	int has_nonce = (json_get_str(body, "pow_nonce", pow_nonce, sizeof(pow_nonce)) == 0 ||
	                 json_get_str(body, "nonce", pow_nonce, sizeof(pow_nonce)) == 0);
	int64_t pow_counter = 0;
	int has_counter = (json_get_i64(body, "pow_counter", &pow_counter) == 0 ||
	                   json_get_i64(body, "counter", &pow_counter) == 0);
	int64_t pow_bits = 0;
	(void)(json_get_i64(body, "pow_bits", &pow_bits) == 0 || json_get_i64(body, "powBits", &pow_bits) == 0);

	if (st->require_pow || has_ray || has_nonce || has_counter) {
		facts.check_pow = 1;
		facts.pow_ray_id = has_ray ? pow_ray_id : "";
		facts.pow_nonce = has_nonce ? pow_nonce : "";
		facts.pow_counter = pow_counter >= 0 ? (uint64_t)pow_counter : 0u;
		facts.pow_bits = pow_bits > 0 ? (uint32_t)pow_bits : 0u;
	}

	hw_captcha_verify_result vres;
	memset(&vres, 0, sizeof(vres));
	int found = 0;
	int verified_ok = 0;
	int64_t now_ms = app_now_ms(st);

	pthread_mutex_lock(&st->mu);
	captcha_pending_slot *slot = pending_find_locked(st, id_hex);
	if (slot) {
		found = 1;
		if (now_ms > slot->issued_ms) {
			facts.elapsed_ms = (uint64_t)(now_ms - slot->issued_ms);
		}
		if (hw_captcha_verify(&slot->ch, &ans, &facts, &vres) == 0 && vres.accepted) {
			verified_ok = 1;
			st->verified_ok_total++;
		} else {
			st->verified_fail_total++;
		}
	} else {
		st->verified_fail_total++;
	}
	pthread_mutex_unlock(&st->mu);

	if (!found) {
		uint8_t id_bytes[HW_CAPTCHA_ID_LEN];
		int replayed = (hex_decode_exact(id_hex, id_bytes, HW_CAPTCHA_ID_LEN) == 0 &&
		                hw_captcha_is_replayed(st->store, id_bytes));
		const char *r_str = replayed ? "replay" : "not_found";
		const char *r_code = replayed ? "REPLAY" : "NOT_FOUND";
		char out[256];
		snprintf(out, sizeof(out),
		         "{\"ok\":%s,\"accepted\":false,\"verdict\":\"reject\",\"reason\":\"%s\",\"reasonCode\":\"%s\","
		         "\"bot_score\":%d}\n",
		         is_mcp ? "true" : "false", r_str, r_code, fp_res.score);
		hw_app_http_resp_set_json(resp, is_mcp ? 200 : 403, out);
		return 1;
	}

	if (!verified_ok) {
		char out[384];
		snprintf(out, sizeof(out),
		         "{\"ok\":%s,\"accepted\":false,\"verdict\":\"reject\",\"reason\":\"%s\",\"reasonCode\":\"%s\","
		         "\"bot_score\":%d,\"attempts_used\":%u,\"attempts_remaining\":%u,\"next_difficulty\":%u}\n",
		         is_mcp ? "true" : "false", hw_captcha_reason_str(vres.reason), reason_code_upper(vres.reason),
		         fp_res.score, vres.attempts_used, vres.attempts_remaining, vres.next_difficulty);
		hw_app_http_resp_set_json(resp, is_mcp ? 200 : 403, out);
		return 1;
	}

	// Issue clearance token bound to server-computed fp_hash.
	int64_t cl_exp = app_now_sec(st) + st->clearance_ttl_s;
	char cl_token[256];
	if (format_clearance_token(st, id_hex, cl_exp, fp.combined_hash, cl_token, sizeof(cl_token)) != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"clearance_sign_failed\"}\n");
		return 1;
	}

	char out[768];
	snprintf(out, sizeof(out),
	         "{\"ok\":true,\"accepted\":true,\"verdict\":\"accept\",\"reason\":\"ok\",\"reasonCode\":\"OK\","
	         "\"id\":\"%s\",\"fp_hash\":\"%s\",\"bot_score\":%d,"
	         "\"clearance_token\":\"%s\",\"clearance_expires_at\":%lld,"
	         "\"attempts_used\":%u,\"attempts_remaining\":%u,\"next_difficulty\":%u}\n",
	         id_hex, fp.combined_hash, fp_res.score, cl_token, (long long)cl_exp, vres.attempts_used,
	         vres.attempts_remaining, vres.next_difficulty);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_stats(captcha_app_state *st, hw_app_http_resp *resp, int include_audit) {
	add_private_headers(resp);

	hw_captcha_conveyor_stats_t cs;
	hw_captcha_conveyor_stats(st->conveyor, &cs);

	size_t pending_active = 0;
	uint64_t tpc[HW_CAPTCHA_CLASS_COUNT];
	uint64_t issued = 0, v_ok = 0, v_fail = 0, img_ok = 0, img_rej = 0, empty_cnt = 0;
	int64_t now = app_now_sec(st);

	pthread_mutex_lock(&st->mu);
	for (size_t i = 0; i < HW_CAPTCHA_APP_PENDING_CAP; i++) {
		if (st->pending[i].used && !st->pending[i].ch.consumed && st->pending[i].ch.expires_at >= now) {
			pending_active++;
		}
	}
	memcpy(tpc, st->tiles_per_class, sizeof(tpc));
	issued = st->issued_total;
	v_ok = st->verified_ok_total;
	v_fail = st->verified_fail_total;
	img_ok = st->images_served_total;
	img_rej = st->images_rejected_total;
	empty_cnt = st->conveyor_empty_total;
	pthread_mutex_unlock(&st->mu);

	const char *mode_str = hw_captcha_mode_name(cs.mode);
	char out[2048];
	int pos = snprintf(out, sizeof(out),
	                   "{\"ok\":true,"
	                   "\"pool_depth\":%zu,\"pool_capacity\":%zu,\"low_watermark\":%zu,\"high_watermark\":%zu,"
	                   "\"ram_bytes\":%zu,\"max_ram_bytes\":%zu,\"worker_threads\":%d,"
	                   "\"generated_total\":%llu,\"served_total\":%llu,\"dropped_total\":%llu,\"expired_total\":%llu,"
	                   "\"current_rate\":%.2f,\"measured_rate\":%.2f,\"serve_rate\":%.2f,"
	                   "\"mode\":\"%s\",\"sleeping\":%s,\"deterministic\":%s,"
	                   "\"poolDepth\":%zu,\"generatedTotal\":%llu,\"servedTotal\":%llu,\"droppedTotal\":%llu,"
	                   "\"rate\":%.2f,\"watermarks\":{\"low\":%zu,\"high\":%zu,\"target\":%zu},"
	                   "\"pending_challenges\":%zu,\"pendingChallenges\":%zu,"
	                   "\"issued_total\":%llu,\"verified_ok_total\":%llu,\"verified_fail_total\":%llu,"
	                   "\"images_served_total\":%llu,\"images_rejected_total\":%llu,\"conveyor_empty_total\":%llu",
	                   cs.pool_depth, cs.pool_capacity, cs.low_watermark, cs.high_watermark, cs.ram_bytes,
	                   cs.max_ram_bytes, cs.worker_threads, (unsigned long long)cs.generated_total,
	                   (unsigned long long)cs.served_total, (unsigned long long)cs.dropped_total,
	                   (unsigned long long)cs.expired_total, cs.current_rate, cs.measured_rate, cs.serve_rate, mode_str,
	                   cs.sleeping ? "true" : "false", cs.deterministic ? "true" : "false", cs.pool_depth,
	                   (unsigned long long)cs.generated_total, (unsigned long long)cs.served_total,
	                   (unsigned long long)cs.dropped_total, cs.current_rate, cs.low_watermark, cs.high_watermark,
	                   cs.pool_capacity, pending_active, pending_active, (unsigned long long)issued,
	                   (unsigned long long)v_ok, (unsigned long long)v_fail, (unsigned long long)img_ok,
	                   (unsigned long long)img_rej, (unsigned long long)empty_cnt);

	if (pos < 0 || (size_t)pos >= sizeof(out) - 64) {
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"stats_overflow\"}\n");
		return 1;
	}

	if (include_audit) {
		int an = snprintf(out + pos, sizeof(out) - (size_t)pos, ",\"tilesPerClass\":{");
		if (an > 0) pos += an;
		for (int c = 0; c < HW_CAPTCHA_CLASS_COUNT; c++) {
			an = snprintf(out + pos, sizeof(out) - (size_t)pos, "%s\"%s\":%llu", c ? "," : "",
			              hw_captcha_class_name((hw_captcha_class)c), (unsigned long long)tpc[c]);
			if (an > 0) pos += an;
		}
		an = snprintf(out + pos, sizeof(out) - (size_t)pos, "}");
		if (an > 0) pos += an;
	}

	snprintf(out + pos, sizeof(out) - (size_t)pos, "}\n");
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

static int handle_conveyor_mode(captcha_app_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	add_private_headers(resp);

	if (!req->body || req->body_len == 0 || req->body_len >= 1024u) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}\n");
		return 1;
	}

	char body[1024];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	int idle = -1;
	char mode[32];
	if (json_get_str(body, "mode", mode, sizeof(mode)) == 0) {
		if (strcmp(mode, "idle") == 0) {
			idle = 1;
		} else if (strcmp(mode, "active") == 0) {
			idle = 0;
		}
	} else {
		int idle_b = 0;
		if (json_get_bool(body, "idle", &idle_b) == 0) {
			idle = idle_b ? 1 : 0;
		}
	}

	if (idle < 0) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"mode_must_be_idle_or_active\"}\n");
		return 1;
	}

	hw_captcha_conveyor_set_idle(st->conveyor, idle);

	hw_captcha_conveyor_stats_t cs;
	hw_captcha_conveyor_stats(st->conveyor, &cs);

	char out[512];
	snprintf(out, sizeof(out),
	         "{\"ok\":true,\"requested_mode\":\"%s\",\"mode\":\"%s\",\"pool_depth\":%zu,"
	         "\"ram_bytes\":%zu,\"max_ram_bytes\":%zu,\"worker_threads\":%d}\n",
	         idle ? "idle" : "active", hw_captcha_mode_name(cs.mode), cs.pool_depth, cs.ram_bytes, cs.max_ram_bytes,
	         cs.worker_threads);
	hw_app_http_resp_set_json(resp, 200, out);
	return 1;
}

// Loopback-only MCP endpoint: POST /_captcha/tiles/generate
static int handle_mcp_generate_tiles(captcha_app_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	add_private_headers(resp);

	if (!req->body || req->body_len == 0 || req->body_len >= 2048u) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}\n");
		return 1;
	}
	char body[2048];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	int64_t count = 10;
	(void)json_get_i64(body, "count", &count);
	if (count < 1 || count > 1000) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"count_out_of_range\"}\n");
		return 1;
	}

	char seed_str[128] = "";
	int64_t seed_num = 0;
	uint64_t base_seed = 0;
	if (json_get_str(body, "seed", seed_str, sizeof(seed_str)) == 0 && seed_str[0]) {
		base_seed = hash_str_u64(seed_str);
	} else if (json_get_i64(body, "seed", &seed_num) == 0 && seed_num >= 0) {
		base_seed = sm64((uint64_t)seed_num);
	} else {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"seed_required\"}\n");
		return 1;
	}

	size_t cap = (size_t)count * 80u + 128u;
	char *out = malloc(cap);
	if (!out) {
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"oom\"}\n");
		return 1;
	}
	size_t pos = (size_t)snprintf(out, cap, "{\"ok\":true,\"tiles\":[");
	for (int64_t i = 0; i < count; i++) {
		hw_captcha_gen_tile_t gt;
		memset(&gt, 0, sizeof(gt));
		uint64_t tseed = sm64(base_seed ^ ((uint64_t)(i + 1) * 0x9e3779b97f4a7c15ULL));
		if (hw_captcha_gen_tile(st->gen, tseed, &gt) != 0) {
			free(out);
			hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"gen_failed\"}\n");
			return 1;
		}
		size_t bytes = (size_t)gt.width * (size_t)gt.height * 4u;
		int wn = snprintf(out + pos, cap - pos, "%s{\"class\":\"%s\",\"difficulty\":%u,\"bytes\":%zu}", i ? "," : "",
		                  hw_captcha_class_name(gt.label), (unsigned)gt.difficulty, bytes);
		if (gt.label < HW_CAPTCHA_CLASS_COUNT) {
			pthread_mutex_lock(&st->mu);
			st->tiles_per_class[gt.label]++;
			pthread_mutex_unlock(&st->mu);
		}
		hw_captcha_tile_free(&gt);
		if (wn <= 0 || pos + (size_t)wn >= cap - 16) break;
		pos += (size_t)wn;
	}
	snprintf(out + pos, cap - pos, "]}\n");
	hw_app_http_resp_set_json(resp, 200, out);
	free(out);
	return 1;
}

// Loopback-only MCP endpoint: POST /_captcha/sheet (human review contact sheet PNG)
static int handle_mcp_sheet(captcha_app_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	(void)st;
	add_private_headers(resp);

	if (!req->body || req->body_len == 0 || req->body_len >= 2048u) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_body\"}\n");
		return 1;
	}
	char body[2048];
	memcpy(body, req->body, req->body_len);
	body[req->body_len] = '\0';

	int human_review = 0;
	if (json_get_bool(body, "human_review", &human_review) != 0 || !human_review) {
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"error\":\"human_review_required\"}\n");
		return 1;
	}

	int64_t count = 9;
	int64_t columns = 3;
	(void)json_get_i64(body, "count", &count);
	(void)json_get_i64(body, "columns", &columns);
	if (count < 1 || count > 100 || columns < 1 || columns > 16) {
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid_sheet_dims\"}\n");
		return 1;
	}
	uint32_t cols = (uint32_t)columns;
	uint32_t rows = (uint32_t)((count + columns - 1) / columns);

	hw_captcha_gen_cfg gcfg = hw_captcha_gen_cfg_default();
	char seed_str[128] = "";
	int64_t seed_num = 0;
	if (json_get_str(body, "seed", seed_str, sizeof(seed_str)) == 0 && seed_str[0]) {
		gcfg.secret = hash_str_u64(seed_str);
	} else if (json_get_i64(body, "seed", &seed_num) == 0 && seed_num >= 0) {
		gcfg.secret = sm64((uint64_t)seed_num);
	}

	hw_captcha_gen *sgen = hw_captcha_gen_init(&gcfg);
	if (!sgen) {
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"oom\"}\n");
		return 1;
	}
	hw_captcha_atlas atlas;
	memset(&atlas, 0, sizeof(atlas));
	if (hw_captcha_gen_atlas(sgen, cols, rows, &atlas) != 0) {
		hw_captcha_gen_free(sgen);
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"atlas_failed\"}\n");
		return 1;
	}
	uint8_t *png = NULL;
	size_t png_len = 0;
	int rc = hw_captcha_gen_png(atlas.rgba, atlas.width, atlas.height, &png, &png_len);
	hw_captcha_atlas_free(&atlas);
	hw_captcha_gen_free(sgen);

	if (rc != 0) {
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"png_failed\"}\n");
		return 1;
	}

	resp->status = 200;
	memcpy(resp->content_type, "image/png", 10);
	if (hw_app_http_resp_set_body(resp, png, png_len) != 0) {
		free(png);
		hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"oom\"}\n");
		return 1;
	}
	free(png);
	return 1;
}

// ---- HTTP dispatcher --------------------------------------------------------------------------

static int captcha_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	captcha_app_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	const char *path = req->path;
	const char *method = req->method;

	// Public /captcha/* endpoints.
	if (strcmp(path, "/captcha/challenge") == 0) {
		if (strcmp(method, "POST") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
			return 1;
		}
		return handle_challenge(st, req, resp);
	}
	if (strncmp(path, CAPTCHA_APP_IMAGE_PREFIX, strlen(CAPTCHA_APP_IMAGE_PREFIX)) == 0) {
		if (strcmp(method, "GET") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
			return 1;
		}
		return handle_image(st, req, resp);
	}
	if (strcmp(path, "/captcha/verify") == 0) {
		if (strcmp(method, "POST") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
			return 1;
		}
		return handle_verify(st, req, resp, 0);
	}
	if (strcmp(path, "/captcha/stats") == 0) {
		if (strcmp(method, "GET") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
			return 1;
		}
		return handle_stats(st, resp, 0);
	}
	if (strcmp(path, "/captcha/conveyor/mode") == 0) {
		if (strcmp(method, "POST") != 0) {
			hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
			return 1;
		}
		return handle_conveyor_mode(st, req, resp);
	}

	// Loopback-only /_captcha/* MCP control endpoints.
	if (strncmp(path, CAPTCHA_APP_MCP_PREFIX, strlen(CAPTCHA_APP_MCP_PREFIX)) == 0) {
		if (!is_loopback_ip(req->client_ip)) {
			add_private_headers(resp);
			hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"error\":\"loopback_only\"}\n");
			return 1;
		}
		if (strcmp(path, "/_captcha/status") == 0) {
			if (strcmp(method, "GET") != 0) {
				hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
				return 1;
			}
			return handle_stats(st, resp, 0);
		}
		if (strcmp(path, "/_captcha/audit") == 0) {
			if (strcmp(method, "GET") != 0) {
				hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
				return 1;
			}
			return handle_stats(st, resp, 1);
		}
		if (strcmp(path, "/_captcha/challenge") == 0) {
			if (strcmp(method, "POST") != 0) {
				hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
				return 1;
			}
			return handle_challenge(st, req, resp);
		}
		if (strcmp(path, "/_captcha/verify") == 0) {
			if (strcmp(method, "POST") != 0) {
				hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
				return 1;
			}
			return handle_verify(st, req, resp, 1);
		}
		if (strcmp(path, "/_captcha/tiles/generate") == 0) {
			if (strcmp(method, "POST") != 0) {
				hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
				return 1;
			}
			return handle_mcp_generate_tiles(st, req, resp);
		}
		if (strcmp(path, "/_captcha/sheet") == 0) {
			if (strcmp(method, "POST") != 0) {
				hw_app_http_resp_set_json(resp, 405, "{\"ok\":false,\"error\":\"method_not_allowed\"}\n");
				return 1;
			}
			return handle_mcp_sheet(st, req, resp);
		}
	}

	return 0;
}

// ---- Config arg parser & module lifecycle -----------------------------------------------------

static void apply_arg_kv(captcha_app_state *st, hw_captcha_store_config *scfg, hw_captcha_conveyor_cfg *ccfg,
                         const char *arg) {
	if (!arg || !arg[0]) return;
	char buf[512];
	snprintf(buf, sizeof(buf), "%s", arg);

	char *saveptr = NULL;
	for (char *tok = strtok_r(buf, ";, ", &saveptr); tok; tok = strtok_r(NULL, ";, ", &saveptr)) {
		char *eq = strchr(tok, '=');
		if (!eq) continue;
		*eq = '\0';
		const char *k = tok;
		const char *v = eq + 1;

		if (strcmp(k, "capacity") == 0) {
			long n = strtol(v, NULL, 10);
			if (n >= 1 && n <= 4096) ccfg->capacity = (size_t)n;
		} else if (strcmp(k, "low_watermark") == 0) {
			long n = strtol(v, NULL, 10);
			if (n >= 0) ccfg->low_watermark = (size_t)n;
		} else if (strcmp(k, "high_watermark") == 0) {
			long n = strtol(v, NULL, 10);
			if (n >= 1) ccfg->high_watermark = (size_t)n;
		} else if (strcmp(k, "max_ram_mb") == 0) {
			long mb = strtol(v, NULL, 10);
			if (mb >= 1) {
				size_t bytes = (size_t)mb * 1024u * 1024u;
				if (bytes > HW_CAPTCHA_MAX_RAM_BYTES) bytes = HW_CAPTCHA_MAX_RAM_BYTES;
				ccfg->max_ram_bytes = bytes;
			}
		} else if (strcmp(k, "rate") == 0) {
			double r = strtod(v, NULL);
			if (r > 0.0) ccfg->rate_per_core = r;
		} else if (strcmp(k, "idle_rate") == 0) {
			double r = strtod(v, NULL);
			if (r > 0.0) ccfg->idle_rate = r;
		} else if (strcmp(k, "start_idle") == 0) {
			ccfg->start_idle = atoi(v) ? 1 : 0;
		} else if (strcmp(k, "ttl_s") == 0) {
			long long s = strtoll(v, NULL, 10);
			if (s > 0) scfg->default_ttl_s = (int64_t)s;
		} else if (strcmp(k, "min_solve_ms") == 0) {
			long ms = strtol(v, NULL, 10);
			if (ms >= 0) scfg->min_solve_ms = (uint32_t)ms;
		} else if (strcmp(k, "max_bot_score") == 0) {
			long s = strtol(v, NULL, 10);
			if (s >= 0 && s <= 100) {
				scfg->max_bot_score = (uint32_t)s;
				st->fp_profile.max_score = (int)s;
			}
		} else if (strcmp(k, "pow_bits") == 0) {
			long b = strtol(v, NULL, 10);
			if (b >= 1 && b <= 24) scfg->default_pow_bits = (uint32_t)b;
		} else if (strcmp(k, "require_pow") == 0) {
			st->require_pow = atoi(v) ? 1 : 0;
		} else if (strcmp(k, "allow_match_count") == 0) {
			st->allow_match_count = atoi(v) ? 1 : 0;
		} else if (strcmp(k, "clearance_ttl_s") == 0) {
			long long s = strtoll(v, NULL, 10);
			if (s > 0) st->clearance_ttl_s = (int64_t)s;
		} else if (strcmp(k, "seed") == 0) {
			ccfg->use_seed = 1;
			ccfg->seed = hash_str_u64(v);
		} else if (strcmp(k, "secret") == 0 && v[0]) {
			size_t slen = strlen(v);
			if (slen > sizeof(st->secret)) slen = sizeof(st->secret);
			memcpy(st->secret, v, slen);
			st->secret_len = slen;
		}
	}
}

static void *captcha_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	captcha_app_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}

	if (hw_sys_random(st->secret, CAPTCHA_APP_SECRET_LEN) != 0) {
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "csprng failed");
		return NULL;
	}
	st->secret_len = CAPTCHA_APP_SECRET_LEN;
	st->clearance_ttl_s = HW_CAPTCHA_APP_DEFAULT_CLEARANCE_TTL_S;
	hw_fp_profile_defaults(&st->fp_profile);

	if (host) {
		st->wall_sec = host->wall_sec;
		st->now_ms = host->now_ms;
		st->clock_ud = host->clock_ud;
	}

	hw_captcha_store_config scfg;
	hw_captcha_store_config_default(&scfg);
	scfg.min_solve_ms = 0; // enabled via min_solve_ms=<ms> arg if desired
	scfg.clock_sec = store_clock_bridge;
	scfg.clock_ud = st;

	hw_captcha_conveyor_cfg ccfg;
	hw_captcha_conveyor_cfg_default(&ccfg);
	ccfg.capacity = 256;
	ccfg.high_watermark = 192;
	ccfg.low_watermark = 64;
	ccfg.max_ram_bytes = HW_CAPTCHA_DEFAULT_MAX_RAM_BYTES;
	ccfg.cores = HW_CAPTCHA_MAX_THREADS;

	if (host && host->arg) {
		apply_arg_kv(st, &scfg, &ccfg, host->arg);
	}

	// Hard invariants: <= 128 MiB RAM cap and 1 thread/core limit.
	if (ccfg.max_ram_bytes > HW_CAPTCHA_MAX_RAM_BYTES) ccfg.max_ram_bytes = HW_CAPTCHA_MAX_RAM_BYTES;
	ccfg.cores = HW_CAPTCHA_MAX_THREADS;
	if (ccfg.high_watermark > ccfg.capacity) ccfg.high_watermark = ccfg.capacity;
	if (ccfg.low_watermark > ccfg.high_watermark) ccfg.low_watermark = ccfg.high_watermark / 2u;

	scfg.secret = st->secret;
	scfg.secret_len = st->secret_len;

	if (pthread_mutex_init(&st->mu, NULL) != 0) {
		hw_memzero(st->secret, sizeof(st->secret));
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "mutex init failed");
		return NULL;
	}

	hw_captcha_gen_cfg gcfg = hw_captcha_gen_cfg_default();
	uint64_t gsec = 0;
	if (hw_sys_random(&gsec, sizeof(gsec)) != 0) {
		pthread_mutex_destroy(&st->mu);
		hw_memzero(st->secret, sizeof(st->secret));
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "CSPRNG failed");
		return NULL;
	}
	gcfg.secret = gsec;
	st->gen = hw_captcha_gen_init(&gcfg);
	if (!st->gen) {
		pthread_mutex_destroy(&st->mu);
		hw_memzero(st->secret, sizeof(st->secret));
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "captcha_gen init failed");
		return NULL;
	}

	st->store = hw_captcha_store_create(&scfg);
	if (!st->store) {
		hw_captcha_gen_free(st->gen);
		pthread_mutex_destroy(&st->mu);
		hw_memzero(st->secret, sizeof(st->secret));
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "captcha_store init failed");
		return NULL;
	}

	ccfg.produce_fn = conveyor_produce_tile;
	ccfg.produce_ctx = st;
	st->conveyor = hw_captcha_conveyor_new(&ccfg);
	if (!st->conveyor) {
		hw_captcha_store_free(st->store);
		hw_captcha_gen_free(st->gen);
		pthread_mutex_destroy(&st->mu);
		hw_memzero(st->secret, sizeof(st->secret));
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "captcha_conveyor init failed");
		return NULL;
	}

	return st;
}

static void captcha_destroy(void *state) {
	captcha_app_state *st = state;
	if (!st) return;
	// Stop conveyor first so its worker cannot touch st->gen after we free it.
	if (st->conveyor) hw_captcha_conveyor_free(st->conveyor);
	if (st->store) hw_captcha_store_free(st->store);
	if (st->gen) hw_captcha_gen_free(st->gen);
	pthread_mutex_destroy(&st->mu);
	hw_memzero(st->pending, sizeof(st->pending));
	hw_memzero(st->secret, sizeof(st->secret));
	free(st);
}

static const hw_app_module K_CAPTCHA_APP_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "captcha_app",
    .default_mounts = {CAPTCHA_APP_PREFIX, CAPTCHA_APP_MCP_PREFIX},
    .default_mount_count = 2,
    .init = captcha_init,
    .on_http = captcha_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = captcha_destroy,
};

const hw_app_module *hw_app_captcha_v1(void) {
	return &K_CAPTCHA_APP_MODULE;
}
