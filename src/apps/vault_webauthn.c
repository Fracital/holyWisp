/*
 * apps/vault_webauthn.c - Pure-C11 WebAuthn FIDO2 passkey login and WebAuthn 2FA
 * for holyWisp's Bitwarden / Vaultwarden server.
 *
 * Implements RFC 8949 CBOR decoding, COSE_Key parsing (ES256 / EdDSA / RS256),
 * WebAuthn attestation and assertion verification via OpenSSL 3 EVP APIs,
 * single-use challenge management, and all Bitwarden passkey & WebAuthn 2FA endpoints.
 */
#include "holywisp/app.h"
#include "holywisp/buf.h"
#include "holywisp/sha256.h"

#include "vault_internal.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#ifdef HW_HAVE_OPENSSL
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#include <openssl/rsa.h>
#include <openssl/sha.h>
#endif

#define WA_CBOR_MAX_DEPTH     16
#define WA_CHALLENGE_TTL_SEC  300
#define WA_TIMEOUT_MS         60000
#define WA_MAX_PASSKEYS       5
#define WA_MAX_2FA_SLOTS      5
#define WA_MAX_B64_DECODE_LEN (64U * 1024U)
#define WA_PUB_HEX_CAP        2560

// ---- Generic utilities ------------------------------------------------------------------------

static void wa_set_err(char *err, size_t err_cap, const char *msg) {
	if (err && err_cap > 0) snprintf(err, err_cap, "%s", msg ? msg : "WebAuthn error");
}

static int wa_buf_puts(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static const char *wa_col_str(vault_state *st, sqlite3_stmt *stmt, int col) {
	const unsigned char *p = st->sql.column_text(stmt, col);
	return p ? (const char *)p : "";
}

static const char *wa_col_str_or_null(vault_state *st, sqlite3_stmt *stmt, int col) {
	if (st->sql.column_type(stmt, col) == HW_SQLITE_NULL) return NULL;
	const unsigned char *p = st->sql.column_text(stmt, col);
	return p ? (const char *)p : NULL;
}

static int64_t wa_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
		return (int64_t)time(NULL) * 1000;
	}
	return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static int wa_ct_streq(const char *a, const char *b) {
	if (!a || !b) return 0;
	size_t la = strlen(a);
	size_t lb = strlen(b);
	if (la != lb) return 0;
	return vault_ct_equal((const uint8_t *)a, (const uint8_t *)b, la);
}

static char *wa_strdup(const char *s) {
	if (!s) return NULL;
	size_t n = strlen(s);
	char *p = malloc(n + 1U);
	if (!p) return NULL;
	memcpy(p, s, n + 1U);
	return p;
}

// Normalizes base64 or base64url (+ -> -, / -> _, strips trailing = and whitespace) and decodes.
static int wa_b64_decode(const char *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!in || !out) return -1;
	if (in_len > (WA_MAX_B64_DECODE_LEN / 3U) * 4U + 16U) return -1;

	int has_ws = 0;
	for (size_t i = 0; i < in_len; i++) {
		char c = in[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
			has_ws = 1;
			break;
		}
	}
	if (!has_ws) {
		return vault_b64url_decode(in, in_len, out, out_cap, out_len);
	}

	char *norm = malloc(in_len + 1);
	if (!norm) return -1;
	size_t n = 0;
	for (size_t i = 0; i < in_len; i++) {
		char c = in[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
		norm[n++] = c;
	}
	norm[n] = '\0';

	int rc = vault_b64url_decode(norm, n, out, out_cap, out_len);
	free(norm);
	return rc;
}

static int wa_b64_decode_alloc(const char *in, size_t in_len, uint8_t **out_ptr, size_t *out_len) {
	if (!in || !out_ptr || !out_len) return -1;
	*out_ptr = NULL;
	*out_len = 0;
	if (in_len == 0) return -1;
	size_t cap = (in_len / 4U) * 3U + 4U;
	if (cap > WA_MAX_B64_DECODE_LEN) return -1;
	uint8_t *buf = malloc(cap + 1);
	if (!buf) return -1;
	size_t dlen = 0;
	if (wa_b64_decode(in, in_len, buf, cap, &dlen) != 0) {
		free(buf);
		return -1;
	}
	buf[dlen] = '\0';
	*out_ptr = buf;
	*out_len = dlen;
	return 0;
}

static int wa_normalize_cred_id(const char *raw_id, char *out, size_t out_cap) {
	if (!raw_id || !raw_id[0] || !out || out_cap == 0) return -1;
	uint8_t bin[1024];
	size_t bin_len = 0;
	if (wa_b64_decode(raw_id, strlen(raw_id), bin, sizeof(bin), &bin_len) != 0 || bin_len == 0) {
		return -1;
	}
	if (vault_b64url_encode(bin, bin_len, out, out_cap) == 0) return -1;
	return 0;
}

static int wa_hex_encode(const uint8_t *in, size_t len, char *out, size_t out_cap) {
	static const char hex[] = "0123456789abcdef";
	if (!in || !out || out_cap < len * 2U + 1U) return -1;
	for (size_t i = 0; i < len; i++) {
		out[i * 2U] = hex[(in[i] >> 4) & 0x0fu];
		out[i * 2U + 1U] = hex[in[i] & 0x0fu];
	}
	out[len * 2U] = '\0';
	return 0;
}

#ifdef HW_HAVE_OPENSSL
static const int8_t WA_HEX_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
    -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static int wa_hex_decode(const char *hex, size_t hex_len, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!hex || !out || (hex_len % 2U) != 0) return -1;
	size_t n = hex_len / 2U;
	if (n > out_cap) return -1;
	for (size_t i = 0; i < n; i++) {
		int hi = WA_HEX_VAL[(unsigned char)hex[i * 2U]];
		int lo = WA_HEX_VAL[(unsigned char)hex[i * 2U + 1U]];
		if ((hi | lo) < 0) return -1;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	if (out_len) *out_len = n;
	return 0;
}
#endif

// ---- Origin & RP ID helpers -------------------------------------------------------------------

static void wa_strip_trailing_slash(char *s) {
	size_t len = strlen(s);
	while (len > 0 && s[len - 1] == '/') {
		s[--len] = '\0';
	}
}

static void wa_origin_to_rp_id(const char *origin, char rp_id[256]) {
	const char *p = origin ? origin : "";
	if (*p == 'h' || *p == 'H') {
		if (strncasecmp(p, "https://", 8) == 0) {
			p += 8;
		} else if (strncasecmp(p, "http://", 7) == 0) {
			p += 7;
		}
	}
	size_t len = 0;
	if (*p == '[') {
		// IPv6 literal [::1]:port -> strip brackets and port.
		p++;
		while (p[len] && p[len] != ']' && p[len] != '/' && len < 255) len++;
	} else {
		while (p[len] && p[len] != ':' && p[len] != '/' && len < 255) len++;
	}
	for (size_t i = 0; i < len; i++) {
		rp_id[i] = (char)tolower((unsigned char)p[i]);
	}
	rp_id[len] = '\0';
	if (rp_id[0] == '\0') {
		static const char dflt[] = "localhost";
		memcpy(rp_id, dflt, sizeof(dflt));
	}
}

static void wa_get_origin_and_rp_id(const vault_state *st, const hw_app_http_req *req, char req_origin[256],
                                    char rp_id[256]) {
	vault_req_origin(st, req, req_origin);
	wa_strip_trailing_slash(req_origin);
	wa_origin_to_rp_id(req_origin, rp_id);
}

static int wa_origin_allowed(const vault_state *st, const char *req_origin, const char *client_origin) {
	static const char *const bw_exts[] = {
	    "chrome-extension://nngceckbapebfimnlniiiahkandclblb",
	    "chrome-extension://hccnnhgbibccigepcmlgppchkpfdophk",
	    "chrome-extension://jbkfoedolllekgbhcbcoahefnbanhhlh",
	    "chrome-extension://ccnckbpmaceehanjmeomladnmlffdjgn",
	};
	// Normalized base64url (no '=', '+' -> '-', '/' -> '_') Android APK key hashes:
	// - Play & GitHub SHA-256 (Android Credential Manager / WebAuthn Level 3)
	// - F-Droid SHA-256 (Android Credential Manager / WebAuthn Level 3)
	// - Legacy Play & GitHub SHA-1 (FIDO U2F)
	// - Legacy F-Droid SHA-1 (FIDO U2F)
	static const char *const bw_android_hashes[] = {
	    "android:apk-key-hash:JOBsBMIIBI8Z8cmTtN2kQw6osG24N16g43uDRpa5rDo",
	    "android:apk-key-hash:3m7JFDFVeZUpe_PmW8gDSbxgOgRwgWBhjIa8mZQXHJA",
	    "android:apk-key-hash:dUGFzUzf3lmHSLBDBIv-WaFyZMI",
	    "android:apk-key-hash:bocBdl788-U6W6E2xRR_Q7keKMI",
	};
	if (!client_origin || !client_origin[0]) return 0;

	char norm_client[256];
	vault_normalize_origin_token(client_origin, strlen(client_origin), norm_client, sizeof(norm_client));
	if (!norm_client[0]) return 0;

	int is_apk_hash = (strncmp(norm_client, "android:apk-key-hash:", 21) == 0);
	if (is_apk_hash) {
		for (size_t i = 0; i < sizeof(bw_android_hashes) / sizeof(bw_android_hashes[0]); i++) {
			if (strcmp(norm_client, bw_android_hashes[i]) == 0) return 1;
		}
	} else {
		if (strcasecmp(norm_client, "ios:bundle-id:com.8bit.bitwarden") == 0) return 1;

		if (req_origin && req_origin[0]) {
			char norm_req[256];
			vault_normalize_origin_token(req_origin, strlen(req_origin), norm_req, sizeof(norm_req));
			if (norm_req[0] && strcasecmp(norm_client, norm_req) == 0) return 1;
		}

		if (st && st->domain_origin[0]) {
			char norm_dom[256];
			vault_normalize_origin_token(st->domain_origin, strlen(st->domain_origin), norm_dom, sizeof(norm_dom));
			if (norm_dom[0] && strcasecmp(norm_client, norm_dom) == 0) return 1;
		}

		if (vault_origin_in_cors_list(st, norm_client)) return 1;

		for (size_t i = 0; i < sizeof(bw_exts) / sizeof(bw_exts[0]); i++) {
			if (strcasecmp(norm_client, bw_exts[i]) == 0) return 1;
		}
	}

	if (st && st->extra_origins[0]) {
		const char *p = st->extra_origins;
		while (*p) {
			const char *comma = strchr(p, ',');
			size_t len = comma ? (size_t)(comma - p) : strlen(p);
			char norm_extra[256];
			vault_normalize_origin_token(p, len, norm_extra, sizeof(norm_extra));
			if (norm_extra[0]) {
				if (is_apk_hash) {
					if (strcmp(norm_client, norm_extra) == 0) return 1;
				} else {
					if (strcasecmp(norm_client, norm_extra) == 0) return 1;
				}
			}
			if (!comma) break;
			p = comma + 1;
		}
	}
	return 0;
}

// ---- Challenge store --------------------------------------------------------------------------

static int wa_challenge_create(vault_state *st, int scope, const char *user_uuid, int64_t ttl_sec, char tok_out[64],
                               char chal_out[64]) {
	if (!st || ttl_sec <= 0) return -1;

	uint8_t chal_raw[32];
	uint8_t tok_raw[24];
	if (vault_random_bytes(chal_raw, sizeof(chal_raw)) != 0 || vault_random_bytes(tok_raw, sizeof(tok_raw)) != 0) {
		return -1;
	}

	char chal_b64[64];
	char tok_b64[64];
	if (vault_b64url_encode(chal_raw, sizeof(chal_raw), chal_b64, sizeof(chal_b64)) == 0 ||
	    vault_b64url_encode(tok_raw, sizeof(tok_raw), tok_b64, sizeof(tok_b64)) == 0) {
		return -1;
	}

	int64_t now_ms = wa_now_ms();
	int64_t now_sec = now_ms / 1000;

	pthread_mutex_lock(&st->wa_mu);
	size_t slot = VAULT_MAX_WA_CHALLENGES;
	size_t oldest_same = VAULT_MAX_WA_CHALLENGES;
	int64_t oldest_same_ms = INT64_MAX;
	size_t oldest_auth = VAULT_MAX_WA_CHALLENGES;
	int64_t oldest_auth_ms = INT64_MAX;
	size_t auth_count = 0;

	for (size_t i = 0; i < VAULT_MAX_WA_CHALLENGES; i++) {
		vault_wa_challenge *c = &st->wa_challenges[i];
		if (!c->active || c->used || c->exp_sec <= now_sec) {
			if (slot == VAULT_MAX_WA_CHALLENGES) slot = i;
			continue;
		}
		if (c->scope == VAULT_WA_SCOPE_AUTH) {
			auth_count++;
			if (c->issued_ms < oldest_auth_ms) {
				oldest_auth_ms = c->issued_ms;
				oldest_auth = i;
			}
		}
		if (c->scope == scope && c->issued_ms < oldest_same_ms) {
			oldest_same_ms = c->issued_ms;
			oldest_same = i;
		}
	}
	// Cap unauthenticated login challenges at half the table so GET floods never evict or starve authenticated flows.
	if (scope == VAULT_WA_SCOPE_AUTH && auth_count >= VAULT_MAX_WA_CHALLENGES / 2U &&
	    oldest_auth != VAULT_MAX_WA_CHALLENGES) {
		slot = oldest_auth;
	}
	if (slot == VAULT_MAX_WA_CHALLENGES) {
		if (oldest_same != VAULT_MAX_WA_CHALLENGES) {
			slot = oldest_same;
		} else if (scope != VAULT_WA_SCOPE_AUTH && oldest_auth != VAULT_MAX_WA_CHALLENGES) {
			slot = oldest_auth;
		} else {
			pthread_mutex_unlock(&st->wa_mu);
			return -1;
		}
	}

	vault_wa_challenge *dst = &st->wa_challenges[slot];
	memset(dst, 0, sizeof(*dst));
	dst->active = 1;
	dst->used = 0;
	dst->scope = scope;
	snprintf(dst->token, sizeof(dst->token), "%s", tok_b64);
	snprintf(dst->challenge_b64url, sizeof(dst->challenge_b64url), "%s", chal_b64);
	if (user_uuid && user_uuid[0]) {
		snprintf(dst->user_uuid, sizeof(dst->user_uuid), "%s", user_uuid);
	}
	dst->issued_ms = now_ms;
	dst->exp_sec = now_sec + ttl_sec;
	pthread_mutex_unlock(&st->wa_mu);

	if (tok_out) snprintf(tok_out, 64, "%s", tok_b64);
	if (chal_out) snprintf(chal_out, 64, "%s", chal_b64);
	return 0;
}

static int wa_challenge_consume(vault_state *st, const char *token, int expected_scope, const char *expected_user_uuid,
                                char chal_out[64], int64_t *issued_ms_out) {
	if (!st || !token || !token[0]) return -1;
	int64_t now_sec = wa_now_ms() / 1000;
	int found = -1;

	pthread_mutex_lock(&st->wa_mu);
	for (size_t i = 0; i < VAULT_MAX_WA_CHALLENGES; i++) {
		vault_wa_challenge *c = &st->wa_challenges[i];
		if (!c->active || c->used || c->scope != expected_scope || c->exp_sec <= now_sec) continue;
		if (!wa_ct_streq(c->token, token)) continue;
		if (expected_user_uuid && expected_user_uuid[0] && strcmp(c->user_uuid, expected_user_uuid) != 0) continue;
		c->used = 1;
		if (chal_out) snprintf(chal_out, 64, "%s", c->challenge_b64url);
		if (issued_ms_out) *issued_ms_out = c->issued_ms;
		found = 0;
		break;
	}
	pthread_mutex_unlock(&st->wa_mu);
	return found;
}

static int wa_challenge_consume_by_challenge(vault_state *st, const char *challenge_b64url, int expected_scope,
                                             const char *expected_user_uuid) {
	if (!st || !challenge_b64url || !challenge_b64url[0]) return -1;
	int64_t now_sec = wa_now_ms() / 1000;
	int found = -1;

	pthread_mutex_lock(&st->wa_mu);
	for (size_t i = 0; i < VAULT_MAX_WA_CHALLENGES; i++) {
		vault_wa_challenge *c = &st->wa_challenges[i];
		if (!c->active || c->used || c->scope != expected_scope || c->exp_sec <= now_sec) continue;
		if (!wa_ct_streq(c->challenge_b64url, challenge_b64url)) continue;
		if (expected_user_uuid && expected_user_uuid[0] && strcmp(c->user_uuid, expected_user_uuid) != 0) continue;
		c->used = 1;
		found = 0;
		break;
	}
	pthread_mutex_unlock(&st->wa_mu);
	return found;
}

// ---- Bounds-checked RFC 8949 CBOR decoder -----------------------------------------------------

typedef struct cbor_reader {
	const uint8_t *data;
	size_t len;
	size_t pos;
} cbor_reader;

static int cbor_read_head(cbor_reader *r, uint8_t *major_out, uint64_t *val_out, int *indef_out) {
	if (r->pos >= r->len) return -1;
	uint8_t ib = r->data[r->pos++];
	uint8_t major = (uint8_t)(ib >> 5);
	uint8_t ai = (uint8_t)(ib & 0x1fu);
	*major_out = major;
	*indef_out = 0;

	if (ai < 24U) {
		*val_out = ai;
		return 0;
	}
	if (ai == 24U) {
		if (r->len - r->pos < 1U) return -1;
		*val_out = r->data[r->pos++];
		return 0;
	}
	if (ai == 25U) {
		if (r->len - r->pos < 2U) return -1;
		*val_out = ((uint64_t)r->data[r->pos] << 8) | (uint64_t)r->data[r->pos + 1];
		r->pos += 2U;
		return 0;
	}
	if (ai == 26U) {
		if (r->len - r->pos < 4U) return -1;
		*val_out = ((uint64_t)r->data[r->pos] << 24) | ((uint64_t)r->data[r->pos + 1] << 16) |
		           ((uint64_t)r->data[r->pos + 2] << 8) | (uint64_t)r->data[r->pos + 3];
		r->pos += 4U;
		return 0;
	}
	if (ai == 27U) {
		if (r->len - r->pos < 8U) return -1;
		uint64_t v = 0;
		for (size_t i = 0; i < 8U; i++) {
			v = (v << 8) | (uint64_t)r->data[r->pos + i];
		}
		r->pos += 8U;
		*val_out = v;
		return 0;
	}
	if (ai == 31U) {
		if (major == 2U || major == 3U || major == 4U || major == 5U) {
			*val_out = 0;
			*indef_out = 1;
			return 0;
		}
		return -1;
	}
	return -1;
}

static int cbor_skip(cbor_reader *r, int depth) {
	if (depth >= WA_CBOR_MAX_DEPTH) return -1;
	uint8_t major = 0;
	uint64_t val = 0;
	int indef = 0;
	if (cbor_read_head(r, &major, &val, &indef) != 0) return -1;

	switch (major) {
	case 0:
	case 1:
	case 7:
		return 0;
	case 2:
	case 3:
		if (!indef) {
			if (val > (uint64_t)(r->len - r->pos)) return -1;
			r->pos += (size_t)val;
			return 0;
		}
		while (r->pos < r->len) {
			if (r->data[r->pos] == 0xffu) {
				r->pos++;
				return 0;
			}
			uint8_t cm = 0;
			uint64_t cv = 0;
			int ci = 0;
			if (cbor_read_head(r, &cm, &cv, &ci) != 0 || cm != major || ci) return -1;
			if (cv > (uint64_t)(r->len - r->pos)) return -1;
			r->pos += (size_t)cv;
		}
		return -1;
	case 4:
		if (!indef) {
			for (uint64_t i = 0; i < val; i++) {
				if (cbor_skip(r, depth + 1) != 0) return -1;
			}
			return 0;
		}
		while (r->pos < r->len) {
			if (r->data[r->pos] == 0xffu) {
				r->pos++;
				return 0;
			}
			if (cbor_skip(r, depth + 1) != 0) return -1;
		}
		return -1;
	case 5:
		if (!indef) {
			for (uint64_t i = 0; i < val; i++) {
				if (cbor_skip(r, depth + 1) != 0 || cbor_skip(r, depth + 1) != 0) return -1;
			}
			return 0;
		}
		while (r->pos < r->len) {
			if (r->data[r->pos] == 0xffu) {
				r->pos++;
				return 0;
			}
			if (cbor_skip(r, depth + 1) != 0 || cbor_skip(r, depth + 1) != 0) return -1;
		}
		return -1;
	case 6:
		return cbor_skip(r, depth + 1);
	default:
		return -1;
	}
}

static int cbor_read_int(cbor_reader *r, int64_t *out) {
	uint8_t major = 0;
	uint64_t val = 0;
	int indef = 0;
	if (cbor_read_head(r, &major, &val, &indef) != 0 || indef) return -1;
	if (major == 0U) {
		if (val > (uint64_t)INT64_MAX) return -1;
		*out = (int64_t)val;
		return 0;
	}
	if (major == 1U) {
		if (val > (uint64_t)INT64_MAX) return -1;
		*out = -1 - (int64_t)val;
		return 0;
	}
	return -1;
}

static int cbor_read_bstr(cbor_reader *r, const uint8_t **ptr_out, size_t *len_out) {
	uint8_t major = 0;
	uint64_t val = 0;
	int indef = 0;
	if (cbor_read_head(r, &major, &val, &indef) != 0 || major != 2U || indef) return -1;
	if (val > (uint64_t)(r->len - r->pos)) return -1;
	*ptr_out = r->data + r->pos;
	*len_out = (size_t)val;
	r->pos += (size_t)val;
	return 0;
}

static int wa_parse_attestation_object(const uint8_t *att_obj, size_t att_len, const uint8_t **auth_data_out,
                                       size_t *auth_data_len_out) {
	cbor_reader r = {att_obj, att_len, 0};
	uint8_t major = 0;
	uint64_t pairs = 0;
	int indef = 0;
	if (cbor_read_head(&r, &major, &pairs, &indef) != 0 || major != 5U) return -1;

	*auth_data_out = NULL;
	*auth_data_len_out = 0;

	uint64_t idx = 0;
	while (indef ? (r.pos < r.len && r.data[r.pos] != 0xffu) : (idx < pairs)) {
		uint8_t km = 0;
		uint64_t kv = 0;
		int ki = 0;
		size_t key_start = r.pos;
		if (cbor_read_head(&r, &km, &kv, &ki) != 0) return -1;
		if (km == 3U && !ki && kv <= (uint64_t)(r.len - r.pos)) {
			const char *kstr = (const char *)(r.data + r.pos);
			size_t klen = (size_t)kv;
			r.pos += klen;
			if (klen == 8U && memcmp(kstr, "authData", 8U) == 0) {
				if (cbor_read_bstr(&r, auth_data_out, auth_data_len_out) != 0) return -1;
			} else {
				if (cbor_skip(&r, 1) != 0) return -1;
			}
		} else {
			r.pos = key_start;
			if (cbor_skip(&r, 1) != 0 || cbor_skip(&r, 1) != 0) return -1;
		}
		idx++;
	}
	if (indef) {
		if (r.pos >= r.len || r.data[r.pos] != 0xffu) return -1;
		r.pos++;
	}
	return (*auth_data_out != NULL && *auth_data_len_out >= 37U) ? 0 : -1;
}

static int wa_copy_p256_coord(const uint8_t *src, size_t len, uint8_t dst[32]) {
	if (!src || len == 0 || len > 33U) return -1;
	if (len == 33U) {
		if (src[0] != 0x00u) return -1;
		memcpy(dst, src + 1, 32U);
		return 0;
	}
	memset(dst, 0, 32U);
	memcpy(dst + (32U - len), src, len);
	return 0;
}

static int wa_parse_cose_key(const uint8_t *cbor, size_t cbor_len, int *alg_out, char *pub_hex_out,
                             size_t pub_hex_cap) {
	cbor_reader r = {cbor, cbor_len, 0};
	uint8_t major = 0;
	uint64_t pairs = 0;
	int indef = 0;
	if (cbor_read_head(&r, &major, &pairs, &indef) != 0 || major != 5U) return -1;

	int has_kty = 0, has_alg = 0, has_crv = 0;
	int64_t kty = 0, alg = 0, crv = 0;
	const uint8_t *p_n = NULL, *p_x_or_e = NULL, *p_y = NULL;
	size_t n_len = 0, x_or_e_len = 0, y_len = 0;

	uint64_t idx = 0;
	while (indef ? (r.pos < r.len && r.data[r.pos] != 0xffu) : (idx < pairs)) {
		size_t kstart = r.pos;
		int64_t key = 0;
		if (cbor_read_int(&r, &key) != 0) {
			r.pos = kstart;
			if (cbor_skip(&r, 1) != 0 || cbor_skip(&r, 1) != 0) return -1;
			idx++;
			continue;
		}
		if (key == 1) {
			if (cbor_read_int(&r, &kty) != 0) return -1;
			has_kty = 1;
		} else if (key == 3) {
			if (cbor_read_int(&r, &alg) != 0) return -1;
			has_alg = 1;
		} else if (key == -1) {
			if (r.pos >= r.len) return -1;
			uint8_t vm = (uint8_t)(r.data[r.pos] >> 5);
			if (vm == 0U || vm == 1U) {
				if (cbor_read_int(&r, &crv) != 0) return -1;
				has_crv = 1;
			} else if (vm == 2U) {
				if (cbor_read_bstr(&r, &p_n, &n_len) != 0) return -1;
			} else {
				if (cbor_skip(&r, 1) != 0) return -1;
			}
		} else if (key == -2) {
			if (cbor_read_bstr(&r, &p_x_or_e, &x_or_e_len) != 0) return -1;
		} else if (key == -3) {
			if (cbor_read_bstr(&r, &p_y, &y_len) != 0) return -1;
		} else {
			if (cbor_skip(&r, 1) != 0) return -1;
		}
		idx++;
	}
	if (indef) {
		if (r.pos >= r.len || r.data[r.pos] != 0xffu) return -1;
		r.pos++;
	}

	if (!has_kty || !has_alg) return -1;

	// ES256: kty=2 (EC2), alg=-7, crv=1 (P-256), -2=X(32B), -3=Y(32B)
	if (kty == 2 && alg == -7 && has_crv && crv == 1) {
		uint8_t pub[65];
		pub[0] = 0x04u;
		if (wa_copy_p256_coord(p_x_or_e, x_or_e_len, pub + 1) != 0 || wa_copy_p256_coord(p_y, y_len, pub + 33) != 0) {
			return -1;
		}
		if (wa_hex_encode(pub, sizeof(pub), pub_hex_out, pub_hex_cap) != 0) return -1;
		*alg_out = -7;
		return 0;
	}

	// EdDSA (Ed25519): kty=1 (OKP), alg=-8, crv=6 (Ed25519), -2=pub(32B)
	if (kty == 1 && alg == -8 && has_crv && crv == 6) {
		if (!p_x_or_e || x_or_e_len != 32U) return -1;
		if (wa_hex_encode(p_x_or_e, 32U, pub_hex_out, pub_hex_cap) != 0) return -1;
		*alg_out = -8;
		return 0;
	}

	// RS256: kty=3 (RSA), alg=-257, -1=modulus N, -2=exponent E -> "<n_hex>:<e_hex>"
	if (kty == 3 && alg == -257) {
		if (!p_n || !p_x_or_e || n_len < 128U || n_len > 1024U || x_or_e_len < 1U || x_or_e_len > 16U) return -1;
		size_t need = n_len * 2U + 1U + x_or_e_len * 2U + 1U;
		if (need > pub_hex_cap) return -1;
		if (wa_hex_encode(p_n, n_len, pub_hex_out, pub_hex_cap) != 0) return -1;
		pub_hex_out[n_len * 2U] = ':';
		if (wa_hex_encode(p_x_or_e, x_or_e_len, pub_hex_out + n_len * 2U + 1U, pub_hex_cap - n_len * 2U - 1U) != 0) {
			return -1;
		}
		*alg_out = -257;
		return 0;
	}

	return -1;
}

// ---- OpenSSL 3 EVP signature verification -----------------------------------------------------

static int wa_verify_signature(int alg, const char *pub_hex, const uint8_t *auth_data, size_t auth_data_len,
                               const uint8_t client_hash[32], const uint8_t *sig, size_t sig_len) {
	if (!pub_hex || !auth_data || auth_data_len < 37U || !client_hash || !sig || sig_len == 0) return -1;
#ifdef HW_HAVE_OPENSSL
	uint8_t *msg = malloc(auth_data_len + 32U);
	if (!msg) return -1;
	memcpy(msg, auth_data, auth_data_len);
	memcpy(msg + auth_data_len, client_hash, 32U);

	EVP_PKEY *pkey = NULL;
	const EVP_MD *md = NULL;
	int ok = -1;

	if (alg == -7) {
		// ES256 (EC P-256)
		uint8_t pub[65];
		size_t pub_len = 0;
		if (wa_hex_decode(pub_hex, strlen(pub_hex), pub, sizeof(pub), &pub_len) == 0 && pub_len == 65U &&
		    pub[0] == 0x04u) {
			OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
			OSSL_PARAM *params = NULL;
			EVP_PKEY_CTX *pctx = NULL;
			if (bld && OSSL_PARAM_BLD_push_utf8_string(bld, OSSL_PKEY_PARAM_GROUP_NAME, "prime256v1", 0) == 1 &&
			    OSSL_PARAM_BLD_push_octet_string(bld, OSSL_PKEY_PARAM_PUB_KEY, pub, sizeof(pub)) == 1) {
				params = OSSL_PARAM_BLD_to_param(bld);
				pctx = EVP_PKEY_CTX_new_from_name(NULL, "EC", NULL);
				if (params && pctx && EVP_PKEY_fromdata_init(pctx) == 1) {
					if (EVP_PKEY_fromdata(pctx, &pkey, EVP_PKEY_PUBLIC_KEY, params) != 1) {
						pkey = NULL;
					}
				}
			}
			EVP_PKEY_CTX_free(pctx);
			OSSL_PARAM_free(params);
			OSSL_PARAM_BLD_free(bld);
			md = EVP_sha256();
		}
	} else if (alg == -8) {
		// EdDSA (Ed25519)
		uint8_t pub[32];
		size_t pub_len = 0;
		if (wa_hex_decode(pub_hex, strlen(pub_hex), pub, sizeof(pub), &pub_len) == 0 && pub_len == 32U) {
			pkey = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, pub, sizeof(pub));
			md = NULL;
		}
	} else if (alg == -257) {
		// RS256 (RSA PKCS#1 v1.5 + SHA-256)
		const char *colon = strchr(pub_hex, ':');
		if (colon && colon > pub_hex && colon[1] != '\0') {
			size_t n_hex_len = (size_t)(colon - pub_hex);
			size_t e_hex_len = strlen(colon + 1);
			uint8_t n_bin[1024];
			uint8_t e_bin[16];
			size_t n_len = 0, e_len = 0;
			if (wa_hex_decode(pub_hex, n_hex_len, n_bin, sizeof(n_bin), &n_len) == 0 &&
			    wa_hex_decode(colon + 1, e_hex_len, e_bin, sizeof(e_bin), &e_len) == 0 && n_len >= 128U &&
			    e_len >= 1U) {
				BIGNUM *bn_n = BN_bin2bn(n_bin, (int)n_len, NULL);
				BIGNUM *bn_e = BN_bin2bn(e_bin, (int)e_len, NULL);
				OSSL_PARAM_BLD *bld = OSSL_PARAM_BLD_new();
				OSSL_PARAM *params = NULL;
				EVP_PKEY_CTX *pctx = NULL;
				if (bn_n && bn_e && bld && OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_RSA_N, bn_n) == 1 &&
				    OSSL_PARAM_BLD_push_BN(bld, OSSL_PKEY_PARAM_RSA_E, bn_e) == 1) {
					params = OSSL_PARAM_BLD_to_param(bld);
					pctx = EVP_PKEY_CTX_new_from_name(NULL, "RSA", NULL);
					if (params && pctx && EVP_PKEY_fromdata_init(pctx) == 1) {
						if (EVP_PKEY_fromdata(pctx, &pkey, EVP_PKEY_PUBLIC_KEY, params) != 1) {
							pkey = NULL;
						}
					}
				}
				EVP_PKEY_CTX_free(pctx);
				OSSL_PARAM_free(params);
				OSSL_PARAM_BLD_free(bld);
				BN_free(bn_n);
				BN_free(bn_e);
				md = EVP_sha256();
			}
		}
	}

	if (pkey) {
		EVP_MD_CTX *mctx = EVP_MD_CTX_new();
		if (mctx) {
			if (EVP_DigestVerifyInit(mctx, NULL, md, NULL, pkey) == 1 &&
			    EVP_DigestVerify(mctx, sig, sig_len, msg, auth_data_len + 32U) == 1) {
				ok = 0;
			}
			EVP_MD_CTX_free(mctx);
		}
		EVP_PKEY_free(pkey);
	}

	free(msg);
	return ok;
#else
	(void)alg;
	return -1;
#endif
}

// ---- WebAuthn JSON & attestation/assertion verification ---------------------------------------

// Extracts deviceResponse JSON object whether sent as a raw JSON object or a JSON-encoded string.
static int wa_extract_device_response(const char *body, size_t body_len, char **out_json, size_t *out_len) {
	if (!body || body_len == 0 || !out_json || !out_len) return -1;
	*out_json = NULL;
	*out_len = 0;

	size_t raw_len = 0;
	char *raw = vault_json_get_raw(body, body_len, "deviceResponse", &raw_len);
	if (!raw) return -1;

	size_t off = 0;
	while (off < raw_len && isspace((unsigned char)raw[off])) off++;

	if (off < raw_len && raw[off] == '{') {
		*out_json = raw;
		*out_len = raw_len;
		return 0;
	}
	free(raw);

	char *unesc = NULL;
	size_t unesc_len = 0;
	if (vault_json_get_str_alloc(body, body_len, "deviceResponse", &unesc, &unesc_len) != 0 || !unesc) {
		return -1;
	}
	size_t uoff = 0;
	while (uoff < unesc_len && isspace((unsigned char)unesc[uoff])) uoff++;
	if (uoff >= unesc_len || unesc[uoff] != '{') {
		free(unesc);
		return -1;
	}
	*out_json = unesc;
	*out_len = unesc_len;
	return 0;
}

static int wa_verify_client_data(const vault_state *st, const char *req_origin, const uint8_t *cd_json, size_t cd_len,
                                 const char *expected_type, const char *expected_chal, char chal_out[64]) {
	char cd_type[64] = {0};
	char cd_chal[128] = {0};
	char cd_origin[256] = {0};

	if (vault_json_get_str((const char *)cd_json, cd_len, "type", cd_type, sizeof(cd_type)) != 0 ||
	    vault_json_get_str((const char *)cd_json, cd_len, "challenge", cd_chal, sizeof(cd_chal)) != 0 ||
	    vault_json_get_str((const char *)cd_json, cd_len, "origin", cd_origin, sizeof(cd_origin)) != 0) {
		return -1;
	}
	if (strcmp(cd_type, expected_type) != 0) return -1;
	int cross_origin = 0;
	if (vault_json_get_bool((const char *)cd_json, cd_len, "crossOrigin", &cross_origin) == 0 && cross_origin == 1) {
		return -1;
	}
	if (!wa_origin_allowed(st, req_origin, cd_origin)) return -1;
	size_t clen = strlen(cd_chal);
	while (clen > 0 && cd_chal[clen - 1] == '=') cd_chal[--clen] = '\0';
	for (size_t i = 0; i < clen; i++) {
		if (cd_chal[i] == '+') {
			cd_chal[i] = '-';
		} else if (cd_chal[i] == '/') {
			cd_chal[i] = '_';
		}
	}
	if (expected_chal && !wa_ct_streq(cd_chal, expected_chal)) return -1;
	if (chal_out) snprintf(chal_out, 64, "%.63s", cd_chal);
	return 0;
}

typedef struct wa_attestation_result {
	char cred_id_b64[1400];
	int alg;
	char pub_hex[WA_PUB_HEX_CAP];
	uint32_t sign_count;
} wa_attestation_result;

// Verifies a WebAuthn attestation deviceResponse. If expected_chal is NULL, consumes a challenge
// matching clientDataJSON.challenge under consume_scope / consume_user_uuid.
static int wa_verify_attestation(vault_state *st, const hw_app_http_req *req, const char *dev_resp, size_t dev_resp_len,
                                 const char *expected_chal, int consume_scope, const char *consume_user_uuid,
                                 int require_uv, wa_attestation_result *out, char *err_out, size_t err_cap) {
	memset(out, 0, sizeof(*out));

	size_t resp_obj_len = 0;
	char *resp_obj = vault_json_get_raw(dev_resp, dev_resp_len, "response", &resp_obj_len);
	if (!resp_obj) {
		wa_set_err(err_out, err_cap, "Missing attestation response object.");
		return -1;
	}

	char *cd_b64 = NULL, *att_b64 = NULL;
	size_t cd_b64_len = 0, att_b64_len = 0;
	int got_cd = vault_json_get_str_alloc(resp_obj, resp_obj_len, "clientDataJSON", &cd_b64, &cd_b64_len);
	int got_att = vault_json_get_str_alloc(resp_obj, resp_obj_len, "attestationObject", &att_b64, &att_b64_len);
	free(resp_obj);

	if (got_cd != 0 || got_att != 0 || !cd_b64 || !att_b64) {
		free(cd_b64);
		free(att_b64);
		wa_set_err(err_out, err_cap, "Missing clientDataJSON or attestationObject.");
		return -1;
	}

	uint8_t *cd_bin = NULL, *att_bin = NULL;
	size_t cd_len = 0, att_len = 0;
	int dec_ok = (wa_b64_decode_alloc(cd_b64, cd_b64_len, &cd_bin, &cd_len) == 0 &&
	              wa_b64_decode_alloc(att_b64, att_b64_len, &att_bin, &att_len) == 0);
	free(cd_b64);
	free(att_b64);
	if (!dec_ok) {
		free(cd_bin);
		free(att_bin);
		wa_set_err(err_out, err_cap, "Invalid base64 in attestation response.");
		return -1;
	}

	char req_origin[256], rp_id[256];
	wa_get_origin_and_rp_id(st, req, req_origin, rp_id);

	char cd_chal[64] = {0};
	if (wa_verify_client_data(st, req_origin, cd_bin, cd_len, "webauthn.create", expected_chal, cd_chal) != 0) {
		free(cd_bin);
		free(att_bin);
		wa_set_err(err_out, err_cap, "Invalid clientDataJSON.");
		return -1;
	}
	free(cd_bin);

	if (!expected_chal) {
		if (wa_challenge_consume_by_challenge(st, cd_chal, consume_scope, consume_user_uuid) != 0) {
			free(att_bin);
			wa_set_err(err_out, err_cap, "Invalid or expired WebAuthn challenge.");
			return -1;
		}
	}

	const uint8_t *ad = NULL;
	size_t ad_len = 0;
	if (wa_parse_attestation_object(att_bin, att_len, &ad, &ad_len) != 0) {
		free(att_bin);
		wa_set_err(err_out, err_cap, "Invalid attestationObject CBOR.");
		return -1;
	}

	// Verify rpIdHash[32], UP (0x01), AT (0x40).
	uint8_t expected_rp_hash[32];
	hw_sha256(rp_id, strlen(rp_id), expected_rp_hash);
	if (!vault_ct_equal(ad, expected_rp_hash, 32U)) {
		free(att_bin);
		wa_set_err(err_out, err_cap, "RP ID hash mismatch.");
		return -1;
	}
	uint8_t flags = ad[32];
	if ((flags & 0x01u) == 0 || (flags & 0x40u) == 0) {
		free(att_bin);
		wa_set_err(err_out, err_cap, "Authenticator flags missing UP or AT.");
		return -1;
	}
	if (require_uv && (flags & 0x04u) == 0) {
		free(att_bin);
		wa_set_err(err_out, err_cap, "User Verification flag not set.");
		return -1;
	}

	out->sign_count = ((uint32_t)ad[33] << 24) | ((uint32_t)ad[34] << 16) | ((uint32_t)ad[35] << 8) | (uint32_t)ad[36];

	// 37 + aaguid(16) + credIdLen(2) = 55 bytes minimum.
	if (ad_len < 55U) {
		free(att_bin);
		wa_set_err(err_out, err_cap, "Truncated attestedCredentialData.");
		return -1;
	}
	size_t cred_id_len = ((size_t)ad[53] << 8) | (size_t)ad[54];
	if (cred_id_len == 0 || cred_id_len > 1024U || 55U + cred_id_len >= ad_len) {
		free(att_bin);
		wa_set_err(err_out, err_cap, "Invalid credential ID length.");
		return -1;
	}
	const uint8_t *cred_id = ad + 55U;
	if (vault_b64url_encode(cred_id, cred_id_len, out->cred_id_b64, sizeof(out->cred_id_b64)) == 0) {
		free(att_bin);
		wa_set_err(err_out, err_cap, "Failed to encode credential ID.");
		return -1;
	}

	const uint8_t *cose = ad + 55U + cred_id_len;
	size_t cose_len = ad_len - (55U + cred_id_len);
	if (wa_parse_cose_key(cose, cose_len, &out->alg, out->pub_hex, sizeof(out->pub_hex)) != 0) {
		free(att_bin);
		wa_set_err(err_out, err_cap, "Unsupported or malformed COSE public key.");
		return -1;
	}

	free(att_bin);
	return 0;
}

typedef struct wa_assertion_parsed {
	char cred_id_b64[1400];
	uint8_t *auth_data;
	size_t auth_data_len;
	uint8_t client_hash[32];
	uint8_t *sig;
	size_t sig_len;
	uint32_t sign_count;
} wa_assertion_parsed;

static void wa_assertion_free(wa_assertion_parsed *a) {
	if (!a) return;
	free(a->auth_data);
	free(a->sig);
	memset(a, 0, sizeof(*a));
}

static int wa_parse_and_check_assertion(vault_state *st, const hw_app_http_req *req, const char *dev_resp,
                                        size_t dev_resp_len, const char *expected_chal, int consume_scope,
                                        const char *consume_user_uuid, int require_uv, wa_assertion_parsed *out,
                                        char *err_out, size_t err_cap) {
	memset(out, 0, sizeof(*out));

	char raw_id[1500] = {0};
	if (vault_json_get_str(dev_resp, dev_resp_len, "rawId", raw_id, sizeof(raw_id)) != 0 || raw_id[0] == '\0') {
		if (vault_json_get_str(dev_resp, dev_resp_len, "id", raw_id, sizeof(raw_id)) != 0 || raw_id[0] == '\0') {
			wa_set_err(err_out, err_cap, "Missing credential id in assertion.");
			return -1;
		}
	}
	if (wa_normalize_cred_id(raw_id, out->cred_id_b64, sizeof(out->cred_id_b64)) != 0) {
		wa_set_err(err_out, err_cap, "Invalid credential id encoding.");
		return -1;
	}

	size_t resp_obj_len = 0;
	char *resp_obj = vault_json_get_raw(dev_resp, dev_resp_len, "response", &resp_obj_len);
	if (!resp_obj) {
		wa_set_err(err_out, err_cap, "Missing assertion response object.");
		return -1;
	}

	char *cd_b64 = NULL, *ad_b64 = NULL, *sig_b64 = NULL;
	size_t cd_b64_len = 0, ad_b64_len = 0, sig_b64_len = 0;
	int ok_fields = (vault_json_get_str_alloc(resp_obj, resp_obj_len, "clientDataJSON", &cd_b64, &cd_b64_len) == 0 &&
	                 vault_json_get_str_alloc(resp_obj, resp_obj_len, "authenticatorData", &ad_b64, &ad_b64_len) == 0 &&
	                 vault_json_get_str_alloc(resp_obj, resp_obj_len, "signature", &sig_b64, &sig_b64_len) == 0 &&
	                 cd_b64 && ad_b64 && sig_b64);
	free(resp_obj);

	if (!ok_fields) {
		free(cd_b64);
		free(ad_b64);
		free(sig_b64);
		wa_set_err(err_out, err_cap, "Missing clientDataJSON, authenticatorData, or signature.");
		return -1;
	}

	uint8_t *cd_bin = NULL;
	size_t cd_len = 0;
	int dec_ok = (wa_b64_decode_alloc(cd_b64, cd_b64_len, &cd_bin, &cd_len) == 0 &&
	              wa_b64_decode_alloc(ad_b64, ad_b64_len, &out->auth_data, &out->auth_data_len) == 0 &&
	              wa_b64_decode_alloc(sig_b64, sig_b64_len, &out->sig, &out->sig_len) == 0);
	free(cd_b64);
	free(ad_b64);
	free(sig_b64);

	if (!dec_ok || out->auth_data_len < 37U || out->sig_len == 0) {
		free(cd_bin);
		wa_assertion_free(out);
		wa_set_err(err_out, err_cap, "Invalid base64 or truncated assertion fields.");
		return -1;
	}

	char req_origin[256], rp_id[256];
	wa_get_origin_and_rp_id(st, req, req_origin, rp_id);

	char cd_chal[64] = {0};
	if (wa_verify_client_data(st, req_origin, cd_bin, cd_len, "webauthn.get", expected_chal, cd_chal) != 0) {
		free(cd_bin);
		wa_assertion_free(out);
		wa_set_err(err_out, err_cap, "Invalid clientDataJSON.");
		return -1;
	}
	hw_sha256(cd_bin, cd_len, out->client_hash);
	free(cd_bin);

	if (!expected_chal) {
		if (wa_challenge_consume_by_challenge(st, cd_chal, consume_scope, consume_user_uuid) != 0) {
			wa_assertion_free(out);
			wa_set_err(err_out, err_cap, "Invalid or expired WebAuthn challenge.");
			return -1;
		}
	}

	uint8_t expected_rp_hash[32];
	hw_sha256(rp_id, strlen(rp_id), expected_rp_hash);
	if (!vault_ct_equal(out->auth_data, expected_rp_hash, 32U)) {
		wa_assertion_free(out);
		wa_set_err(err_out, err_cap, "RP ID hash mismatch.");
		return -1;
	}
	if ((out->auth_data[32] & 0x01u) == 0) {
		wa_assertion_free(out);
		wa_set_err(err_out, err_cap, "User Present flag not set.");
		return -1;
	}
	if (require_uv && (out->auth_data[32] & 0x04u) == 0) {
		wa_assertion_free(out);
		wa_set_err(err_out, err_cap, "User Verification flag not set.");
		return -1;
	}
	out->sign_count = ((uint32_t)out->auth_data[33] << 24) | ((uint32_t)out->auth_data[34] << 16) |
	                  ((uint32_t)out->auth_data[35] << 8) | (uint32_t)out->auth_data[36];
	return 0;
}

// Multi-device synced passkeys (BE flag 0x08 in authData[32], e.g. Google Password Manager / iCloud Keychain)
// and software authenticators reporting signCount == 0 do not maintain a monotonic cross-device counter.
// Enforce strict monotonic increase only for hardware-bound authenticators ((flags & 0x08) == 0) with non-zero counts.
static int wa_check_sign_count(uint8_t flags, uint32_t stored, uint32_t incoming, uint32_t *next_out) {
	int backup_eligible = (flags & 0x08u) != 0;
	if (!backup_eligible && stored > 0 && incoming > 0 && incoming <= stored) {
		return -1;
	}
	if (next_out) {
		*next_out = incoming > stored ? incoming : stored;
	}
	return 0;
}

// ---- Password verification & DB query helpers -------------------------------------------------

static void wa_format_rl_ip(const hw_app_http_req *req, char out[128]) {
	const char *ip = (req && req->client_ip && req->client_ip[0]) ? req->client_ip : "unknown";
	snprintf(out, 128, "ip:%.120s", ip);
}

static int wa_resp_rate_limited(hw_app_http_resp *resp, int retry_after) {
	if (retry_after < 1) retry_after = 60;
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Retry-After: %d", retry_after);
	}
	vault_resp_err(resp, 429, "Too many requests. Please try again later.");
	return 1;
}

static int wa_require_auth_and_password(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                        vault_claims *claims_out) {
	if (vault_jwt_verify_request(st, req, claims_out) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return -1;
	}
	char ip_key[128], u_key[128];
	wa_format_rl_ip(req, ip_key);
	snprintf(u_key, sizeof(u_key), "u:%.120s", claims_out->user_uuid);
	int retry_after = 0;
	if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
	    vault_auth_rate_check(st, u_key, 0, &retry_after) != 0) {
		(void)wa_resp_rate_limited(resp, retry_after);
		return -1;
	}
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Missing request body.");
		return -1;
	}
	char pw[512] = {0};
	if (vault_json_get_str((const char *)req->body, req->body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    pw[0] == '\0') {
		if (vault_json_get_str((const char *)req->body, req->body_len, "secret", pw, sizeof(pw)) != 0 ||
		    pw[0] == '\0') {
			vault_resp_err(resp, 400, "masterPasswordHash is required.");
			return -1;
		}
	}
	if (!vault_verify_user_password(st, claims_out->user_uuid, pw)) {
		(void)vault_auth_rate_check(st, ip_key, 1, NULL);
		(void)vault_auth_rate_check(st, u_key, 1, NULL);
		vault_resp_err(resp, 400, "Invalid password.");
		return -1;
	}
	(void)vault_auth_rate_check(st, u_key, -1, NULL);
	return 0;
}

static void wa_load_user_identity(vault_state *st, const vault_claims *claims, char email[256], char name[256]) {
	snprintf(email, 256, "%s", claims->email);
	snprintf(name, 256, "%s", claims->name[0] ? claims->name : claims->email);

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT email, name FROM users WHERE uuid = ?1", -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims->user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *e = wa_col_str(st, stmt, 0);
			const char *n = wa_col_str(st, stmt, 1);
			if (e[0]) snprintf(email, 256, "%s", e);
			if (n[0])
				snprintf(name, 256, "%s", n);
			else if (e[0])
				snprintf(name, 256, "%s", e);
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);
}

static int wa_append_cred_descriptors(vault_state *st, const char *sql, const char *user_uuid, hw_buf *out) {
	if (hw_buf_append_u8(out, '[') != 0) return -1;
	int first = 1;
	int ok = 1;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *cid = wa_col_str(st, stmt, 0);
			if (!cid[0]) continue;
			if (!first && hw_buf_append_u8(out, ',') != 0) {
				ok = 0;
				break;
			}
			first = 0;
			if (wa_buf_puts(out, "{\"type\":\"public-key\",") != 0 || vault_json_kv_str(out, "id", cid, 0) != 0 ||
			    hw_buf_append_u8(out, '}') != 0) {
				ok = 0;
				break;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);
	if (!ok || hw_buf_append_u8(out, ']') != 0) return -1;
	return 0;
}

static int wa_build_2fa_state_json(vault_state *st, const char *user_uuid, hw_buf *out) {
	hw_buf keys_buf;
	hw_buf_init(&keys_buf);
	int count = 0;
	int ok = 1;

	if (hw_buf_append_u8(&keys_buf, '[') != 0) {
		hw_buf_free(&keys_buf);
		return -1;
	}
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db,
	                       "SELECT slot_id, name FROM hw_webauthn_2fa WHERE user_uuid = ?1 ORDER BY slot_id ASC", -1,
	                       &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			int64_t slot_id = st->sql.column_int64(stmt, 0);
			const char *kname = wa_col_str(st, stmt, 1);
			if (count > 0 && hw_buf_append_u8(&keys_buf, ',') != 0) {
				ok = 0;
				break;
			}
			if (hw_buf_append_u8(&keys_buf, '{') != 0 || vault_json_kv_int(&keys_buf, "id", slot_id, 0) != 0 ||
			    vault_json_kv_str(&keys_buf, "name", kname, 1) != 0 ||
			    vault_json_kv_bool(&keys_buf, "migrated", 0, 1) != 0 || hw_buf_append_u8(&keys_buf, '}') != 0) {
				ok = 0;
				break;
			}
			count++;
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!ok || hw_buf_append_u8(&keys_buf, ']') != 0) {
		hw_buf_free(&keys_buf);
		return -1;
	}

	int rc = 0;
	if (hw_buf_append_u8(out, '{') != 0 || vault_json_kv_bool(out, "enabled", count > 0, 0) != 0 ||
	    wa_buf_puts(out, ",\"keys\":") != 0 ||
	    hw_buf_append(out, hw_buf_head(&keys_buf), hw_buf_avail(&keys_buf)) != 0 ||
	    vault_json_kv_str(out, "object", "twoFactorWebAuthn", 1) != 0 || hw_buf_append_u8(out, '}') != 0) {
		rc = -1;
	}
	hw_buf_free(&keys_buf);
	return rc;
}

// ---- Passkey HTTP handlers --------------------------------------------------------------------

static int handle_passkeys_list(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (wa_buf_puts(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}

	int first = 1;
	int ok = 1;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(
	        st->db,
	        "SELECT id, name, prf_status FROM hw_webauthn_passkeys WHERE user_uuid = ?1 ORDER BY created_at ASC", -1,
	        &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *id = wa_col_str(st, stmt, 0);
			const char *name = wa_col_str(st, stmt, 1);
			int64_t prf_status = st->sql.column_int64(stmt, 2);
			int supports_prf = (prf_status != 2);
			if (!first && hw_buf_append_u8(&out, ',') != 0) {
				ok = 0;
				break;
			}
			first = 0;
			if (hw_buf_append_u8(&out, '{') != 0 || vault_json_kv_str(&out, "id", id, 0) != 0 ||
			    vault_json_kv_str(&out, "name", name, 1) != 0 ||
			    vault_json_kv_int(&out, "prfStatus", prf_status, 1) != 0 ||
			    vault_json_kv_bool(&out, "supportsPrf", supports_prf, 1) != 0 ||
			    vault_json_kv_str(&out, "object", "webauthnCredential", 1) != 0 || hw_buf_append_u8(&out, '}') != 0) {
				ok = 0;
				break;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!ok || wa_buf_puts(&out, "],\"continuationToken\":null,\"object\":\"list\"}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_passkeys_attestation_options(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (wa_require_auth_and_password(st, req, resp, &claims) != 0) return 1;

	char req_origin[256], rp_id[256];
	wa_get_origin_and_rp_id(st, req, req_origin, rp_id);

	char email[256], display_name[256];
	wa_load_user_identity(st, &claims, email, display_name);

	char user_id_b64[128];
	if (vault_b64url_encode((const uint8_t *)claims.user_uuid, strlen(claims.user_uuid), user_id_b64,
	                        sizeof(user_id_b64)) == 0) {
		vault_resp_err(resp, 500, "Failed to encode user ID.");
		return 1;
	}

	char tok[64], chal[64];
	if (wa_challenge_create(st, VAULT_WA_SCOPE_REG, claims.user_uuid, WA_CHALLENGE_TTL_SEC, tok, chal) != 0) {
		vault_resp_err(resp, 500, "Failed to create WebAuthn challenge.");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (wa_buf_puts(&out, "{\"options\":{\"rp\":{") != 0 || vault_json_kv_str(&out, "name", rp_id, 0) != 0 ||
	    vault_json_kv_str(&out, "id", rp_id, 1) != 0 || wa_buf_puts(&out, "},\"user\":{") != 0 ||
	    vault_json_kv_str(&out, "id", user_id_b64, 0) != 0 || vault_json_kv_str(&out, "name", email, 1) != 0 ||
	    vault_json_kv_str(&out, "displayName", display_name, 1) != 0 || hw_buf_append_u8(&out, '}') != 0 ||
	    vault_json_kv_str(&out, "challenge", chal, 1) != 0 ||
	    wa_buf_puts(&out, ",\"pubKeyCredParams\":[{\"type\":\"public-key\",\"alg\":-7},"
	                      "{\"type\":\"public-key\",\"alg\":-8},"
	                      "{\"type\":\"public-key\",\"alg\":-257}]") != 0 ||
	    vault_json_kv_int(&out, "timeout", WA_TIMEOUT_MS, 1) != 0 ||
	    wa_buf_puts(&out, ",\"excludeCredentials\":") != 0 ||
	    wa_append_cred_descriptors(st, "SELECT credential_id FROM hw_webauthn_passkeys WHERE user_uuid = ?1",
	                               claims.user_uuid, &out) != 0 ||
	    wa_buf_puts(&out, ",\"authenticatorSelection\":{\"residentKey\":\"required\","
	                      "\"requireResidentKey\":true,\"userVerification\":\"required\"},"
	                      "\"attestation\":\"none\",\"extensions\":{\"credProps\":true}}") != 0 ||
	    vault_json_kv_str(&out, "token", tok, 1) != 0 ||
	    vault_json_kv_str(&out, "object", "webauthnCredentialCreateOptions", 1) != 0 ||
	    hw_buf_append_u8(&out, '}') != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_passkeys_create(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Missing request body.");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char token[128] = {0};
	char name_raw[128] = {0};
	if (vault_json_get_str(body, body_len, "token", token, sizeof(token)) != 0 || token[0] == '\0' ||
	    vault_json_get_str(body, body_len, "name", name_raw, sizeof(name_raw)) != 0) {
		vault_resp_err(resp, 400, "token and name are required.");
		return 1;
	}
	const char *ns = name_raw;
	while (*ns && isspace((unsigned char)*ns)) ns++;
	size_t nlen = strlen(ns);
	while (nlen > 0 && isspace((unsigned char)ns[nlen - 1])) nlen--;
	if (nlen < 1U || nlen > 50U) {
		vault_resp_err(resp, 400, "Passkey name must be between 1 and 50 characters.");
		return 1;
	}
	char name[64];
	memcpy(name, ns, nlen);
	name[nlen] = '\0';

	// Enforce max 5 passkeys per user.
	int64_t existing = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *cstmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT COUNT(*) FROM hw_webauthn_passkeys WHERE user_uuid = ?1", -1, &cstmt,
	                       NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(cstmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(cstmt) == HW_SQLITE_ROW) existing = st->sql.column_int64(cstmt, 0);
		st->sql.finalize(cstmt);
	}
	pthread_mutex_unlock(&st->db_mu);
	if (existing >= WA_MAX_PASSKEYS) {
		vault_resp_err(resp, 400, "Maximum of 5 passkeys allowed.");
		return 1;
	}

	char *dev_resp = NULL;
	size_t dev_resp_len = 0;
	if (wa_extract_device_response(body, body_len, &dev_resp, &dev_resp_len) != 0) {
		vault_resp_err(resp, 400, "Missing or invalid deviceResponse.");
		return 1;
	}

	int supports_prf = 0;
	(void)vault_json_get_bool(body, body_len, "supportsPrf", &supports_prf);

	char *enc_user_key = NULL, *enc_pub_key = NULL, *enc_priv_key = NULL;
	size_t enc_uk_len = 0, enc_pub_len = 0, enc_priv_len = 0;
	(void)vault_json_get_str_alloc(body, body_len, "encryptedUserKey", &enc_user_key, &enc_uk_len);
	(void)vault_json_get_str_alloc(body, body_len, "encryptedPublicKey", &enc_pub_key, &enc_pub_len);
	(void)vault_json_get_str_alloc(body, body_len, "encryptedPrivateKey", &enc_priv_key, &enc_priv_len);

	char expected_chal[64] = {0};
	if (wa_challenge_consume(st, token, VAULT_WA_SCOPE_REG, claims.user_uuid, expected_chal, NULL) != 0) {
		free(dev_resp);
		free(enc_user_key);
		free(enc_pub_key);
		free(enc_priv_key);
		vault_resp_err(resp, 400, "Invalid or expired WebAuthn challenge.");
		return 1;
	}

	wa_attestation_result att;
	char err_msg[256] = {0};
	if (wa_verify_attestation(st, req, dev_resp, dev_resp_len, expected_chal, 0, NULL, 1, &att, err_msg,
	                          sizeof(err_msg)) != 0) {
		free(dev_resp);
		free(enc_user_key);
		free(enc_pub_key);
		free(enc_priv_key);
		vault_resp_err(resp, 400, err_msg[0] ? err_msg : "WebAuthn attestation failed.");
		return 1;
	}
	free(dev_resp);

	int prf_status = 2; // Unsupported
	if (enc_user_key && enc_user_key[0] && enc_priv_key && enc_priv_key[0]) {
		prf_status = 0; // Enabled
	} else if (supports_prf) {
		prf_status = 1; // Supported
	}

	char id[37], now_ts[32];
	vault_uuid_v4(id);
	vault_now_sqlite(now_ts);

	int inserted = 0;
	int limit_reached = 0;
	pthread_mutex_lock(&st->db_mu);
	int64_t cur_count = 0;
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT COUNT(*) FROM hw_webauthn_passkeys WHERE user_uuid = ?1", -1, &stmt, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) cur_count = st->sql.column_int64(stmt, 0);
		st->sql.finalize(stmt);
	}
	if (cur_count >= WA_MAX_PASSKEYS) {
		limit_reached = 1;
	} else {
		stmt = NULL;
		const char *ins_sql = "INSERT INTO hw_webauthn_passkeys "
		                      "(id, user_uuid, name, credential_id, alg, pub_hex, sign_count, prf_status, "
		                      "encrypted_user_key, encrypted_public_key, encrypted_private_key, "
		                      "last_challenge_issued_at, created_at, updated_at) "
		                      "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, 0, ?12, ?13)";
		if (st->sql.prepare_v2(st->db, ins_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, id, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 3, name, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 4, att.cred_id_b64, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_int(stmt, 5, att.alg);
			st->sql.bind_text(stmt, 6, att.pub_hex, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_int64(stmt, 7, (int64_t)att.sign_count);
			st->sql.bind_int(stmt, 8, prf_status);
			if (enc_user_key && enc_user_key[0])
				st->sql.bind_text(stmt, 9, enc_user_key, -1, HW_SQLITE_TRANSIENT);
			else
				st->sql.bind_null(stmt, 9);
			if (enc_pub_key && enc_pub_key[0])
				st->sql.bind_text(stmt, 10, enc_pub_key, -1, HW_SQLITE_TRANSIENT);
			else
				st->sql.bind_null(stmt, 10);
			if (enc_priv_key && enc_priv_key[0])
				st->sql.bind_text(stmt, 11, enc_priv_key, -1, HW_SQLITE_TRANSIENT);
			else
				st->sql.bind_null(stmt, 11);
			st->sql.bind_text(stmt, 12, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 13, now_ts, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_DONE) inserted = 1;
			st->sql.finalize(stmt);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	free(enc_user_key);
	free(enc_pub_key);
	free(enc_priv_key);

	if (limit_reached) {
		vault_resp_err(resp, 400, "Maximum of 5 passkeys allowed.");
		return 1;
	}
	if (!inserted) {
		vault_resp_err(resp, 400, "Failed to save passkey (credential may already exist).");
		return 1;
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_passkeys_assertion_options_auth(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (wa_require_auth_and_password(st, req, resp, &claims) != 0) return 1;

	char req_origin[256], rp_id[256];
	wa_get_origin_and_rp_id(st, req, req_origin, rp_id);

	char tok[64], chal[64];
	if (wa_challenge_create(st, VAULT_WA_SCOPE_UPDATE, claims.user_uuid, WA_CHALLENGE_TTL_SEC, tok, chal) != 0) {
		vault_resp_err(resp, 500, "Failed to create WebAuthn challenge.");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (wa_buf_puts(&out, "{\"options\":{") != 0 || vault_json_kv_str(&out, "challenge", chal, 0) != 0 ||
	    vault_json_kv_int(&out, "timeout", WA_TIMEOUT_MS, 1) != 0 || vault_json_kv_str(&out, "rpId", rp_id, 1) != 0 ||
	    wa_buf_puts(&out, ",\"allowCredentials\":") != 0 ||
	    wa_append_cred_descriptors(st, "SELECT credential_id FROM hw_webauthn_passkeys WHERE user_uuid = ?1",
	                               claims.user_uuid, &out) != 0 ||
	    wa_buf_puts(&out, ",\"userVerification\":\"required\",\"extensions\":{}}") != 0 ||
	    vault_json_kv_str(&out, "token", tok, 1) != 0 ||
	    vault_json_kv_str(&out, "object", "webAuthnLoginAssertionOptions", 1) != 0 ||
	    hw_buf_append_u8(&out, '}') != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_passkeys_update(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Missing request body.");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char token[128] = {0};
	if (vault_json_get_str(body, body_len, "token", token, sizeof(token)) != 0 || token[0] == '\0') {
		vault_resp_err(resp, 400, "token is required.");
		return 1;
	}

	char *dev_resp = NULL;
	size_t dev_resp_len = 0;
	if (wa_extract_device_response(body, body_len, &dev_resp, &dev_resp_len) != 0) {
		vault_resp_err(resp, 400, "Missing or invalid deviceResponse.");
		return 1;
	}

	char expected_chal[64] = {0};
	int64_t issued_ms = 0;
	if (wa_challenge_consume(st, token, VAULT_WA_SCOPE_UPDATE, claims.user_uuid, expected_chal, &issued_ms) != 0) {
		free(dev_resp);
		vault_resp_err(resp, 400, "Invalid or expired WebAuthn challenge.");
		return 1;
	}

	wa_assertion_parsed asrt;
	char err_msg[256] = {0};
	if (wa_parse_and_check_assertion(st, req, dev_resp, dev_resp_len, expected_chal, 0, NULL, 1, &asrt, err_msg,
	                                 sizeof(err_msg)) != 0) {
		free(dev_resp);
		vault_resp_err(resp, 400, err_msg[0] ? err_msg : "WebAuthn assertion failed.");
		return 1;
	}
	free(dev_resp);

	char passkey_id[64] = {0};
	int alg = 0;
	char pub_hex[WA_PUB_HEX_CAP] = {0};
	uint32_t stored_sc = 0;
	int found = 0;

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db,
	                       "SELECT id, alg, pub_hex, sign_count "
	                       "FROM hw_webauthn_passkeys WHERE credential_id = ?1 AND user_uuid = ?2",
	                       -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, asrt.cred_id_b64, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			snprintf(passkey_id, sizeof(passkey_id), "%s", wa_col_str(st, stmt, 0));
			alg = st->sql.column_int(stmt, 1);
			snprintf(pub_hex, sizeof(pub_hex), "%s", wa_col_str(st, stmt, 2));
			stored_sc = (uint32_t)st->sql.column_int64(stmt, 3);
			found = 1;
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	uint32_t new_sc = stored_sc;
	if (!found || wa_check_sign_count(asrt.auth_data[32], stored_sc, asrt.sign_count, &new_sc) != 0 ||
	    wa_verify_signature(alg, pub_hex, asrt.auth_data, asrt.auth_data_len, asrt.client_hash, asrt.sig,
	                        asrt.sig_len) != 0) {
		wa_assertion_free(&asrt);
		vault_resp_err(resp, 400, "WebAuthn assertion verification failed.");
		return 1;
	}
	wa_assertion_free(&asrt);

	int supports_prf = 0;
	(void)vault_json_get_bool(body, body_len, "supportsPrf", &supports_prf);
	char *enc_user_key = NULL, *enc_pub_key = NULL, *enc_priv_key = NULL;
	size_t enc_uk_len = 0, enc_pub_len = 0, enc_priv_len = 0;
	(void)vault_json_get_str_alloc(body, body_len, "encryptedUserKey", &enc_user_key, &enc_uk_len);
	(void)vault_json_get_str_alloc(body, body_len, "encryptedPublicKey", &enc_pub_key, &enc_pub_len);
	(void)vault_json_get_str_alloc(body, body_len, "encryptedPrivateKey", &enc_priv_key, &enc_priv_len);

	int prf_status = 2;
	if (enc_user_key && enc_user_key[0] && enc_priv_key && enc_priv_key[0]) {
		prf_status = 0;
	} else if (supports_prf) {
		prf_status = 1;
	}

	char now_ts[32];
	vault_now_sqlite(now_ts);

	int updated = 0;
	pthread_mutex_lock(&st->db_mu);
	stmt = NULL;
	const char *upd_sql = "UPDATE hw_webauthn_passkeys SET sign_count = ?1, prf_status = ?2, "
	                      "encrypted_user_key = ?3, encrypted_public_key = ?4, encrypted_private_key = ?5, "
	                      "last_challenge_issued_at = ?6, updated_at = ?7 WHERE id = ?8 AND user_uuid = ?9";
	if (st->sql.prepare_v2(st->db, upd_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_int64(stmt, 1, (int64_t)new_sc);
		st->sql.bind_int(stmt, 2, prf_status);
		if (enc_user_key && enc_user_key[0])
			st->sql.bind_text(stmt, 3, enc_user_key, -1, HW_SQLITE_TRANSIENT);
		else
			st->sql.bind_null(stmt, 3);
		if (enc_pub_key && enc_pub_key[0])
			st->sql.bind_text(stmt, 4, enc_pub_key, -1, HW_SQLITE_TRANSIENT);
		else
			st->sql.bind_null(stmt, 4);
		if (enc_priv_key && enc_priv_key[0])
			st->sql.bind_text(stmt, 5, enc_priv_key, -1, HW_SQLITE_TRANSIENT);
		else
			st->sql.bind_null(stmt, 5);
		st->sql.bind_int64(stmt, 6, issued_ms);
		st->sql.bind_text(stmt, 7, now_ts, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 8, passkey_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 9, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) updated = 1;
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	free(enc_user_key);
	free(enc_pub_key);
	free(enc_priv_key);

	if (!updated) {
		vault_resp_err(resp, 500, "Failed to update passkey.");
		return 1;
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_passkeys_delete(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                  const char *passkey_id) {
	vault_claims claims;
	if (wa_require_auth_and_password(st, req, resp, &claims) != 0) return 1;

	int deleted = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "DELETE FROM hw_webauthn_passkeys WHERE id = ?1 AND user_uuid = ?2", -1, &stmt,
	                       NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, passkey_id, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) {
			deleted = st->sql.changes(st->db) > 0;
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!deleted) {
		vault_resp_err(resp, 404, "Passkey not found.");
		return 1;
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_login_assertion_options(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char ip_key[128];
	wa_format_rl_ip(req, ip_key);
	int retry_after = 0;
	if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0) {
		return wa_resp_rate_limited(resp, retry_after);
	}

	char req_origin[256], rp_id[256];
	wa_get_origin_and_rp_id(st, req, req_origin, rp_id);

	char tok[64], chal[64];
	if (wa_challenge_create(st, VAULT_WA_SCOPE_AUTH, NULL, WA_CHALLENGE_TTL_SEC, tok, chal) != 0) {
		vault_resp_err(resp, 500, "Failed to create WebAuthn challenge.");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (wa_buf_puts(&out, "{\"options\":{") != 0 || vault_json_kv_str(&out, "challenge", chal, 0) != 0 ||
	    vault_json_kv_int(&out, "timeout", WA_TIMEOUT_MS, 1) != 0 || vault_json_kv_str(&out, "rpId", rp_id, 1) != 0 ||
	    wa_buf_puts(&out, ",\"allowCredentials\":[],\"userVerification\":\"required\",\"extensions\":{}}") != 0 ||
	    vault_json_kv_str(&out, "token", tok, 1) != 0 ||
	    vault_json_kv_str(&out, "object", "webAuthnLoginAssertionOptions", 1) != 0 ||
	    hw_buf_append_u8(&out, '}') != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

// ---- WebAuthn 2FA HTTP handlers ---------------------------------------------------------------

static int handle_2fa_get_webauthn(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (wa_require_auth_and_password(st, req, resp, &claims) != 0) return 1;

	hw_buf out;
	hw_buf_init(&out);
	if (wa_build_2fa_state_json(st, claims.user_uuid, &out) != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_2fa_get_challenge(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (wa_require_auth_and_password(st, req, resp, &claims) != 0) return 1;

	char req_origin[256], rp_id[256];
	wa_get_origin_and_rp_id(st, req, req_origin, rp_id);

	char email[256], display_name[256];
	wa_load_user_identity(st, &claims, email, display_name);

	char user_id_b64[128];
	if (vault_b64url_encode((const uint8_t *)claims.user_uuid, strlen(claims.user_uuid), user_id_b64,
	                        sizeof(user_id_b64)) == 0) {
		vault_resp_err(resp, 500, "Failed to encode user ID.");
		return 1;
	}

	char tok[64], chal[64];
	if (wa_challenge_create(st, VAULT_WA_SCOPE_2FA_REG, claims.user_uuid, WA_CHALLENGE_TTL_SEC, tok, chal) != 0) {
		vault_resp_err(resp, 500, "Failed to create WebAuthn challenge.");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (wa_buf_puts(&out, "{\"rp\":{") != 0 || vault_json_kv_str(&out, "name", rp_id, 0) != 0 ||
	    vault_json_kv_str(&out, "id", rp_id, 1) != 0 || wa_buf_puts(&out, "},\"user\":{") != 0 ||
	    vault_json_kv_str(&out, "id", user_id_b64, 0) != 0 || vault_json_kv_str(&out, "name", email, 1) != 0 ||
	    vault_json_kv_str(&out, "displayName", display_name, 1) != 0 || hw_buf_append_u8(&out, '}') != 0 ||
	    vault_json_kv_str(&out, "challenge", chal, 1) != 0 ||
	    wa_buf_puts(&out, ",\"pubKeyCredParams\":[{\"type\":\"public-key\",\"alg\":-7},"
	                      "{\"type\":\"public-key\",\"alg\":-8},"
	                      "{\"type\":\"public-key\",\"alg\":-257}]") != 0 ||
	    vault_json_kv_int(&out, "timeout", WA_TIMEOUT_MS, 1) != 0 ||
	    wa_buf_puts(&out, ",\"excludeCredentials\":") != 0 ||
	    wa_append_cred_descriptors(st, "SELECT credential_id FROM hw_webauthn_2fa WHERE user_uuid = ?1",
	                               claims.user_uuid, &out) != 0 ||
	    wa_buf_puts(&out, ",\"authenticatorSelection\":{\"userVerification\":\"preferred\"},"
	                      "\"attestation\":\"none\"}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_2fa_put_webauthn(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (wa_require_auth_and_password(st, req, resp, &claims) != 0) return 1;

	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	int64_t slot_id = 0;
	char name_raw[128] = {0};
	if (vault_json_get_int(body, body_len, "id", &slot_id) != 0 || slot_id < 1 || slot_id > WA_MAX_2FA_SLOTS ||
	    vault_json_get_str(body, body_len, "name", name_raw, sizeof(name_raw)) != 0) {
		vault_resp_err(resp, 400, "Valid slot id (1-5) and name are required.");
		return 1;
	}
	const char *ns = name_raw;
	while (*ns && isspace((unsigned char)*ns)) ns++;
	size_t nlen = strlen(ns);
	while (nlen > 0 && isspace((unsigned char)ns[nlen - 1])) nlen--;
	if (nlen < 1U || nlen > 50U) {
		vault_resp_err(resp, 400, "Key name must be between 1 and 50 characters.");
		return 1;
	}
	char name[64];
	memcpy(name, ns, nlen);
	name[nlen] = '\0';

	char *dev_resp = NULL;
	size_t dev_resp_len = 0;
	if (wa_extract_device_response(body, body_len, &dev_resp, &dev_resp_len) != 0) {
		vault_resp_err(resp, 400, "Missing or invalid deviceResponse.");
		return 1;
	}

	wa_attestation_result att;
	char err_msg[256] = {0};
	if (wa_verify_attestation(st, req, dev_resp, dev_resp_len, NULL, VAULT_WA_SCOPE_2FA_REG, claims.user_uuid, 0, &att,
	                          err_msg, sizeof(err_msg)) != 0) {
		free(dev_resp);
		vault_resp_err(resp, 400, err_msg[0] ? err_msg : "WebAuthn 2FA attestation failed.");
		return 1;
	}
	free(dev_resp);

	char now_ts[32], tf_uuid[37];
	vault_now_sqlite(now_ts);
	vault_uuid_v4(tf_uuid);

	int saved = 0;
	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int step_ok = 1;
		sqlite3_stmt *stmt = NULL;
		const char *upsert_key =
		    "INSERT INTO hw_webauthn_2fa (user_uuid, slot_id, name, credential_id, alg, pub_hex, sign_count, created_at) "
		    "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8) "
		    "ON CONFLICT(user_uuid, slot_id) DO UPDATE SET "
		    "name = excluded.name, credential_id = excluded.credential_id, alg = excluded.alg, "
		    "pub_hex = excluded.pub_hex, sign_count = excluded.sign_count, created_at = excluded.created_at";
		if (st->sql.prepare_v2(st->db, upsert_key, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_int64(stmt, 2, slot_id);
			st->sql.bind_text(stmt, 3, name, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 4, att.cred_id_b64, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_int(stmt, 5, att.alg);
			st->sql.bind_text(stmt, 6, att.pub_hex, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_int64(stmt, 7, (int64_t)att.sign_count);
			st->sql.bind_text(stmt, 8, now_ts, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
			st->sql.finalize(stmt);
		} else {
			step_ok = 0;
		}

		if (step_ok) {
			stmt = NULL;
			const char *upsert_tf = "INSERT INTO twofactor (uuid, user_uuid, atype, enabled, data, last_used) "
			                        "VALUES (?1, ?2, 7, 1, '{}', 0) "
			                        "ON CONFLICT(user_uuid, atype) DO UPDATE SET enabled = 1";
			if (st->sql.prepare_v2(st->db, upsert_tf, -1, &stmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, tf_uuid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 2, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}

		if (step_ok && st->sql.exec(st->db, "COMMIT;", NULL, NULL, NULL) == HW_SQLITE_OK) {
			saved = 1;
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!saved) {
		vault_resp_err(resp, 500, "Failed to save WebAuthn 2FA key.");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (wa_build_2fa_state_json(st, claims.user_uuid, &out) != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_2fa_delete_webauthn(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                      int delete_all) {
	vault_claims claims;
	if (wa_require_auth_and_password(st, req, resp, &claims) != 0) return 1;

	int64_t slot_id = 0;
	if (!delete_all) {
		if (vault_json_get_int((const char *)req->body, req->body_len, "id", &slot_id) != 0 || slot_id < 1 ||
		    slot_id > WA_MAX_2FA_SLOTS) {
			vault_resp_err(resp, 400, "Valid slot id (1-5) is required.");
			return 1;
		}
	}

	char now_ts[32];
	vault_now_sqlite(now_ts);
	int committed = 0;

	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int step_ok = 1;
		sqlite3_stmt *stmt = NULL;
		if (delete_all) {
			if (st->sql.prepare_v2(st->db, "DELETE FROM hw_webauthn_2fa WHERE user_uuid = ?1", -1, &stmt, NULL) ==
			    HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		} else {
			if (st->sql.prepare_v2(st->db, "DELETE FROM hw_webauthn_2fa WHERE user_uuid = ?1 AND slot_id = ?2", -1,
			                       &stmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_int64(stmt, 2, slot_id);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}

		int64_t remaining = 0;
		if (step_ok && !delete_all) {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "SELECT COUNT(*) FROM hw_webauthn_2fa WHERE user_uuid = ?1", -1, &stmt,
			                       NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) == HW_SQLITE_ROW) remaining = st->sql.column_int64(stmt, 0);
				st->sql.finalize(stmt);
			}
		}

		if (step_ok && (delete_all || remaining == 0)) {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "DELETE FROM twofactor WHERE user_uuid = ?1 AND atype = 7", -1, &stmt,
			                       NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}

			int64_t remaining_2fa = 0;
			if (step_ok) {
				stmt = NULL;
				if (st->sql.prepare_v2(st->db, "SELECT COUNT(*) FROM twofactor WHERE user_uuid = ?1 AND enabled != 0",
				                       -1, &stmt, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(stmt) == HW_SQLITE_ROW) remaining_2fa = st->sql.column_int64(stmt, 0);
					st->sql.finalize(stmt);
				} else {
					step_ok = 0;
				}
			}

			if (step_ok && remaining_2fa == 0) {
				stmt = NULL;
				if (st->sql.prepare_v2(st->db, "UPDATE users SET totp_recover = NULL, updated_at = ?1 WHERE uuid = ?2",
				                       -1, &stmt, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(stmt, 1, now_ts, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 2, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
					st->sql.finalize(stmt);
				} else {
					step_ok = 0;
				}
			}

			if (step_ok && remaining_2fa == 0) {
				stmt = NULL;
				if (st->sql.prepare_v2(st->db, "UPDATE devices SET twofactor_remember = NULL WHERE user_uuid = ?1", -1,
				                       &stmt, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
					st->sql.finalize(stmt);
				} else {
					step_ok = 0;
				}
			}
		}

		if (step_ok && st->sql.exec(st->db, "COMMIT;", NULL, NULL, NULL) == HW_SQLITE_OK) {
			committed = 1;
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (committed) {
		vault_ws_notify_user(st, claims.user_uuid, claims.device_uuid, VAULT_UPD_SYNC_SETTINGS, NULL);
	}

	hw_buf out;
	hw_buf_init(&out);
	if (wa_build_2fa_state_json(st, claims.user_uuid, &out) != 0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

// ---- HTTP router ------------------------------------------------------------------------------

int vault_handle_webauthn_http(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!st || !req || !req->method || !req->path || !resp) return 0;

	const char *m = req->method;
	const char *p = req->path;

	if (strcmp(m, "GET") == 0 && strcmp(p, "/api/webauthn") == 0) {
		return handle_passkeys_list(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/webauthn/attestation-options") == 0) {
		return handle_passkeys_attestation_options(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/webauthn") == 0) {
		return handle_passkeys_create(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/webauthn/assertion-options") == 0) {
		return handle_passkeys_assertion_options_auth(st, req, resp);
	}
	if (strcmp(m, "PUT") == 0 && strcmp(p, "/api/webauthn") == 0) {
		return handle_passkeys_update(st, req, resp);
	}
	if (strncmp(p, "/api/webauthn/", 14U) == 0) {
		const char *rest = p + 14U;
		if (strcmp(m, "DELETE") == 0 && rest[0] != '\0' && strchr(rest, '/') == NULL) {
			return handle_passkeys_delete(st, req, resp, rest);
		}
		if (strcmp(m, "POST") == 0) {
			const char *slash = strchr(rest, '/');
			if (slash && slash > rest && strcmp(slash + 1, "delete") == 0) {
				char id[64];
				size_t id_len = (size_t)(slash - rest);
				if (id_len >= sizeof(id)) id_len = sizeof(id) - 1U;
				memcpy(id, rest, id_len);
				id[id_len] = '\0';
				return handle_passkeys_delete(st, req, resp, id);
			}
		}
	}
	if (strcmp(m, "GET") == 0 && strcmp(p, "/identity/accounts/webauthn/assertion-options") == 0) {
		return handle_login_assertion_options(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/two-factor/get-webauthn") == 0) {
		return handle_2fa_get_webauthn(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/two-factor/get-webauthn-challenge") == 0) {
		return handle_2fa_get_challenge(st, req, resp);
	}
	if ((strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) && strcmp(p, "/api/two-factor/webauthn") == 0) {
		return handle_2fa_put_webauthn(st, req, resp);
	}
	if (strcmp(m, "DELETE") == 0 && strcmp(p, "/api/two-factor/webauthn") == 0) {
		return handle_2fa_delete_webauthn(st, req, resp, 0);
	}
	if (strcmp(m, "DELETE") == 0 && strcmp(p, "/api/two-factor/webauthn/all") == 0) {
		return handle_2fa_delete_webauthn(st, req, resp, 1);
	}
	return 0;
}

// ---- Exported login & 2FA verification helpers ------------------------------------------------

int vault_webauthn_assert_login(vault_state *st, const hw_app_http_req *req, const char *token,
                                const char *device_response, char user_uuid_out[64], hw_buf *prf_json_out,
                                char *err_out, size_t err_cap) {
	if (!st || !req || !token || !token[0] || !device_response || !device_response[0] || !user_uuid_out) {
		wa_set_err(err_out, err_cap, "Missing WebAuthn login parameters.");
		return -1;
	}

	char expected_chal[64] = {0};
	int64_t issued_ms = 0;
	if (wa_challenge_consume(st, token, VAULT_WA_SCOPE_AUTH, NULL, expected_chal, &issued_ms) != 0) {
		wa_set_err(err_out, err_cap, "Invalid or expired WebAuthn login token.");
		return -1;
	}

	wa_assertion_parsed asrt;
	if (wa_parse_and_check_assertion(st, req, device_response, strlen(device_response), expected_chal, 0, NULL, 1,
	                                 &asrt, err_out, err_cap) != 0) {
		return -1;
	}

	char passkey_id[64] = {0};
	char user_uuid[64] = {0};
	int alg = 0;
	char pub_hex[WA_PUB_HEX_CAP] = {0};
	uint32_t stored_sc = 0;
	char *enc_user_key = NULL;
	char *enc_priv_key = NULL;
	int found = 0;

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sel_sql = "SELECT id, user_uuid, alg, pub_hex, sign_count, encrypted_user_key, encrypted_private_key "
	                      "FROM hw_webauthn_passkeys WHERE credential_id = ?1";
	if (st->sql.prepare_v2(st->db, sel_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, asrt.cred_id_b64, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			snprintf(passkey_id, sizeof(passkey_id), "%s", wa_col_str(st, stmt, 0));
			snprintf(user_uuid, sizeof(user_uuid), "%s", wa_col_str(st, stmt, 1));
			alg = st->sql.column_int(stmt, 2);
			snprintf(pub_hex, sizeof(pub_hex), "%s", wa_col_str(st, stmt, 3));
			stored_sc = (uint32_t)st->sql.column_int64(stmt, 4);
			const char *uk = wa_col_str_or_null(st, stmt, 5);
			const char *pk = wa_col_str_or_null(st, stmt, 6);
			if (uk && uk[0]) enc_user_key = wa_strdup(uk);
			if (pk && pk[0]) enc_priv_key = wa_strdup(pk);
			found = 1;
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!found) {
		free(enc_user_key);
		free(enc_priv_key);
		wa_assertion_free(&asrt);
		wa_set_err(err_out, err_cap, "Unknown WebAuthn passkey.");
		return -1;
	}
	uint32_t new_sc = stored_sc;
	if (wa_check_sign_count(asrt.auth_data[32], stored_sc, asrt.sign_count, &new_sc) != 0) {
		free(enc_user_key);
		free(enc_priv_key);
		wa_assertion_free(&asrt);
		wa_set_err(err_out, err_cap, "WebAuthn signCount rollback detected.");
		return -1;
	}
	if (wa_verify_signature(alg, pub_hex, asrt.auth_data, asrt.auth_data_len, asrt.client_hash, asrt.sig,
	                        asrt.sig_len) != 0) {
		free(enc_user_key);
		free(enc_priv_key);
		wa_assertion_free(&asrt);
		wa_set_err(err_out, err_cap, "Invalid WebAuthn signature.");
		return -1;
	}

	char now_ts[32];
	vault_now_sqlite(now_ts);
	pthread_mutex_lock(&st->db_mu);
	stmt = NULL;
	if (st->sql.prepare_v2(
	        st->db,
	        "UPDATE hw_webauthn_passkeys SET sign_count = ?1, last_challenge_issued_at = ?2, updated_at = ?3 "
	        "WHERE id = ?4",
	        -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_int64(stmt, 1, (int64_t)new_sc);
		st->sql.bind_int64(stmt, 2, issued_ms);
		st->sql.bind_text(stmt, 3, now_ts, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 4, passkey_id, -1, HW_SQLITE_TRANSIENT);
		(void)st->sql.step(stmt);
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	wa_assertion_free(&asrt);
	snprintf(user_uuid_out, 64, "%s", user_uuid);

	if (prf_json_out && enc_priv_key && enc_user_key) {
		hw_buf_clear(prf_json_out);
		if (hw_buf_append_u8(prf_json_out, '{') != 0 ||
		    vault_json_kv_str(prf_json_out, "encryptedPrivateKey", enc_priv_key, 0) != 0 ||
		    vault_json_kv_str(prf_json_out, "encryptedUserKey", enc_user_key, 1) != 0 ||
		    hw_buf_append_u8(prf_json_out, '}') != 0) {
			hw_buf_clear(prf_json_out);
		}
	}

	free(enc_user_key);
	free(enc_priv_key);
	return 0;
}

int vault_webauthn_build_2fa_challenge(vault_state *st, const hw_app_http_req *req, const char *user_uuid,
                                       hw_buf *out_json) {
	if (!st || !req || !user_uuid || !user_uuid[0] || !out_json) return -1;

	int64_t count = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT COUNT(*) FROM hw_webauthn_2fa WHERE user_uuid = ?1", -1, &stmt, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) count = st->sql.column_int64(stmt, 0);
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (count <= 0) return 1;

	char req_origin[256], rp_id[256];
	wa_get_origin_and_rp_id(st, req, req_origin, rp_id);

	char tok[64], chal[64];
	if (wa_challenge_create(st, VAULT_WA_SCOPE_2FA_AUTH, user_uuid, WA_CHALLENGE_TTL_SEC, tok, chal) != 0) {
		return -1;
	}

	if (hw_buf_append_u8(out_json, '{') != 0 || vault_json_kv_str(out_json, "challenge", chal, 0) != 0 ||
	    vault_json_kv_int(out_json, "timeout", WA_TIMEOUT_MS, 1) != 0 ||
	    vault_json_kv_str(out_json, "rpId", rp_id, 1) != 0 || wa_buf_puts(out_json, ",\"allowCredentials\":") != 0 ||
	    wa_append_cred_descriptors(st, "SELECT credential_id FROM hw_webauthn_2fa WHERE user_uuid = ?1", user_uuid,
	                               out_json) != 0 ||
	    vault_json_kv_str(out_json, "userVerification", "preferred", 1) != 0 || hw_buf_append_u8(out_json, '}') != 0) {
		return -1;
	}
	return 0;
}

int vault_webauthn_verify_2fa(vault_state *st, const hw_app_http_req *req, const char *user_uuid,
                              const char *device_response_json) {
	if (!st || !req || !user_uuid || !user_uuid[0] || !device_response_json || !device_response_json[0]) {
		return -1;
	}

	wa_assertion_parsed asrt;
	if (wa_parse_and_check_assertion(st, req, device_response_json, strlen(device_response_json), NULL,
	                                 VAULT_WA_SCOPE_2FA_AUTH, user_uuid, 0, &asrt, NULL, 0) != 0) {
		return -1;
	}

	int64_t slot_id = 0;
	int alg = 0;
	char pub_hex[WA_PUB_HEX_CAP] = {0};
	uint32_t stored_sc = 0;
	int found = 0;

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db,
	                       "SELECT slot_id, alg, pub_hex, sign_count FROM hw_webauthn_2fa "
	                       "WHERE user_uuid = ?1 AND credential_id = ?2",
	                       -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, asrt.cred_id_b64, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			slot_id = st->sql.column_int64(stmt, 0);
			alg = st->sql.column_int(stmt, 1);
			snprintf(pub_hex, sizeof(pub_hex), "%s", wa_col_str(st, stmt, 2));
			stored_sc = (uint32_t)st->sql.column_int64(stmt, 3);
			found = 1;
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	uint32_t new_sc = stored_sc;
	if (!found || wa_check_sign_count(asrt.auth_data[32], stored_sc, asrt.sign_count, &new_sc) != 0 ||
	    wa_verify_signature(alg, pub_hex, asrt.auth_data, asrt.auth_data_len, asrt.client_hash, asrt.sig,
	                        asrt.sig_len) != 0) {
		wa_assertion_free(&asrt);
		return -1;
	}

	pthread_mutex_lock(&st->db_mu);
	stmt = NULL;
	if (st->sql.prepare_v2(st->db, "UPDATE hw_webauthn_2fa SET sign_count = ?1 WHERE user_uuid = ?2 AND slot_id = ?3",
	                       -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_int64(stmt, 1, (int64_t)new_sc);
		st->sql.bind_text(stmt, 2, user_uuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_int64(stmt, 3, slot_id);
		(void)st->sql.step(stmt);
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	wa_assertion_free(&asrt);
	return 0;
}
