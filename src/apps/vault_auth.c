/*
 * apps/vault_auth.c - RSA key management, PBKDF2-HMAC-SHA256, RFC 6238 TOTP,
 * RS256 JWT signing/verification, and Bitwarden/Vaultwarden identity/account/2FA endpoints.
 */
#include "holywisp/app.h"
#include "holywisp/buf.h"
#include "holywisp/sha1.h"
#include "holywisp/sha256.h"

#include "vault_internal.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#ifdef HW_HAVE_OPENSSL
#include <openssl/evp.h>
#include <openssl/pem.h>
#endif

#define VAULT_ACCESS_TTL_SEC  7200
#define VAULT_JWT_LEEWAY_SEC  30
#define VAULT_SERVER_KDF_ITER 600000U

// ---- Utility helpers --------------------------------------------------------------------------

static void set_err(char *err, size_t err_cap, const char *msg) {
	if (err && err_cap > 0) snprintf(err, err_cap, "%s", msg ? msg : "unknown error");
}

static void str_trim_lower(const char *src, char *dst, size_t dst_cap) {
	if (!dst || dst_cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	while (*src && isspace((unsigned char)*src)) src++;
	size_t len = strlen(src);
	while (len > 0 && isspace((unsigned char)src[len - 1])) len--;
	if (len >= dst_cap) len = dst_cap - 1;
	for (size_t i = 0; i < len; i++) {
		dst[i] = (char)tolower((unsigned char)src[i]);
	}
	dst[len] = '\0';
}

static int buf_puts(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static const char *col_str_or_empty(vault_state *st, sqlite3_stmt *stmt, int col) {
	const unsigned char *p = st->sql.column_text(stmt, col);
	return p ? (const char *)p : "";
}

static const char *col_str_or_null(vault_state *st, sqlite3_stmt *stmt, int col) {
	if (st->sql.column_type(stmt, col) == HW_SQLITE_NULL) return NULL;
	const unsigned char *p = st->sql.column_text(stmt, col);
	return p ? (const char *)p : NULL;
}

static int json_kv_int_or_null(hw_buf *b, const char *k, int is_null, int64_t v, int comma) {
	if (is_null) return vault_json_kv_str_or_null(b, k, NULL, comma);
	return vault_json_kv_int(b, k, v, comma);
}

static int gen_random_chars(char *out, size_t len, const char *alphabet) {
	size_t alpha_len = strlen(alphabet);
	if (!out || alpha_len == 0 || alpha_len > 256) return -1;
	size_t limit = 256 - (256 % alpha_len);
	size_t produced = 0;
	while (produced < len) {
		uint8_t buf[64];
		if (vault_random_bytes(buf, sizeof(buf)) != 0) return -1;
		for (size_t i = 0; i < sizeof(buf) && produced < len; i++) {
			if ((size_t)buf[i] < limit) {
				out[produced++] = alphabet[buf[i] % alpha_len];
			}
		}
	}
	out[len] = '\0';
	return 0;
}

static void format_rl_ip(const hw_app_http_req *req, char out[128]) {
	const char *ip = (req && req->client_ip && req->client_ip[0]) ? req->client_ip : "unknown";
	snprintf(out, 128, "ip:%.120s", ip);
}

static int vault_resp_rate_limited(hw_app_http_resp *resp, int retry_after) {
	if (retry_after < 1) retry_after = 60;
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "Retry-After: %d", retry_after);
	}
	vault_resp_err(resp, 429, "Too many requests. Please try again later.");
	return 1;
}

static size_t normalize_recovery_code(const char *src, char *dst, size_t dst_cap) {
	if (!dst || dst_cap == 0) return 0;
	if (!src) {
		dst[0] = '\0';
		return 0;
	}
	size_t j = 0;
	for (const unsigned char *p = (const unsigned char *)src; *p && j + 1 < dst_cap; p++) {
		if (*p == '-' || isspace(*p)) continue;
		dst[j++] = (char)toupper(*p);
	}
	dst[j] = '\0';
	return j;
}

static int valid_id_segment(const char *s, size_t len) {
	if (!s || len == 0 || len >= 64) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!isalnum(c) && c != '-' && c != '_') return 0;
	}
	return 1;
}

static const char *auth_skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static int auth_json_array_next(const char **pos, const char *end, const char **elem_start, size_t *elem_len) {
	const char *p = auth_skip_ws(*pos, end);
	if (p >= end || *p == ']') return 0;
	if (*p == ',') p = auth_skip_ws(p + 1, end);
	if (p >= end || *p == ']') return 0;

	const char *start = p;
	int depth = 0;
	int in_str = 0;
	while (p < end) {
		char c = *p;
		if (in_str) {
			if (c == '\\' && p + 1 < end) {
				p += 2;
				continue;
			}
			if (c == '"') in_str = 0;
			p++;
			continue;
		}
		if (c == '"') {
			in_str = 1;
			p++;
			continue;
		}
		if (c == '{' || c == '[') {
			depth++;
			p++;
			continue;
		}
		if (c == '}' || c == ']') {
			if (depth == 0) break;
			depth--;
			p++;
			if (depth == 0) break;
			continue;
		}
		if (depth == 0 && (c == ',' || c == ' ' || c == '\t' || c == '\r' || c == '\n')) break;
		p++;
	}
	*elem_start = start;
	*elem_len = (size_t)(p - start);
	*pos = p;
	return *elem_len > 0 ? 1 : 0;
}

// ---- RSA key management -----------------------------------------------------------------------

int vault_rsa_load_or_create(vault_state *st, char *err, size_t err_cap) {
	if (!st) {
		set_err(err, err_cap, "null vault_state");
		return -1;
	}
#ifdef HW_HAVE_OPENSSL
	FILE *fp = fopen(st->rsa_key_path, "rb");
	if (fp) {
		EVP_PKEY *pkey = PEM_read_PrivateKey(fp, NULL, NULL, NULL);
		fclose(fp);
		if (!pkey) {
			if (err && err_cap > 0) snprintf(err, err_cap, "failed to parse RSA key: %s", st->rsa_key_path);
			return -1;
		}
		if (EVP_PKEY_base_id(pkey) != EVP_PKEY_RSA) {
			EVP_PKEY_free(pkey);
			if (err && err_cap > 0) snprintf(err, err_cap, "key is not RSA: %s", st->rsa_key_path);
			return -1;
		}
		st->rsa_pkey = pkey;
		return 0;
	}
	if (errno != ENOENT) {
		if (err && err_cap > 0) {
			snprintf(err, err_cap, "failed to open RSA key %s: %s", st->rsa_key_path, strerror(errno));
		}
		return -1;
	}

	EVP_PKEY *pkey = EVP_RSA_gen(2048);
	if (!pkey) {
		set_err(err, err_cap, "EVP_RSA_gen(2048) failed");
		return -1;
	}

	char tmp_path[704];
	int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", st->rsa_key_path, (long)getpid());
	if (tn < 0 || (size_t)tn >= sizeof(tmp_path)) {
		EVP_PKEY_free(pkey);
		set_err(err, err_cap, "RSA key temp path too long");
		return -1;
	}
	int fd = open(tmp_path, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
	if (fd < 0) {
		EVP_PKEY_free(pkey);
		if (err && err_cap > 0) {
			snprintf(err, err_cap, "failed to create RSA key %s: %s", tmp_path, strerror(errno));
		}
		return -1;
	}
	FILE *out = fdopen(fd, "wb");
	if (!out) {
		close(fd);
		unlink(tmp_path);
		EVP_PKEY_free(pkey);
		set_err(err, err_cap, "fdopen RSA key failed");
		return -1;
	}
	int ok = PEM_write_PrivateKey(out, pkey, NULL, NULL, 0, NULL, NULL);
	if (fclose(out) != 0 || ok != 1) {
		unlink(tmp_path);
		EVP_PKEY_free(pkey);
		set_err(err, err_cap, "PEM_write_PrivateKey failed");
		return -1;
	}
	if (rename(tmp_path, st->rsa_key_path) != 0) {
		unlink(tmp_path);
		EVP_PKEY_free(pkey);
		if (err && err_cap > 0) {
			snprintf(err, err_cap, "failed to install RSA key %s: %s", st->rsa_key_path, strerror(errno));
		}
		return -1;
	}
	st->rsa_pkey = pkey;
	return 0;
#else
	set_err(err, err_cap, "OpenSSL support not enabled (HW_HAVE_OPENSSL)");
	return -1;
#endif
}

void vault_rsa_free(vault_state *st) {
	if (!st) return;
#ifdef HW_HAVE_OPENSSL
	if (st->rsa_pkey) {
		EVP_PKEY_free((EVP_PKEY *)st->rsa_pkey);
		st->rsa_pkey = NULL;
	}
#endif
}

// ---- PBKDF2-HMAC-SHA256, Constant-Time Equal, RFC 6238 TOTP -----------------------------------

int vault_pbkdf2_sha256(const char *password_utf8, size_t pw_len, const uint8_t *salt, size_t salt_len,
                        uint32_t iterations, uint8_t out32[32]) {
	if (!password_utf8 || !salt || !out32 || iterations == 0) return -1;
#ifdef HW_HAVE_OPENSSL
	int rc = PKCS5_PBKDF2_HMAC(password_utf8, (int)pw_len, salt, (int)salt_len, (int)iterations, EVP_sha256(), 32,
	                           out32);
	return rc == 1 ? 0 : -1;
#else
	// Pure-C PBKDF2-HMAC-SHA256 fallback for 32-byte (1-block) output.
	uint8_t *salt_blk = malloc(salt_len + 4);
	if (!salt_blk) return -1;
	memcpy(salt_blk, salt, salt_len);
	salt_blk[salt_len + 0] = 0;
	salt_blk[salt_len + 1] = 0;
	salt_blk[salt_len + 2] = 0;
	salt_blk[salt_len + 3] = 1;

	uint8_t u[32];
	hw_hmac_sha256((const uint8_t *)password_utf8, pw_len, salt_blk, salt_len + 4, u);
	free(salt_blk);
	memcpy(out32, u, 32);

	for (uint32_t i = 1; i < iterations; i++) {
		hw_hmac_sha256((const uint8_t *)password_utf8, pw_len, u, 32, u);
		for (size_t j = 0; j < 32; j++) out32[j] ^= u[j];
	}
	return 0;
#endif
}

int vault_ct_equal(const uint8_t *a, const uint8_t *b, size_t len) {
	if (!a || !b) return 0;
	volatile uint8_t diff = 0;
	for (size_t i = 0; i < len; i++) {
		diff |= (uint8_t)(a[i] ^ b[i]);
	}
	return diff == 0;
}

static void hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len,
                      uint8_t out[HW_SHA1_LEN]) {
	uint8_t k_pad[64];
	memset(k_pad, 0, sizeof(k_pad));
	if (key_len > sizeof(k_pad)) {
		hw_sha1(key, key_len, k_pad);
	} else {
		memcpy(k_pad, key, key_len);
	}

	uint8_t inner[64 + 8];
	for (size_t i = 0; i < 64; i++) inner[i] = (uint8_t)(k_pad[i] ^ 0x36u);
	memcpy(inner + 64, msg, msg_len <= 8 ? msg_len : 8);
	uint8_t ihash[HW_SHA1_LEN];
	hw_sha1(inner, 64 + (msg_len <= 8 ? msg_len : 8), ihash);

	uint8_t outer[64 + HW_SHA1_LEN];
	for (size_t i = 0; i < 64; i++) outer[i] = (uint8_t)(k_pad[i] ^ 0x5cu);
	memcpy(outer + 64, ihash, HW_SHA1_LEN);
	hw_sha1(outer, sizeof(outer), out);
}

static const int8_t VAULT_B32_VAL[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 26, 27, 28, 29, 30, 31, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
    22, 23, 24, 25, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18,
    19, 20, 21, 22, 23, 24, 25, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static int base32_decode(const char *src, uint8_t *out, size_t out_cap, size_t *out_len) {
	if (!src || !out) return -1;
	uint32_t bits = 0;
	int nbits = 0;
	size_t j = 0;
	for (const char *p = src; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == ' ' || c == '-' || c == '\t' || c == '\r' || c == '\n' || c == '=') continue;
		int v = VAULT_B32_VAL[c];
		if (v < 0) return -1;
		bits = (bits << 5) | (uint32_t)v;
		nbits += 5;
		if (nbits >= 8) {
			nbits -= 8;
			if (j >= out_cap) return -1;
			out[j++] = (uint8_t)((bits >> nbits) & 0xffu);
		}
	}
	if (j == 0) return -1;
	if (out_len) *out_len = j;
	return 0;
}

static void base32_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap) {
	static const char alpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
	uint32_t bits = 0;
	int nbits = 0;
	size_t j = 0;
	for (size_t i = 0; i < in_len; i++) {
		bits = (bits << 8) | in[i];
		nbits += 8;
		while (nbits >= 5) {
			nbits -= 5;
			if (j + 1 < out_cap) out[j++] = alpha[(bits >> nbits) & 0x1fu];
		}
	}
	if (nbits > 0 && j + 1 < out_cap) {
		out[j++] = alpha[(bits << (5 - nbits)) & 0x1fu];
	}
	if (out_cap > 0) out[j < out_cap ? j : out_cap - 1] = '\0';
}

int vault_totp_verify(const char *base32_secret, const char *code6, int64_t now_sec, int64_t *matched_step_out) {
	if (!base32_secret || !code6) return 0;
	if (strlen(code6) != 6) return 0;
	for (int i = 0; i < 6; i++) {
		if (code6[i] < '0' || code6[i] > '9') return 0;
	}

	uint8_t key[128];
	size_t key_len = 0;
	if (base32_decode(base32_secret, key, sizeof(key), &key_len) != 0) return 0;

	int64_t step = now_sec / 30;
	int matched = 0;
	int64_t matched_step = 0;
	for (int delta = -1; delta <= 1; delta++) {
		uint64_t counter = (uint64_t)(step + delta);
		uint8_t msg[8];
		for (int i = 7; i >= 0; i--) {
			msg[i] = (uint8_t)(counter & 0xffu);
			counter >>= 8;
		}
		uint8_t mac[HW_SHA1_LEN];
		hmac_sha1(key, key_len, msg, sizeof(msg), mac);
		size_t off = (size_t)(mac[19] & 0x0fu);
		uint32_t bin = (((uint32_t)mac[off] & 0x7fu) << 24) | ((uint32_t)mac[off + 1] << 16) |
		               ((uint32_t)mac[off + 2] << 8) | (uint32_t)mac[off + 3];
		uint32_t otp = bin % 1000000u;
		char expected[6];
		uint32_t t = otp;
		for (int i = 5; i >= 0; i--) {
			expected[i] = (char)('0' + (t % 10u));
			t /= 10u;
		}
		if (vault_ct_equal((const uint8_t *)expected, (const uint8_t *)code6, 6)) {
			matched = 1;
			matched_step = step + delta;
		}
	}
	if (matched && matched_step_out) *matched_step_out = matched_step;
	return matched ? 1 : 0;
}

// ---- RS256 JWT signing & verification ---------------------------------------------------------

static int vault_jwt_sign(vault_state *st, const char *payload_json, size_t payload_len, char *out, size_t out_cap) {
	if (!st || !payload_json || !out || out_cap == 0) return -1;
#ifdef HW_HAVE_OPENSSL
	if (!st->rsa_pkey) return -1;
	// {"typ":"JWT","alg":"RS256"}
	static const char hdr_b64[] = "eyJ0eXAiOiJKV1QiLCJhbGciOiJSUzI1NiJ9";
	size_t hdr_len = sizeof(hdr_b64) - 1;

	size_t pay_b64_cap = ((payload_len + 2) / 3) * 4 + 2;
	char *signing_in = malloc(hdr_len + 1 + pay_b64_cap);
	if (!signing_in) return -1;
	memcpy(signing_in, hdr_b64, hdr_len);
	signing_in[hdr_len] = '.';
	size_t pay_b64_len =
	    vault_b64url_encode((const uint8_t *)payload_json, payload_len, signing_in + hdr_len + 1, pay_b64_cap);
	if (pay_b64_len == 0) {
		free(signing_in);
		return -1;
	}
	size_t signing_len = hdr_len + 1 + pay_b64_len;
	signing_in[signing_len] = '\0';

	uint8_t sig[1024];
	size_t sig_len = sizeof(sig);
	int ok = 0;

	EVP_MD_CTX *ctx = EVP_MD_CTX_new();
	if (ctx) {
		if (EVP_DigestSignInit(ctx, NULL, EVP_sha256(), NULL, (EVP_PKEY *)st->rsa_pkey) == 1 &&
		    EVP_DigestSignUpdate(ctx, signing_in, signing_len) == 1 && EVP_DigestSignFinal(ctx, sig, &sig_len) == 1) {
			ok = 1;
		}
		EVP_MD_CTX_free(ctx);
	}

	if (!ok) {
		free(signing_in);
		return -1;
	}

	char sig_b64[1536];
	size_t sig_b64_len = vault_b64url_encode(sig, sig_len, sig_b64, sizeof(sig_b64));
	if (sig_b64_len == 0 || signing_len + 1 + sig_b64_len + 1 > out_cap) {
		free(signing_in);
		return -1;
	}
	memcpy(out, signing_in, signing_len);
	out[signing_len] = '.';
	memcpy(out + signing_len + 1, sig_b64, sig_b64_len);
	out[signing_len + 1 + sig_b64_len] = '\0';
	free(signing_in);
	return 0;
#else
	(void)payload_len;
	return -1;
#endif
}

int vault_jwt_verify_token(vault_state *st, const char *token, vault_claims *out) {
	if (!st || !token || !out) return -1;
	memset(out, 0, sizeof(*out));
#ifdef HW_HAVE_OPENSSL
	if (!st->rsa_pkey) return -1;
	const char *dot1 = strchr(token, '.');
	if (!dot1) return -1;
	const char *dot2 = strchr(dot1 + 1, '.');
	if (!dot2 || strchr(dot2 + 1, '.') != NULL) return -1;

	size_t hdr_len = (size_t)(dot1 - token);
	size_t pay_len = (size_t)(dot2 - (dot1 + 1));
	size_t sig_b64_len = strlen(dot2 + 1);
	if (hdr_len == 0 || pay_len == 0 || sig_b64_len == 0 || hdr_len > 512 || pay_len > 16384 || sig_b64_len > 2048) {
		return -1;
	}

	uint8_t hdr_json[512];
	size_t hdr_json_len = 0;
	if (vault_b64url_decode(token, hdr_len, hdr_json, sizeof(hdr_json) - 1, &hdr_json_len) != 0) return -1;
	hdr_json[hdr_json_len] = '\0';

	char alg[32];
	if (vault_json_get_str((const char *)hdr_json, hdr_json_len, "alg", alg, sizeof(alg)) != 0 ||
	    strcmp(alg, "RS256") != 0) {
		return -1;
	}

	uint8_t sig[1024];
	size_t sig_len = 0;
	if (vault_b64url_decode(dot2 + 1, sig_b64_len, sig, sizeof(sig), &sig_len) != 0) return -1;

	size_t signing_len = (size_t)(dot2 - token);
	int verified = 0;
	EVP_MD_CTX *ctx = EVP_MD_CTX_new();
	if (ctx) {
		if (EVP_DigestVerifyInit(ctx, NULL, EVP_sha256(), NULL, (EVP_PKEY *)st->rsa_pkey) == 1 &&
		    EVP_DigestVerifyUpdate(ctx, token, signing_len) == 1 && EVP_DigestVerifyFinal(ctx, sig, sig_len) == 1) {
			verified = 1;
		}
		EVP_MD_CTX_free(ctx);
	}
	if (!verified) return -1;

	size_t pay_cap = (pay_len * 3) / 4 + 4;
	char *pay_json = malloc(pay_cap);
	if (!pay_json) return -1;
	size_t pay_json_len = 0;
	if (vault_b64url_decode(dot1 + 1, pay_len, (uint8_t *)pay_json, pay_cap - 1, &pay_json_len) != 0) {
		free(pay_json);
		return -1;
	}
	pay_json[pay_json_len] = '\0';

	char tok_typ[32] = {0};
	if (vault_json_get_str(pay_json, pay_json_len, "typ", tok_typ, sizeof(tok_typ)) == 0 &&
	    strcasecmp(tok_typ, "refresh") == 0) {
		free(pay_json);
		return -1;
	}

	if (st->domain_origin[0] != '\0') {
		char iss[320] = {0};
		if (vault_json_get_str(pay_json, pay_json_len, "iss", iss, sizeof(iss)) != 0) {
			free(pay_json);
			return -1;
		}
		size_t dom_len = strlen(st->domain_origin);
		while (dom_len > 0 && st->domain_origin[dom_len - 1] == '/') dom_len--;
		char exp_iss1[320];
		char exp_iss2[320];
		snprintf(exp_iss1, sizeof(exp_iss1), "%.*s/identity", (int)dom_len, st->domain_origin);
		snprintf(exp_iss2, sizeof(exp_iss2), "%.*s|login", (int)dom_len, st->domain_origin);
		if (strcmp(iss, exp_iss1) != 0 && strcmp(iss, exp_iss2) != 0) {
			free(pay_json);
			return -1;
		}
	}

	int64_t exp = 0;
	int64_t nbf = 0;
	if (vault_json_get_int(pay_json, pay_json_len, "exp", &exp) != 0) {
		free(pay_json);
		return -1;
	}
	char *nbf_raw = vault_json_get_raw(pay_json, pay_json_len, "nbf", NULL);
	int has_nbf = (nbf_raw != NULL);
	free(nbf_raw);
	if (has_nbf && vault_json_get_int(pay_json, pay_json_len, "nbf", &nbf) != 0) {
		free(pay_json);
		return -1;
	}

	int64_t now = (int64_t)time(NULL);
	if (exp < now - VAULT_JWT_LEEWAY_SEC) {
		free(pay_json);
		return -1;
	}
	if (has_nbf && nbf > now + VAULT_JWT_LEEWAY_SEC) {
		free(pay_json);
		return -1;
	}

	if (vault_json_get_str(pay_json, pay_json_len, "sub", out->user_uuid, sizeof(out->user_uuid)) != 0 ||
	    out->user_uuid[0] == '\0') {
		free(pay_json);
		return -1;
	}
	(void)vault_json_get_str(pay_json, pay_json_len, "email", out->email, sizeof(out->email));
	(void)vault_json_get_str(pay_json, pay_json_len, "name", out->name, sizeof(out->name));
	(void)vault_json_get_str(pay_json, pay_json_len, "sstamp", out->sstamp, sizeof(out->sstamp));
	(void)vault_json_get_str(pay_json, pay_json_len, "device", out->device_uuid, sizeof(out->device_uuid));
	(void)vault_json_get_str(pay_json, pay_json_len, "client_id", out->client_id, sizeof(out->client_id));
	out->exp = exp;
	out->nbf = nbf;
	free(pay_json);

	if (out->sstamp[0] == '\0') return -1;

	// Verify user still exists, is enabled, and security_stamp matches.
	int db_ok = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT security_stamp, enabled FROM users WHERE uuid = ?1", -1, &stmt, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, out->user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *db_stamp = col_str_or_empty(st, stmt, 0);
			int enabled = st->sql.column_int(stmt, 1);
			size_t slen = strlen(db_stamp);
			if (enabled != 0 && slen == strlen(out->sstamp) &&
			    vault_ct_equal((const uint8_t *)db_stamp, (const uint8_t *)out->sstamp, slen)) {
				db_ok = 1;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);
	return db_ok ? 0 : -1;
#else
	return -1;
#endif
}

int vault_jwt_verify_request(vault_state *st, const hw_app_http_req *req, vault_claims *out) {
	if (!st || !req || !out) return -1;
	const char *auth = vault_req_hdr(req, "Authorization");
	if (!auth) return -1;
	if (strncasecmp(auth, "Bearer ", 7) != 0) return -1;
	const char *tok = auth + 7;
	while (*tok == ' ') tok++;
	if (!*tok) return -1;
	return vault_jwt_verify_token(st, tok, out);
}

// ---- Profile & UserDecryptionOptions JSON builders --------------------------------------------

static int vault_append_account_keys_json(hw_buf *out, const char *priv, const char *pub) {
	if (!priv || !*priv) {
		return buf_puts(out, "null");
	}
	if (buf_puts(out, "{\"publicKeyEncryptionKeyPair\":{") != 0 ||
	    vault_json_kv_str(out, "wrappedPrivateKey", priv, 0) != 0 ||
	    vault_json_kv_str_or_null(out, "publicKey", pub, 1) != 0 ||
	    vault_json_kv_str_or_null(out, "signedPublicKey", NULL, 1) != 0 ||
	    vault_json_kv_str(out, "object", "publicKeyEncryptionKeyPair", 1) != 0 ||
	    buf_puts(out, "},\"securityState\":null,\"signatureKeyPair\":null,\"object\":\"privateKeys\"}") != 0) {
		return -1;
	}
	return 0;
}

int vault_build_profile_json(vault_state *st, const char *user_uuid, hw_buf *out) {
	if (!st || !user_uuid || !out) return -1;
	int rc = -1;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql =
	    "SELECT uuid, name, email, akey, private_key, public_key, security_stamp, avatar_color, created_at, "
	    "password_hint, (SELECT COUNT(*) FROM twofactor WHERE user_uuid = users.uuid AND enabled != 0) "
	    "FROM users WHERE uuid = ?1";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *uuid = col_str_or_empty(st, stmt, 0);
			const char *name = col_str_or_empty(st, stmt, 1);
			const char *email = col_str_or_empty(st, stmt, 2);
			const char *akey = col_str_or_empty(st, stmt, 3);
			const char *priv = col_str_or_null(st, stmt, 4);
			const char *pub = col_str_or_null(st, stmt, 5);
			const char *sstamp = col_str_or_empty(st, stmt, 6);
			const char *avatar = col_str_or_null(st, stmt, 7);
			const char *created_raw = col_str_or_empty(st, stmt, 8);
			const char *hint = col_str_or_null(st, stmt, 9);
			int tf_enabled = st->sql.column_int(stmt, 10) > 0 ? 1 : 0;

			char created_iso[40];
			vault_sqlite_to_iso8601(created_raw, created_iso);

			if (hw_buf_append_u8(out, '{') == 0 && vault_json_kv_int(out, "_status", 0, 0) == 0 &&
			    vault_json_kv_str(out, "id", uuid, 1) == 0 && vault_json_kv_str(out, "name", name, 1) == 0 &&
			    vault_json_kv_str(out, "email", email, 1) == 0 && vault_json_kv_bool(out, "emailVerified", 1, 1) == 0 &&
			    vault_json_kv_bool(out, "premium", 1, 1) == 0 &&
			    vault_json_kv_bool(out, "premiumFromOrganization", 0, 1) == 0 &&
			    vault_json_kv_str_or_null(out, "masterPasswordHint", hint, 1) == 0 &&
			    vault_json_kv_str(out, "culture", "en-US", 1) == 0 &&
			    vault_json_kv_bool(out, "twoFactorEnabled", tf_enabled, 1) == 0 &&
			    vault_json_kv_str(out, "key", akey, 1) == 0 &&
			    vault_json_kv_str_or_null(out, "privateKey", priv, 1) == 0 && buf_puts(out, ",\"accountKeys\":") == 0 &&
			    vault_append_account_keys_json(out, priv, pub) == 0 &&
			    vault_json_kv_str(out, "securityStamp", sstamp, 1) == 0 && buf_puts(out, ",\"organizations\":[") == 0 &&
			    vault_org_append_profile_orgs_locked(st, user_uuid, out) == 0 &&
			    buf_puts(out, "],\"organizationsNew\":[],\"providers\":[],\"providerOrganizations\":[]") == 0 &&
			    vault_json_kv_bool(out, "forcePasswordReset", 0, 1) == 0 &&
			    vault_json_kv_str_or_null(out, "avatarColor", avatar, 1) == 0 &&
			    vault_json_kv_bool(out, "usesKeyConnector", 0, 1) == 0 &&
			    vault_json_kv_str(out, "creationDate", created_iso, 1) == 0 &&
			    vault_json_kv_str(out, "object", "profile", 1) == 0 && hw_buf_append_u8(out, '}') == 0) {
				rc = 0;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);
	return rc;
}

int vault_build_user_decryption_json(vault_state *st, const char *user_uuid, hw_buf *out) {
	if (!st || !user_uuid || !out) return -1;
	int rc = -1;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql =
	    "SELECT email, akey, client_kdf_type, client_kdf_iter, client_kdf_memory, client_kdf_parallelism, "
	    "CASE WHEN length(password_hash) > 0 THEN 1 ELSE 0 END "
	    "FROM users WHERE uuid = ?1";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			char email_lower[256];
			str_trim_lower(col_str_or_empty(st, stmt, 0), email_lower, sizeof(email_lower));
			const char *akey = col_str_or_empty(st, stmt, 1);
			int kdf_type = st->sql.column_int(stmt, 2);
			int kdf_iter = st->sql.column_int(stmt, 3);
			int mem_null = st->sql.column_type(stmt, 4) == HW_SQLITE_NULL;
			int64_t kdf_mem = mem_null ? 0 : st->sql.column_int64(stmt, 4);
			int par_null = st->sql.column_type(stmt, 5) == HW_SQLITE_NULL;
			int64_t kdf_par = par_null ? 0 : st->sql.column_int64(stmt, 5);
			int has_mp = st->sql.column_int(stmt, 6) != 0 ? 1 : 0;

			int ok_dec = (hw_buf_append_u8(out, '{') == 0 &&
			              vault_json_kv_bool(out, "hasMasterPassword", has_mp, 0) == 0);
			if (ok_dec && has_mp) {
				ok_dec = (buf_puts(out, ",\"masterPasswordUnlock\":{\"kdf\":{") == 0 &&
				          vault_json_kv_int(out, "kdfType", kdf_type, 0) == 0 &&
				          vault_json_kv_int(out, "iterations", kdf_iter, 1) == 0 &&
				          json_kv_int_or_null(out, "memory", mem_null, kdf_mem, 1) == 0 &&
				          json_kv_int_or_null(out, "parallelism", par_null, kdf_par, 1) == 0 &&
				          hw_buf_append_u8(out, '}') == 0 &&
				          vault_json_kv_str(out, "masterKeyEncryptedUserKey", akey, 1) == 0 &&
				          vault_json_kv_str(out, "masterKeyWrappedUserKey", akey, 1) == 0 &&
				          vault_json_kv_str(out, "salt", email_lower, 1) == 0 &&
				          vault_json_kv_str_or_null(out, "containedKeyId", NULL, 1) == 0 &&
				          hw_buf_append_u8(out, '}') == 0);
			} else if (ok_dec) {
				ok_dec = (buf_puts(out, ",\"masterPasswordUnlock\":null") == 0);
			}
			if (ok_dec && vault_json_kv_str(out, "object", "userDecryptionOptions", 1) == 0 &&
			    hw_buf_append_u8(out, '}') == 0) {
				rc = 0;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);
	return rc;
}

// ---- Password verification & form URL decoding ------------------------------------------------

int vault_verify_user_password(vault_state *st, const char *user_uuid, const char *pw_hash_in) {
	if (!st || !user_uuid || !pw_hash_in) return 0;
	uint8_t db_hash[64];
	uint8_t db_salt[128];
	size_t hash_len = 0;
	size_t salt_len = 0;
	uint32_t iters = 0;
	int found = 0;

	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT password_hash, salt, password_iterations FROM users WHERE uuid = ?1", -1,
	                       &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const void *hb = st->sql.column_blob(stmt, 0);
			int hl = st->sql.column_bytes(stmt, 0);
			const void *sb = st->sql.column_blob(stmt, 1);
			int sl = st->sql.column_bytes(stmt, 1);
			int it = st->sql.column_int(stmt, 2);
			if (hb && sb && hl == 32 && sl > 0 && (size_t)sl <= sizeof(db_salt) && it > 0) {
				memcpy(db_hash, hb, 32);
				memcpy(db_salt, sb, (size_t)sl);
				hash_len = 32;
				salt_len = (size_t)sl;
				iters = (uint32_t)it;
				found = 1;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!found || hash_len != 32) return 0;
	uint8_t derived[32];
	if (vault_pbkdf2_sha256(pw_hash_in, strlen(pw_hash_in), db_salt, salt_len, iters, derived) != 0) return 0;
	return vault_ct_equal(derived, db_hash, 32);
}

static int hex_digit(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static size_t url_decode(const char *src, size_t src_len, char *dst, size_t dst_cap) {
	if (!dst || dst_cap == 0) return 0;
	size_t j = 0;
	for (size_t i = 0; i < src_len && j + 1 < dst_cap; i++) {
		if (src[i] == '+') {
			dst[j++] = ' ';
		} else if (src[i] == '%' && i + 2 < src_len) {
			int hi = hex_digit(src[i + 1]);
			int lo = hex_digit(src[i + 2]);
			if (hi >= 0 && lo >= 0) {
				dst[j++] = (char)((hi << 4) | lo);
				i += 2;
			} else {
				dst[j++] = src[i];
			}
		} else {
			dst[j++] = src[i];
		}
	}
	dst[j] = '\0';
	return j;
}

static int form_get_field(const char *body, size_t body_len, const char *key, char *out, size_t out_cap) {
	if (!body || !key || !out || out_cap == 0) return -1;
	size_t pos = 0;
	while (pos <= body_len) {
		size_t amp = pos;
		while (amp < body_len && body[amp] != '&') amp++;
		size_t eq = pos;
		while (eq < amp && body[eq] != '=') eq++;

		char kbuf[128];
		url_decode(body + pos, eq - pos, kbuf, sizeof(kbuf));
		if (strcasecmp(kbuf, key) == 0) {
			if (eq < amp) {
				url_decode(body + eq + 1, amp - (eq + 1), out, out_cap);
			} else {
				out[0] = '\0';
			}
			return 0;
		}
		if (amp >= body_len) break;
		pos = amp + 1;
	}
	return -1;
}

// ---- Token minting helper ---------------------------------------------------------------------

typedef struct user_token_row {
	char uuid[64];
	char email[256];
	char name[256];
	char akey[1024];
	char private_key[8192];
	int has_private_key;
	char public_key[4096];
	int has_public_key;
	char sstamp[64];
	int kdf_type;
	int kdf_iter;
	int mem_null;
	int64_t kdf_mem;
	int par_null;
	int64_t kdf_par;
} user_token_row;

static int load_user_token_row(vault_state *st, const char *user_uuid, user_token_row *u) {
	memset(u, 0, sizeof(*u));
	int found = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql = "SELECT uuid, email, name, akey, private_key, public_key, security_stamp, client_kdf_type, "
	                  "client_kdf_iter, client_kdf_memory, client_kdf_parallelism FROM users "
	                  "WHERE uuid = ?1 AND enabled != 0";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			snprintf(u->uuid, sizeof(u->uuid), "%s", col_str_or_empty(st, stmt, 0));
			snprintf(u->email, sizeof(u->email), "%s", col_str_or_empty(st, stmt, 1));
			snprintf(u->name, sizeof(u->name), "%s", col_str_or_empty(st, stmt, 2));
			snprintf(u->akey, sizeof(u->akey), "%s", col_str_or_empty(st, stmt, 3));
			const char *pk = col_str_or_null(st, stmt, 4);
			if (pk) {
				u->has_private_key = 1;
				snprintf(u->private_key, sizeof(u->private_key), "%s", pk);
			}
			const char *pub = col_str_or_null(st, stmt, 5);
			if (pub) {
				u->has_public_key = 1;
				snprintf(u->public_key, sizeof(u->public_key), "%s", pub);
			}
			snprintf(u->sstamp, sizeof(u->sstamp), "%s", col_str_or_empty(st, stmt, 6));
			u->kdf_type = st->sql.column_int(stmt, 7);
			u->kdf_iter = st->sql.column_int(stmt, 8);
			u->mem_null = st->sql.column_type(stmt, 9) == HW_SQLITE_NULL;
			u->kdf_mem = u->mem_null ? 0 : st->sql.column_int64(stmt, 9);
			u->par_null = st->sql.column_type(stmt, 10) == HW_SQLITE_NULL;
			u->kdf_par = u->par_null ? 0 : st->sql.column_int64(stmt, 10);
			found = 1;
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);
	return found ? 0 : -1;
}

static int mint_token_pair_and_respond(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                       const user_token_row *u, const char *device_uuid, const char *device_name,
                                       int device_type, const char *client_id, int issue_refresh,
                                       const char *pre_rotated_refresh, const char *tf_remember_tok,
                                       const hw_buf *prf_json) {
	char origin[256];
	vault_req_origin(st, req, origin);
	char iss[300];
	snprintf(iss, sizeof(iss), "%s/identity", origin);

	int64_t now = (int64_t)time(NULL);
	int64_t access_exp = now + VAULT_ACCESS_TTL_SEC;
	const char *scope_arr = issue_refresh ? ",\"scope\":[\"api\",\"offline_access\"],\"amr\":[\"Application\"]"
	                                      : ",\"scope\":[\"api\"],\"amr\":[\"Application\"]";
	const char *scope_str = issue_refresh ? "api offline_access" : "api";

	hw_buf apay;
	hw_buf_init(&apay);
	if (hw_buf_append_u8(&apay, '{') != 0 || vault_json_kv_int(&apay, "nbf", now, 0) != 0 ||
	    vault_json_kv_int(&apay, "exp", access_exp, 1) != 0 || vault_json_kv_str(&apay, "iss", iss, 1) != 0 ||
	    vault_json_kv_str(&apay, "sub", u->uuid, 1) != 0 || vault_json_kv_bool(&apay, "premium", 1, 1) != 0 ||
	    vault_json_kv_str(&apay, "name", u->name, 1) != 0 || vault_json_kv_str(&apay, "email", u->email, 1) != 0 ||
	    vault_json_kv_bool(&apay, "email_verified", 1, 1) != 0 ||
	    vault_json_kv_str(&apay, "sstamp", u->sstamp, 1) != 0 ||
	    vault_json_kv_str(&apay, "device", device_uuid, 1) != 0 || buf_puts(&apay, scope_arr) != 0 ||
	    vault_json_kv_str(&apay, "client_id", client_id, 1) != 0 || hw_buf_append_u8(&apay, '}') != 0) {
		hw_buf_free(&apay);
		return vault_resp_err(resp, 500, "Failed to build access JWT");
	}

	char access_jwt[4096];
	if (vault_jwt_sign(st, (const char *)hw_buf_head(&apay), hw_buf_avail(&apay), access_jwt, sizeof(access_jwt)) !=
	    0) {
		hw_buf_free(&apay);
		return vault_resp_err(resp, 500, "Failed to sign access JWT");
	}
	hw_buf_free(&apay);

	char refresh_tok[64] = {0};
	if (issue_refresh) {
		if (pre_rotated_refresh && *pre_rotated_refresh) {
			snprintf(refresh_tok, sizeof(refresh_tok), "%s", pre_rotated_refresh);
		} else {
			// Vaultwarden 1.37.1 uses a 32-byte random opaque base64url refresh_token stored in devices.refresh_token.
			uint8_t refresh_raw[32];
			if (vault_random_bytes(refresh_raw, sizeof(refresh_raw)) != 0) {
				return vault_resp_err(resp, 500, "Failed to generate refresh token");
			}
			if (vault_b64url_encode(refresh_raw, sizeof(refresh_raw), refresh_tok, sizeof(refresh_tok)) == 0) {
				return vault_resp_err(resp, 500, "Failed to encode refresh token");
			}

			// Upsert device row with the new refresh token (and optional twofactor_remember token).
			char now_ts[32];
			vault_now_sqlite(now_ts);
			int dev_saved = 0;
			int set_rem = (tf_remember_tok && *tf_remember_tok) ? 1 : 0;
			pthread_mutex_lock(&st->db_mu);
			sqlite3_stmt *stmt = NULL;
			const char *upsert_sql =
			    set_rem ? "INSERT INTO devices (uuid, created_at, updated_at, user_uuid, name, atype, refresh_token, "
			              "twofactor_remember) "
			              "VALUES (?1, ?2, ?2, ?3, ?4, ?5, ?6, ?7) "
			              "ON CONFLICT(uuid, user_uuid) DO UPDATE SET "
			              "updated_at = excluded.updated_at, name = excluded.name, atype = excluded.atype, "
			              "refresh_token = excluded.refresh_token, twofactor_remember = excluded.twofactor_remember"
			            : "INSERT INTO devices (uuid, created_at, updated_at, user_uuid, name, atype, refresh_token) "
			              "VALUES (?1, ?2, ?2, ?3, ?4, ?5, ?6) "
			              "ON CONFLICT(uuid, user_uuid) DO UPDATE SET "
			              "updated_at = excluded.updated_at, name = excluded.name, atype = excluded.atype, "
			              "refresh_token = excluded.refresh_token";
			if (st->sql.prepare_v2(st->db, upsert_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, device_uuid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 2, now_ts, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 3, u->uuid, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 4, device_name && *device_name ? device_name : "Unknown", -1,
				                  HW_SQLITE_TRANSIENT);
				st->sql.bind_int(stmt, 5, device_type);
				st->sql.bind_text(stmt, 6, refresh_tok, -1, HW_SQLITE_TRANSIENT);
				if (set_rem) {
					st->sql.bind_text(stmt, 7, tf_remember_tok, -1, HW_SQLITE_TRANSIENT);
				}
				if (st->sql.step(stmt) == HW_SQLITE_DONE) dev_saved = 1;
				st->sql.finalize(stmt);
			}
			pthread_mutex_unlock(&st->db_mu);
			if (!dev_saved) {
				return vault_resp_err(resp, 500, "Failed to persist device session");
			}
		}
	}

	hw_buf dec;
	hw_buf_init(&dec);
	if (vault_build_user_decryption_json(st, u->uuid, &dec) != 0) {
		hw_buf_free(&dec);
		return vault_resp_err(resp, 500, "Failed to build decryption options");
	}

	hw_buf out;
	hw_buf_init(&out);
	int rc = -1;
	int ok = (hw_buf_append_u8(&out, '{') == 0 && vault_json_kv_str(&out, "access_token", access_jwt, 0) == 0 &&
	          vault_json_kv_int(&out, "expires_in", VAULT_ACCESS_TTL_SEC, 1) == 0 &&
	          vault_json_kv_str(&out, "token_type", "Bearer", 1) == 0);
	if (ok && issue_refresh) {
		ok = (vault_json_kv_str(&out, "refresh_token", refresh_tok, 1) == 0);
	}
	if (ok && tf_remember_tok && *tf_remember_tok) {
		ok = (vault_json_kv_str(&out, "TwoFactorToken", tf_remember_tok, 1) == 0);
	}
	if (ok && vault_json_kv_str(&out, "Key", u->akey, 1) == 0 &&
	    vault_json_kv_str_or_null(&out, "PrivateKey", u->has_private_key ? u->private_key : NULL, 1) == 0 &&
	    vault_json_kv_int(&out, "Kdf", u->kdf_type, 1) == 0 &&
	    vault_json_kv_int(&out, "KdfIterations", u->kdf_iter, 1) == 0 &&
	    json_kv_int_or_null(&out, "KdfMemory", u->mem_null, u->kdf_mem, 1) == 0 &&
	    json_kv_int_or_null(&out, "KdfParallelism", u->par_null, u->kdf_par, 1) == 0 &&
	    vault_json_kv_bool(&out, "ForcePasswordReset", 0, 1) == 0 &&
	    vault_json_kv_bool(&out, "ResetMasterPassword", 0, 1) == 0 &&
	    buf_puts(&out, ",\"MasterPasswordPolicy\":{\"Object\":\"masterPasswordPolicy\"}") == 0 &&
	    vault_json_kv_str(&out, "scope", scope_str, 1) == 0 && buf_puts(&out, ",\"AccountKeys\":") == 0 &&
	    vault_append_account_keys_json(&out, u->has_private_key ? u->private_key : NULL,
	                                   u->has_public_key ? u->public_key : NULL) == 0 &&
	    buf_puts(&out, ",\"UserDecryptionOptions\":") == 0) {
		const char *dec_ptr = (const char *)hw_buf_head(&dec);
		size_t dec_len = hw_buf_avail(&dec);
		int dec_ok = 0;
		if (prf_json && hw_buf_avail(prf_json) > 0 && dec_len > 1 && dec_ptr[dec_len - 1] == '}') {
			dec_ok = (hw_buf_append(&out, dec_ptr, dec_len - 1) == 0 &&
			          buf_puts(&out, ",\"webAuthnPrfOption\":") == 0 &&
			          hw_buf_append(&out, hw_buf_head(prf_json), hw_buf_avail(prf_json)) == 0 &&
			          buf_puts(&out, ",\"WebAuthnPrfOption\":") == 0 &&
			          hw_buf_append(&out, hw_buf_head(prf_json), hw_buf_avail(prf_json)) == 0 &&
			          hw_buf_append_u8(&out, '}') == 0);
		} else {
			dec_ok = (hw_buf_append(&out, dec_ptr, dec_len) == 0);
		}
		if (dec_ok && hw_buf_append_u8(&out, '}') == 0) {
			rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
		}
	}
	hw_buf_free(&dec);
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

// ---- Individual endpoint handlers -------------------------------------------------------------

static int handle_config(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char origin[256];
	vault_req_origin(st, req, origin);

	char api_url[300], id_url[300], notif_url[300], icons_url[300];
	snprintf(api_url, sizeof(api_url), "%s/api", origin);
	snprintf(id_url, sizeof(id_url), "%s/identity", origin);
	snprintf(notif_url, sizeof(notif_url), "%s/notifications", origin);
	snprintf(icons_url, sizeof(icons_url), "%s/icons", origin);

	char inv_code[128] = {0};
	int reg_disabled = st->disable_registration ? 1 : 0;
	if (reg_disabled && vault_invite_extract_cookie(req, inv_code) == 0 &&
	    vault_invite_peek_valid(st, inv_code, NULL, NULL) == 0) {
		reg_disabled = 0;
	}

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append_u8(&b, '{') != 0 || vault_json_kv_str(&b, "version", "2026.6.0", 0) != 0 ||
	    vault_json_kv_str(&b, "gitHash", "holywisp", 1) != 0 || buf_puts(&b, ",\"server\":{") != 0 ||
	    vault_json_kv_str(&b, "name", "holyWisp Vault", 0) != 0 || vault_json_kv_str(&b, "url", origin, 1) != 0 ||
	    buf_puts(&b, "},\"environment\":{") != 0 || vault_json_kv_str(&b, "vault", origin, 0) != 0 ||
	    vault_json_kv_str(&b, "api", api_url, 1) != 0 || vault_json_kv_str(&b, "identity", id_url, 1) != 0 ||
	    vault_json_kv_str(&b, "notifications", notif_url, 1) != 0 ||
	    vault_json_kv_str(&b, "icons", icons_url, 1) != 0 || vault_json_kv_str(&b, "sso", "", 1) != 0 ||
	    buf_puts(&b, "},\"settings\":{") != 0 ||
	    vault_json_kv_bool(&b, "disableUserRegistration", reg_disabled, 0) != 0 ||
	    vault_json_kv_bool(&b, "suppressOnboardingInterstitials", 1, 1) != 0 ||
	    buf_puts(&b, "},\"push\":{\"pushTechnology\":0,\"vapidPublicKey\":null}"
	                 ",\"featureStates\":{\"fido2-vault-credentials\":true,"
	                 "\"ssh-key-vault-item\":true,\"ssh-agent\":true}") != 0 ||
	    vault_json_kv_str(&b, "object", "config", 1) != 0 || hw_buf_append_u8(&b, '}') != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc == 0 ? 1 : -1;
}

static int handle_prelogin(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char email_raw[256] = {0};
	char email[256] = {0};
	if (req->body && req->body_len > 0) {
		(void)vault_json_get_str((const char *)req->body, req->body_len, "email", email_raw, sizeof(email_raw));
		str_trim_lower(email_raw, email, sizeof(email));
	}

	int kdf_type = 0;
	int kdf_iter = (int)VAULT_SERVER_KDF_ITER;
	int mem_null = 1;
	int64_t kdf_mem = 0;
	int par_null = 1;
	int64_t kdf_par = 0;

	if (email[0] != '\0') {
		pthread_mutex_lock(&st->db_mu);
		sqlite3_stmt *stmt = NULL;
		const char *sql = "SELECT client_kdf_type, client_kdf_iter, client_kdf_memory, client_kdf_parallelism "
		                  "FROM users WHERE lower(email) = ?1";
		if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, email, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_ROW) {
				kdf_type = st->sql.column_int(stmt, 0);
				kdf_iter = st->sql.column_int(stmt, 1);
				mem_null = st->sql.column_type(stmt, 2) == HW_SQLITE_NULL;
				if (!mem_null) kdf_mem = st->sql.column_int64(stmt, 2);
				par_null = st->sql.column_type(stmt, 3) == HW_SQLITE_NULL;
				if (!par_null) kdf_par = st->sql.column_int64(stmt, 3);
			}
			st->sql.finalize(stmt);
		}
		pthread_mutex_unlock(&st->db_mu);
	}

	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append_u8(&b, '{') != 0 || vault_json_kv_int(&b, "kdf", kdf_type, 0) != 0 ||
	    vault_json_kv_int(&b, "kdfIterations", kdf_iter, 1) != 0 ||
	    json_kv_int_or_null(&b, "kdfMemory", mem_null, kdf_mem, 1) != 0 ||
	    json_kv_int_or_null(&b, "kdfParallelism", par_null, kdf_par, 1) != 0 ||
	    buf_puts(&b, ",\"kdfSettings\":{") != 0 || vault_json_kv_int(&b, "kdfType", kdf_type, 0) != 0 ||
	    vault_json_kv_int(&b, "iterations", kdf_iter, 1) != 0 ||
	    json_kv_int_or_null(&b, "memory", mem_null, kdf_mem, 1) != 0 ||
	    json_kv_int_or_null(&b, "parallelism", par_null, kdf_par, 1) != 0 || buf_puts(&b, "},\"salt\":null}") != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc == 0 ? 1 : -1;
}

static int handle_connect_token(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0) {
		const char *msg = "{\"error\":\"invalid_request\"}";
		vault_resp_json(resp, 400, msg, strlen(msg));
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char grant_type[64] = {0};
	if (form_get_field(body, body_len, "grant_type", grant_type, sizeof(grant_type)) != 0) {
		const char *msg = "{\"error\":\"unsupported_grant_type\"}";
		vault_resp_json(resp, 400, msg, strlen(msg));
		return 1;
	}

	if (strcmp(grant_type, "password") == 0) {
		char username_raw[256] = {0};
		char email[256] = {0};
		char password[512] = {0};
		char device_uuid[64] = {0};
		char device_name[128] = {0};
		char device_type_s[16] = {0};
		char client_id[64] = {0};
		char tf_provider[32] = {0};
		char tf_token[8192] = {0};
		char tf_remember_s[16] = {0};

		if (form_get_field(body, body_len, "username", username_raw, sizeof(username_raw)) != 0 ||
		    form_get_field(body, body_len, "password", password, sizeof(password)) != 0) {
			const char *msg = "{\"error\":\"invalid_grant\",\"error_description\":\"invalid_username_or_password\"}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}
		str_trim_lower(username_raw, email, sizeof(email));

		char ip_key[128];
		char em_key[128];
		format_rl_ip(req, ip_key);
		snprintf(em_key, sizeof(em_key), "em:%.120s", email);
		int retry_after = 0;
		if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
		    vault_auth_rate_check(st, em_key, 0, &retry_after) != 0) {
			return vault_resp_rate_limited(resp, retry_after);
		}

		if (form_get_field(body, body_len, "deviceIdentifier", device_uuid, sizeof(device_uuid)) != 0 ||
		    device_uuid[0] == '\0') {
			vault_uuid_v4(device_uuid);
		}
		if (form_get_field(body, body_len, "deviceName", device_name, sizeof(device_name)) != 0 ||
		    device_name[0] == '\0') {
			snprintf(device_name, sizeof(device_name), "Unknown");
		}
		int device_type = 14;
		if (form_get_field(body, body_len, "deviceType", device_type_s, sizeof(device_type_s)) == 0 &&
		    device_type_s[0] != '\0') {
			device_type = (int)strtol(device_type_s, NULL, 10);
		}
		if (form_get_field(body, body_len, "client_id", client_id, sizeof(client_id)) != 0 || client_id[0] == '\0') {
			snprintf(client_id, sizeof(client_id), "web");
		}
		(void)form_get_field(body, body_len, "twoFactorProvider", tf_provider, sizeof(tf_provider));
		(void)form_get_field(body, body_len, "twoFactorToken", tf_token, sizeof(tf_token));
		(void)form_get_field(body, body_len, "twoFactorRemember", tf_remember_s, sizeof(tf_remember_s));
		int tf_remember = (strcmp(tf_remember_s, "1") == 0 || strcasecmp(tf_remember_s, "true") == 0);

		char user_uuid[64] = {0};
		pthread_mutex_lock(&st->db_mu);
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT uuid FROM users WHERE lower(email) = ?1 AND enabled != 0", -1, &stmt,
		                       NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, email, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_ROW) {
				snprintf(user_uuid, sizeof(user_uuid), "%s", col_str_or_empty(st, stmt, 0));
			}
			st->sql.finalize(stmt);
		}
		pthread_mutex_unlock(&st->db_mu);

		int pw_ok = 0;
		if (user_uuid[0] != '\0') {
			pw_ok = vault_verify_user_password(st, user_uuid, password);
		} else {
			// Run a dummy PBKDF2 derivation so nonexistent or disabled emails match the timing of a real check.
			static const uint8_t dummy_salt[32] = "holywisp-vault-dummy-salt-00000";
			uint8_t dummy_out[32];
			(void)vault_pbkdf2_sha256(password, strlen(password), dummy_salt, sizeof(dummy_salt), VAULT_SERVER_KDF_ITER,
			                          dummy_out);
		}
		if (!pw_ok) {
			(void)vault_auth_rate_check(st, ip_key, 1, NULL);
			(void)vault_auth_rate_check(st, em_key, 1, NULL);
			const char *msg =
			    "{\"error\":\"invalid_grant\",\"error_description\":\"invalid_username_or_password\","
			    "\"ErrorModel\":{\"Message\":\"Username or password is incorrect. Try again.\",\"Object\":\"error\"}}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}

		// Check all enabled twofactor methods so unsupported 2FA fails closed.
		char totp_secret[256] = {0};
		int has_any_2fa = 0;
		int has_totp = 0;
		int has_webauthn_2fa = 0;
		int tf_query_ok = 0;
		pthread_mutex_lock(&st->db_mu);
		stmt = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT atype, data FROM twofactor WHERE user_uuid = ?1 AND enabled != 0", -1,
		                       &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
			int step_rc = HW_SQLITE_DONE;
			while ((step_rc = st->sql.step(stmt)) == HW_SQLITE_ROW) {
				has_any_2fa = 1;
				int atype = st->sql.column_int(stmt, 0);
				if (atype == 0) {
					snprintf(totp_secret, sizeof(totp_secret), "%s", col_str_or_empty(st, stmt, 1));
					has_totp = 1;
				} else if (atype == 7) {
					has_webauthn_2fa = 1;
				}
			}
			if (step_rc == HW_SQLITE_DONE) tf_query_ok = 1;
			st->sql.finalize(stmt);
		}
		pthread_mutex_unlock(&st->db_mu);
		if (!tf_query_ok) {
			vault_resp_err(resp, 500, "Failed to check two-factor state.");
			return 1;
		}

		char new_tf_rem[64] = {0};
		if (has_any_2fa) {
			int tf_ok = 0;
			if (strcmp(tf_provider, "5") == 0 && tf_token[0] != '\0') {
				char db_rem[128] = {0};
				pthread_mutex_lock(&st->db_mu);
				stmt = NULL;
				if (st->sql.prepare_v2(st->db,
				                       "SELECT twofactor_remember FROM devices WHERE uuid = ?1 AND user_uuid = ?2", -1,
				                       &stmt, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(stmt, 1, device_uuid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 2, user_uuid, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(stmt) == HW_SQLITE_ROW) {
						const char *r = col_str_or_null(st, stmt, 0);
						if (r && *r) snprintf(db_rem, sizeof(db_rem), "%s", r);
					}
					st->sql.finalize(stmt);
				}
				pthread_mutex_unlock(&st->db_mu);
				size_t rlen = strlen(db_rem);
				if (rlen > 0 && rlen == strlen(tf_token) &&
				    vault_ct_equal((const uint8_t *)db_rem, (const uint8_t *)tf_token, rlen)) {
					tf_ok = 1;
				}
			} else if (has_totp && strcmp(tf_provider, "0") == 0 && tf_token[0] != '\0') {
				int64_t matched_step = 0;
				if (vault_totp_verify(totp_secret, tf_token, (int64_t)time(NULL), &matched_step)) {
					pthread_mutex_lock(&st->db_mu);
					stmt = NULL;
					const char *upd_sql = "UPDATE twofactor SET last_used = ?1 "
					                      "WHERE user_uuid = ?2 AND atype = 0 AND enabled != 0 AND last_used < ?1";
					if (st->sql.prepare_v2(st->db, upd_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
						st->sql.bind_int64(stmt, 1, matched_step);
						st->sql.bind_text(stmt, 2, user_uuid, -1, HW_SQLITE_TRANSIENT);
						if (st->sql.step(stmt) == HW_SQLITE_DONE && st->sql.changes(st->db) == 1) {
							tf_ok = 1;
						}
						st->sql.finalize(stmt);
					}
					pthread_mutex_unlock(&st->db_mu);
				}
			} else if (has_webauthn_2fa && strcmp(tf_provider, "7") == 0 && tf_token[0] != '\0') {
				if (vault_webauthn_verify_2fa(st, req, user_uuid, tf_token) == 0) {
					tf_ok = 1;
				}
			}
			if (!tf_ok) {
				if (tf_token[0] != '\0') {
					(void)vault_auth_rate_check(st, ip_key, 1, NULL);
					(void)vault_auth_rate_check(st, em_key, 1, NULL);
				}
				hw_buf wa2fa_chal;
				hw_buf_init(&wa2fa_chal);
				int have_wa2fa_chal = 0;
				if (has_webauthn_2fa && vault_webauthn_build_2fa_challenge(st, req, user_uuid, &wa2fa_chal) == 0 &&
				    hw_buf_avail(&wa2fa_chal) > 0) {
					have_wa2fa_chal = 1;
				}
				if (has_totp || have_wa2fa_chal) {
					hw_buf tf_resp;
					hw_buf_init(&tf_resp);
					int tf_ok_buf =
					    (buf_puts(&tf_resp,
					              "{\"error\":\"invalid_grant\",\"error_description\":\"Two factor required.\","
					              "\"TwoFactorProviders\":[") == 0);
					int first_p = 1;
					if (tf_ok_buf && has_totp) {
						tf_ok_buf = (buf_puts(&tf_resp, "\"0\"") == 0);
						first_p = 0;
					}
					if (tf_ok_buf && have_wa2fa_chal) {
						if (!first_p) tf_ok_buf = (hw_buf_append_u8(&tf_resp, ',') == 0);
						if (tf_ok_buf) tf_ok_buf = (buf_puts(&tf_resp, "\"7\"") == 0);
					}
					if (tf_ok_buf) tf_ok_buf = (buf_puts(&tf_resp, "],\"TwoFactorProviders2\":{") == 0);
					first_p = 1;
					if (tf_ok_buf && has_totp) {
						tf_ok_buf = (buf_puts(&tf_resp, "\"0\":null") == 0);
						first_p = 0;
					}
					if (tf_ok_buf && have_wa2fa_chal) {
						if (!first_p) tf_ok_buf = (hw_buf_append_u8(&tf_resp, ',') == 0);
						if (tf_ok_buf) {
							tf_ok_buf = (buf_puts(&tf_resp, "\"7\":") == 0 &&
							             hw_buf_append(&tf_resp, hw_buf_head(&wa2fa_chal), hw_buf_avail(&wa2fa_chal)) ==
							                 0);
						}
					}
					if (tf_ok_buf) tf_ok_buf = (buf_puts(&tf_resp, "}}") == 0);
					if (tf_ok_buf) {
						vault_resp_json(resp, 400, (const char *)hw_buf_head(&tf_resp), hw_buf_avail(&tf_resp));
					} else {
						const char *msg =
						    "{\"error\":\"invalid_grant\",\"error_description\":\"Two factor required.\"}";
						vault_resp_json(resp, 400, msg, strlen(msg));
					}
					hw_buf_free(&tf_resp);
				} else {
					const char *msg = "{\"error\":\"invalid_grant\",\"error_description\":\"Two factor required.\"}";
					vault_resp_json(resp, 400, msg, strlen(msg));
				}
				hw_buf_free(&wa2fa_chal);
				return 1;
			}
			if (tf_remember) {
				uint8_t rem_raw[32];
				if (vault_random_bytes(rem_raw, sizeof(rem_raw)) != 0 ||
				    vault_b64url_encode(rem_raw, sizeof(rem_raw), new_tf_rem, sizeof(new_tf_rem)) == 0) {
					vault_resp_err(resp, 500, "Failed to generate two-factor remember token.");
					return 1;
				}
			}
		}

		(void)vault_auth_rate_check(st, em_key, -1, NULL);

		user_token_row u;
		if (load_user_token_row(st, user_uuid, &u) != 0) {
			const char *msg = "{\"error\":\"invalid_grant\"}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}
		return mint_token_pair_and_respond(st, req, resp, &u, device_uuid, device_name, device_type, client_id, 1, NULL,
		                                   new_tf_rem[0] ? new_tf_rem : NULL, NULL);
	}

	if (strcmp(grant_type, "webauthn") == 0) {
		char ip_key[128];
		format_rl_ip(req, ip_key);
		int retry_after = 0;
		if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0) {
			return vault_resp_rate_limited(resp, retry_after);
		}

		char wa_token[128] = {0};
		char device_uuid[64] = {0};
		char device_name[128] = {0};
		char device_type_s[16] = {0};
		char client_id[64] = {0};

		size_t wa_resp_cap = body_len + 1;
		char *wa_resp = malloc(wa_resp_cap);
		if (!wa_resp) {
			vault_resp_err(resp, 500, "Out of memory");
			return 1;
		}
		wa_resp[0] = '\0';

		int has_tok = (form_get_field(body, body_len, "token", wa_token, sizeof(wa_token)) == 0 && wa_token[0] != '\0');
		int has_resp = (form_get_field(body, body_len, "deviceResponse", wa_resp, wa_resp_cap) == 0 &&
		                wa_resp[0] != '\0');
		if (!has_tok || !has_resp) {
			free(wa_resp);
			(void)vault_auth_rate_check(st, ip_key, 1, NULL);
			const char *msg = "{\"error\":\"invalid_grant\",\"error_description\":\"invalid_credential\","
			                  "\"ErrorModel\":{\"Message\":\"Invalid WebAuthn login request.\",\"Object\":\"error\"}}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}

		if (form_get_field(body, body_len, "deviceIdentifier", device_uuid, sizeof(device_uuid)) != 0 ||
		    device_uuid[0] == '\0') {
			vault_uuid_v4(device_uuid);
		}
		if (form_get_field(body, body_len, "deviceName", device_name, sizeof(device_name)) != 0 ||
		    device_name[0] == '\0') {
			snprintf(device_name, sizeof(device_name), "Unknown");
		}
		int device_type = 14;
		if (form_get_field(body, body_len, "deviceType", device_type_s, sizeof(device_type_s)) == 0 &&
		    device_type_s[0] != '\0') {
			device_type = (int)strtol(device_type_s, NULL, 10);
		}
		if (form_get_field(body, body_len, "client_id", client_id, sizeof(client_id)) != 0 || client_id[0] == '\0') {
			snprintf(client_id, sizeof(client_id), "web");
		}

		char user_uuid[64] = {0};
		char wa_err[256] = {0};
		hw_buf prf_json;
		hw_buf_init(&prf_json);
		int wa_rc = vault_webauthn_assert_login(st, req, wa_token, wa_resp, user_uuid, &prf_json, wa_err,
		                                        sizeof(wa_err));
		free(wa_resp);
		if (wa_rc != 0 || user_uuid[0] == '\0') {
			hw_buf_free(&prf_json);
			(void)vault_auth_rate_check(st, ip_key, 1, NULL);
			hw_buf err_buf;
			hw_buf_init(&err_buf);
			const char *em = wa_err[0] ? wa_err : "WebAuthn authentication failed.";
			if (buf_puts(
			        &err_buf,
			        "{\"error\":\"invalid_grant\",\"error_description\":\"invalid_credential\",\"ErrorModel\":{") ==
			        0 &&
			    vault_json_kv_str(&err_buf, "Message", em, 0) == 0 &&
			    vault_json_kv_str(&err_buf, "Object", "error", 1) == 0 && buf_puts(&err_buf, "}}") == 0) {
				vault_resp_json(resp, 400, (const char *)hw_buf_head(&err_buf), hw_buf_avail(&err_buf));
			} else {
				const char *msg = "{\"error\":\"invalid_grant\",\"error_description\":\"invalid_credential\"}";
				vault_resp_json(resp, 400, msg, strlen(msg));
			}
			hw_buf_free(&err_buf);
			return 1;
		}

		user_token_row u;
		if (load_user_token_row(st, user_uuid, &u) != 0) {
			hw_buf_free(&prf_json);
			const char *msg = "{\"error\":\"invalid_grant\",\"error_description\":\"invalid_credential\","
			                  "\"ErrorModel\":{\"Message\":\"User not found or disabled.\",\"Object\":\"error\"}}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}
		int rc = mint_token_pair_and_respond(st, req, resp, &u, device_uuid, device_name, device_type, client_id, 1,
		                                     NULL, NULL, hw_buf_avail(&prf_json) > 0 ? &prf_json : NULL);
		hw_buf_free(&prf_json);
		return rc;
	}

	if (strcmp(grant_type, "refresh_token") == 0) {
		char refresh_tok[4096] = {0};
		if (form_get_field(body, body_len, "refresh_token", refresh_tok, sizeof(refresh_tok)) != 0 ||
		    refresh_tok[0] == '\0') {
			const char *msg = "{\"error\":\"invalid_grant\"}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}

		uint8_t new_ref_raw[32];
		char new_refresh_tok[64] = {0};
		if (vault_random_bytes(new_ref_raw, sizeof(new_ref_raw)) != 0 ||
		    vault_b64url_encode(new_ref_raw, sizeof(new_ref_raw), new_refresh_tok, sizeof(new_refresh_tok)) == 0) {
			return vault_resp_err(resp, 500, "Failed to generate refresh token");
		}
		char now_ts[32];
		vault_now_sqlite(now_ts);

		char dev_uuid[64] = {0};
		char dev_user_uuid[64] = {0};
		char dev_name[128] = {0};
		int dev_type = 14;
		int rotated = 0;

		pthread_mutex_lock(&st->db_mu);
		if (st->sql.exec(st->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == HW_SQLITE_OK) {
			int dev_found = 0;
			sqlite3_stmt *stmt = NULL;
			const char *sql = "SELECT uuid, user_uuid, name, atype FROM devices WHERE refresh_token = ?1";
			if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, refresh_tok, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) == HW_SQLITE_ROW) {
					snprintf(dev_uuid, sizeof(dev_uuid), "%s", col_str_or_empty(st, stmt, 0));
					snprintf(dev_user_uuid, sizeof(dev_user_uuid), "%s", col_str_or_empty(st, stmt, 1));
					snprintf(dev_name, sizeof(dev_name), "%s", col_str_or_empty(st, stmt, 2));
					dev_type = st->sql.column_int(stmt, 3);
					dev_found = 1;
				}
				st->sql.finalize(stmt);
			}

			int user_enabled = 0;
			if (dev_found && dev_user_uuid[0] != '\0') {
				stmt = NULL;
				if (st->sql.prepare_v2(st->db, "SELECT 1 FROM users WHERE uuid = ?1 AND enabled != 0", -1, &stmt,
				                       NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(stmt, 1, dev_user_uuid, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(stmt) == HW_SQLITE_ROW) user_enabled = 1;
					st->sql.finalize(stmt);
				}
			}

			if (user_enabled) {
				stmt = NULL;
				const char *upd_sql = "UPDATE devices SET refresh_token = ?1, updated_at = ?2 "
				                      "WHERE uuid = ?3 AND user_uuid = ?4 AND refresh_token = ?5";
				if (st->sql.prepare_v2(st->db, upd_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
					st->sql.bind_text(stmt, 1, new_refresh_tok, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 2, now_ts, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 3, dev_uuid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 4, dev_user_uuid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 5, refresh_tok, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(stmt) == HW_SQLITE_DONE && st->sql.changes(st->db) == 1) {
						rotated = 1;
					}
					st->sql.finalize(stmt);
				}
			}

			if (rotated) {
				if (st->sql.exec(st->db, "COMMIT;", NULL, NULL, NULL) != HW_SQLITE_OK) {
					rotated = 0;
					(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
				}
			} else {
				(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
			}
		}
		pthread_mutex_unlock(&st->db_mu);

		if (!rotated) {
			const char *msg = "{\"error\":\"invalid_grant\"}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}

		user_token_row u;
		if (load_user_token_row(st, dev_user_uuid, &u) != 0) {
			const char *msg = "{\"error\":\"invalid_grant\"}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}
		char cid[64] = {0};
		if (form_get_field(body, body_len, "client_id", cid, sizeof(cid)) != 0 || cid[0] == '\0') {
			snprintf(cid, sizeof(cid), "web");
		}
		return mint_token_pair_and_respond(st, req, resp, &u, dev_uuid, dev_name, dev_type, cid, 1, new_refresh_tok,
		                                   NULL, NULL);
	}

	if (strcmp(grant_type, "client_credentials") == 0) {
		char client_id[128] = {0};
		char client_secret[256] = {0};
		char device_uuid[64] = {0};
		char device_name[128] = {0};
		char device_type_s[16] = {0};

		if (form_get_field(body, body_len, "client_id", client_id, sizeof(client_id)) != 0 ||
		    form_get_field(body, body_len, "client_secret", client_secret, sizeof(client_secret)) != 0 ||
		    strncmp(client_id, "user.", 5) != 0 || client_id[5] == '\0' || client_secret[0] == '\0') {
			const char *msg = "{\"error\":\"invalid_client\"}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}

		char ip_key[128];
		char api_rl_key[128];
		format_rl_ip(req, ip_key);
		snprintf(api_rl_key, sizeof(api_rl_key), "api:%.120s", client_id);
		int retry_after = 0;
		if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
		    vault_auth_rate_check(st, api_rl_key, 0, &retry_after) != 0) {
			return vault_resp_rate_limited(resp, retry_after);
		}

		const char *user_uuid = client_id + 5;
		char db_api_key[256] = {0};
		pthread_mutex_lock(&st->db_mu);
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT api_key FROM users WHERE uuid = ?1 AND enabled != 0", -1, &stmt, NULL) ==
		    HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_ROW) {
				const char *ak = col_str_or_null(st, stmt, 0);
				if (ak && *ak) snprintf(db_api_key, sizeof(db_api_key), "%s", ak);
			}
			st->sql.finalize(stmt);
		}
		pthread_mutex_unlock(&st->db_mu);

		size_t ak_len = strlen(db_api_key);
		if (ak_len == 0 || ak_len != strlen(client_secret) ||
		    !vault_ct_equal((const uint8_t *)db_api_key, (const uint8_t *)client_secret, ak_len)) {
			(void)vault_auth_rate_check(st, ip_key, 1, NULL);
			(void)vault_auth_rate_check(st, api_rl_key, 1, NULL);
			const char *msg = "{\"error\":\"invalid_client\"}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}

		(void)vault_auth_rate_check(st, api_rl_key, -1, NULL);

		if (form_get_field(body, body_len, "deviceIdentifier", device_uuid, sizeof(device_uuid)) != 0 ||
		    device_uuid[0] == '\0') {
			vault_uuid_v4(device_uuid);
		}
		if (form_get_field(body, body_len, "deviceName", device_name, sizeof(device_name)) != 0 ||
		    device_name[0] == '\0') {
			snprintf(device_name, sizeof(device_name), "CLI");
		}
		int device_type = 14;
		if (form_get_field(body, body_len, "deviceType", device_type_s, sizeof(device_type_s)) == 0 &&
		    device_type_s[0] != '\0') {
			device_type = (int)strtol(device_type_s, NULL, 10);
		}

		user_token_row u;
		if (load_user_token_row(st, user_uuid, &u) != 0) {
			const char *msg = "{\"error\":\"invalid_client\"}";
			vault_resp_json(resp, 400, msg, strlen(msg));
			return 1;
		}
		return mint_token_pair_and_respond(st, req, resp, &u, device_uuid, device_name, device_type, client_id, 0, NULL,
		                                   NULL, NULL);
	}

	const char *msg = "{\"error\":\"unsupported_grant_type\"}";
	vault_resp_json(resp, 400, msg, strlen(msg));
	return 1;
}

static int handle_register(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Empty registration body.");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char inv_code[128] = {0};
	int using_invite = 0;
	if (vault_invite_extract_cookie(req, inv_code) != 0) {
		(void)vault_json_get_str(body, body_len, "inviteCode", inv_code, sizeof(inv_code));
	}
	if (st->disable_registration) {
		if (!inv_code[0] || vault_invite_peek_valid(st, inv_code, NULL, NULL) != 0) {
			vault_resp_err(resp, 400, "Registration not allowed.");
			return 1;
		}
		using_invite = 1;
	} else if (inv_code[0] && vault_invite_peek_valid(st, inv_code, NULL, NULL) == 0) {
		using_invite = 1;
	}

	char email_raw[256] = {0};
	char email[256] = {0};
	char name[256] = {0};
	char pw_hash_in[512] = {0};
	char pw_hint[256] = {0};
	char akey[1024] = {0};
	char pub_key[4096] = {0};
	char priv_key[8192] = {0};
	int has_hint = 0;
	int has_pub = 0;
	int has_priv = 0;

	if (vault_json_get_str(body, body_len, "email", email_raw, sizeof(email_raw)) != 0) {
		vault_resp_err(resp, 400, "Email is required.");
		return 1;
	}
	str_trim_lower(email_raw, email, sizeof(email));
	if (email[0] == '\0' || strchr(email, '@') == NULL) {
		vault_resp_err(resp, 400, "Invalid email address.");
		return 1;
	}
	if (vault_json_get_str(body, body_len, "masterPasswordHash", pw_hash_in, sizeof(pw_hash_in)) != 0 ||
	    pw_hash_in[0] == '\0') {
		vault_resp_err(resp, 400, "Master password hash is required.");
		return 1;
	}
	if (vault_json_get_str(body, body_len, "key", akey, sizeof(akey)) != 0 &&
	    vault_json_get_str(body, body_len, "userSymmetricKey", akey, sizeof(akey)) != 0) {
		vault_resp_err(resp, 400, "Encryption key is required.");
		return 1;
	}
	(void)vault_json_get_str(body, body_len, "name", name, sizeof(name));
	if (vault_json_get_str(body, body_len, "masterPasswordHint", pw_hint, sizeof(pw_hint)) == 0 && pw_hint[0] != '\0') {
		has_hint = 1;
	}

	size_t keys_len = 0;
	char *keys_raw = vault_json_get_raw(body, body_len, "keys", &keys_len);
	if (!keys_raw) keys_raw = vault_json_get_raw(body, body_len, "userAsymmetricKeys", &keys_len);
	if (keys_raw) {
		if (vault_json_get_str(keys_raw, keys_len, "publicKey", pub_key, sizeof(pub_key)) == 0 && pub_key[0] != '\0') {
			has_pub = 1;
		}
		if (vault_json_get_str(keys_raw, keys_len, "encryptedPrivateKey", priv_key, sizeof(priv_key)) == 0 &&
		    priv_key[0] != '\0') {
			has_priv = 1;
		}
		free(keys_raw);
	}

	int64_t kdf_type = 0;
	int64_t kdf_iter = (int64_t)VAULT_SERVER_KDF_ITER;
	int64_t kdf_mem = 0;
	int64_t kdf_par = 0;
	(void)vault_json_get_int(body, body_len, "kdf", &kdf_type);
	int has_iter = vault_json_get_int(body, body_len, "kdfIterations", &kdf_iter) == 0;
	int has_mem = vault_json_get_int(body, body_len, "kdfMemory", &kdf_mem) == 0;
	int has_par = vault_json_get_int(body, body_len, "kdfParallelism", &kdf_par) == 0;
	if (kdf_type == 0) {
		if (!has_iter) kdf_iter = (int64_t)VAULT_SERVER_KDF_ITER;
		if (kdf_iter < 100000 || kdf_iter > 2000000) {
			vault_resp_err(resp, 400, "Invalid PBKDF2 iterations.");
			return 1;
		}
		has_mem = 0;
		has_par = 0;
	} else if (kdf_type == 1) {
		if (!has_iter || kdf_iter < 2 || kdf_iter > 10 || !has_mem || kdf_mem < 15 || kdf_mem > 1024 || !has_par ||
		    kdf_par < 1 || kdf_par > 16) {
			vault_resp_err(resp, 400, "Invalid Argon2id KDF parameters.");
			return 1;
		}
	} else {
		vault_resp_err(resp, 400, "Unsupported KDF type.");
		return 1;
	}

	uint8_t salt[64];
	if (vault_random_bytes(salt, sizeof(salt)) != 0) {
		vault_resp_err(resp, 500, "Failed to generate salt.");
		return 1;
	}
	uint8_t pw_hash[32];
	if (vault_pbkdf2_sha256(pw_hash_in, strlen(pw_hash_in), salt, sizeof(salt), VAULT_SERVER_KDF_ITER, pw_hash) != 0) {
		vault_resp_err(resp, 500, "Failed to hash password.");
		return 1;
	}

	char uuid[37];
	char sstamp[37];
	char now_ts[32];
	vault_uuid_v4(uuid);
	vault_uuid_v4(sstamp);
	vault_now_sqlite(now_ts);

	int dup = 0;
	int inv_bad = 0;
	int inserted = 0;
	pthread_mutex_lock(&st->db_mu);
	int in_tx = (st->sql.exec(st->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == HW_SQLITE_OK);
	sqlite3_stmt *chk = NULL;
	if (in_tx &&
	    st->sql.prepare_v2(st->db, "SELECT 1 FROM users WHERE lower(email) = ?1", -1, &chk, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(chk, 1, email, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(chk) == HW_SQLITE_ROW) dup = 1;
		st->sql.finalize(chk);
	}
	if (in_tx && !dup && using_invite) {
		char inv_name[256] = {0};
		if (vault_invite_consume_locked(st, inv_code, inv_name) != 0) {
			inv_bad = 1;
		} else if (name[0] == '\0' && inv_name[0] != '\0') {
			snprintf(name, sizeof(name), "%s", inv_name);
		}
	}
	if (in_tx && !dup && !inv_bad) {
		sqlite3_stmt *ins = NULL;
		const char *ins_sql =
		    "INSERT INTO users (uuid, created_at, updated_at, email, name, password_hash, salt, "
		    "password_iterations, password_hint, akey, private_key, public_key, security_stamp, "
		    "equivalent_domains, excluded_globals, client_kdf_type, client_kdf_iter, "
		    "client_kdf_memory, client_kdf_parallelism, enabled) "
		    "VALUES (?1, ?2, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, '[]', '[]', ?13, ?14, ?15, ?16, 1)";
		if (st->sql.prepare_v2(st->db, ins_sql, -1, &ins, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(ins, 1, uuid, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(ins, 2, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(ins, 3, email, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(ins, 4, name, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_blob(ins, 5, pw_hash, sizeof(pw_hash), HW_SQLITE_TRANSIENT);
			st->sql.bind_blob(ins, 6, salt, sizeof(salt), HW_SQLITE_TRANSIENT);
			st->sql.bind_int(ins, 7, (int)VAULT_SERVER_KDF_ITER);
			if (has_hint) {
				st->sql.bind_text(ins, 8, pw_hint, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(ins, 8);
			}
			st->sql.bind_text(ins, 9, akey, -1, HW_SQLITE_TRANSIENT);
			if (has_priv) {
				st->sql.bind_text(ins, 10, priv_key, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(ins, 10);
			}
			if (has_pub) {
				st->sql.bind_text(ins, 11, pub_key, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(ins, 11);
			}
			st->sql.bind_text(ins, 12, sstamp, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_int(ins, 13, (int)kdf_type);
			st->sql.bind_int(ins, 14, (int)kdf_iter);
			if (has_mem) {
				st->sql.bind_int64(ins, 15, kdf_mem);
			} else {
				st->sql.bind_null(ins, 15);
			}
			if (has_par) {
				st->sql.bind_int64(ins, 16, kdf_par);
			} else {
				st->sql.bind_null(ins, 16);
			}
			if (st->sql.step(ins) == HW_SQLITE_DONE) inserted = 1;
			st->sql.finalize(ins);
		}
	}
	if (in_tx) {
		if (inserted) {
			if (st->sql.exec(st->db, "COMMIT", NULL, NULL, NULL) != HW_SQLITE_OK) {
				inserted = 0;
				(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
			}
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (dup) {
		vault_resp_err(resp, 400, "User already exists.");
		return 1;
	}
	if (inv_bad) {
		vault_resp_err(resp, 400, "Invite code is invalid or has already been used.");
		return 1;
	}
	if (!inserted) {
		vault_resp_err(resp, 500, "Failed to create user.");
		return 1;
	}
	if (using_invite && resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE,
		         "Set-Cookie: hw_vault_invite=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0");
	}
	static const char ok_json[] = "{\"captchaBypassToken\":\"\"}";
	vault_resp_json(resp, 200, ok_json, sizeof(ok_json) - 1);
	return 1;
}

static int handle_register_send_verification(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Empty request body.");
		return 1;
	}
	char inv_code[128] = {0};
	int has_invite = 0;
	if (vault_invite_extract_cookie(req, inv_code) != 0) {
		(void)vault_json_get_str((const char *)req->body, req->body_len, "inviteCode", inv_code, sizeof(inv_code));
	}
	if (inv_code[0] && vault_invite_peek_valid(st, inv_code, NULL, NULL) == 0) {
		has_invite = 1;
	}
	if (st->disable_registration && !has_invite) {
		vault_resp_err(resp, 400, "Registration not allowed.");
		return 1;
	}
	char email_raw[256] = {0};
	char email[256] = {0};
	char name_in[256] = {0};
	if (vault_json_get_str((const char *)req->body, req->body_len, "email", email_raw, sizeof(email_raw)) != 0) {
		vault_resp_err(resp, 400, "Email is required.");
		return 1;
	}
	(void)vault_json_get_str((const char *)req->body, req->body_len, "name", name_in, sizeof(name_in));
	if (has_invite && name_in[0] != '\0') {
		(void)vault_invite_update_name(st, inv_code, name_in);
	}
	str_trim_lower(email_raw, email, sizeof(email));
	if (email[0] == '\0' || strchr(email, '@') == NULL) {
		vault_resp_err(resp, 400, "Invalid email address.");
		return 1;
	}
	int dup = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *chk = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT 1 FROM users WHERE lower(email) = ?1", -1, &chk, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(chk, 1, email, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(chk) == HW_SQLITE_ROW) dup = 1;
		st->sql.finalize(chk);
	}
	pthread_mutex_unlock(&st->db_mu);
	if (dup) {
		vault_resp_err(resp, 400, "User already exists.");
		return 1;
	}

	// Return a direct verification token string so Web Vault 2026.x proceeds immediately
	// to the master-password step without requiring outbound SMTP.
	uint8_t rnd[24];
	if (vault_random_bytes(rnd, sizeof(rnd)) != 0) {
		vault_resp_err(resp, 500, "Failed to generate verification token.");
		return 1;
	}
	char tok[48];
	(void)vault_b64url_encode(rnd, sizeof(rnd), tok, sizeof(tok));
	char json[64];
	int n = snprintf(json, sizeof(json), "\"%s\"", tok);
	if (n < 0 || (size_t)n >= sizeof(json)) return -1;
	return vault_resp_json(resp, 200, json, (size_t)n) == 0 ? 1 : -1;
}

static int handle_register_email_clicked(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	char inv_code[128] = {0};
	int has_invite = (vault_invite_extract_cookie(req, inv_code) == 0 &&
	                  vault_invite_peek_valid(st, inv_code, NULL, NULL) == 0);
	if (st->disable_registration && !has_invite) {
		vault_resp_err(resp, 400, "Registration not allowed.");
		return 1;
	}
	return vault_resp_json(resp, 200, "null", 4) == 0 ? 1 : -1;
}

static int handle_profile(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}

	if (strcmp(req->method, "PUT") == 0 || strcmp(req->method, "POST") == 0) {
		char name[256] = {0};
		char avatar[64] = {0};
		int has_name = 0;
		int has_avatar = 0;
		int avatar_clear = 0;
		if (req->body && req->body_len > 0) {
			const char *body = (const char *)req->body;
			has_name = vault_json_get_str(body, req->body_len, "name", name, sizeof(name)) == 0;
			size_t av_raw_len = 0;
			char *av_raw = vault_json_get_raw(body, req->body_len, "avatarColor", &av_raw_len);
			if (av_raw) {
				has_avatar = 1;
				if ((av_raw_len == 4 && memcmp(av_raw, "null", 4) == 0) ||
				    (av_raw_len == 2 && memcmp(av_raw, "\"\"", 2) == 0)) {
					avatar_clear = 1;
				} else if (vault_json_get_str(body, req->body_len, "avatarColor", avatar, sizeof(avatar)) != 0 ||
				           avatar[0] == '\0') {
					avatar_clear = 1;
				}
				free(av_raw);
			}
		}
		char now_ts[32];
		vault_now_sqlite(now_ts);
		int updated = 0;
		pthread_mutex_lock(&st->db_mu);
		sqlite3_stmt *stmt = NULL;
		const char *sql = has_avatar ? "UPDATE users SET name = COALESCE(?1, name), avatar_color = ?2, "
		                               "updated_at = ?3 WHERE uuid = ?4"
		                             : "UPDATE users SET name = COALESCE(?1, name), updated_at = ?2 WHERE uuid = ?3";
		if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			if (has_name) {
				st->sql.bind_text(stmt, 1, name, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(stmt, 1);
			}
			if (has_avatar) {
				if (avatar_clear) {
					st->sql.bind_null(stmt, 2);
				} else {
					st->sql.bind_text(stmt, 2, avatar, -1, HW_SQLITE_TRANSIENT);
				}
				st->sql.bind_text(stmt, 3, now_ts, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 4, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_text(stmt, 2, now_ts, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 3, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			}
			if (st->sql.step(stmt) == HW_SQLITE_DONE) updated = 1;
			st->sql.finalize(stmt);
		}
		pthread_mutex_unlock(&st->db_mu);
		if (!updated) {
			vault_resp_err(resp, 500, "Failed to update profile");
			return 1;
		}
		vault_ws_notify_user(st, claims.user_uuid, claims.device_uuid, VAULT_UPD_SYNC_SETTINGS, NULL);
	}

	hw_buf out;
	hw_buf_init(&out);
	if (vault_build_profile_json(st, claims.user_uuid, &out) != 0) {
		hw_buf_free(&out);
		vault_resp_err(resp, 404, "User not found");
		return 1;
	}
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_accounts_avatar(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}

	char avatar[64] = {0};
	int avatar_clear = 1;
	if (req->body && req->body_len > 0) {
		const char *body = (const char *)req->body;
		size_t av_raw_len = 0;
		char *av_raw = vault_json_get_raw(body, req->body_len, "avatarColor", &av_raw_len);
		if (av_raw) {
			if (!(av_raw_len == 4 && memcmp(av_raw, "null", 4) == 0) &&
			    !(av_raw_len == 2 && memcmp(av_raw, "\"\"", 2) == 0) &&
			    vault_json_get_str(body, req->body_len, "avatarColor", avatar, sizeof(avatar)) == 0 &&
			    avatar[0] != '\0') {
				avatar_clear = 0;
			}
			free(av_raw);
		}
	}

	char now_ts[32];
	vault_now_sqlite(now_ts);
	int updated = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "UPDATE users SET avatar_color = ?1, updated_at = ?2 WHERE uuid = ?3", -1, &stmt,
	                       NULL) == HW_SQLITE_OK) {
		if (avatar_clear) {
			st->sql.bind_null(stmt, 1);
		} else {
			st->sql.bind_text(stmt, 1, avatar, -1, HW_SQLITE_TRANSIENT);
		}
		st->sql.bind_text(stmt, 2, now_ts, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 3, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) updated = 1;
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);
	if (!updated) {
		vault_resp_err(resp, 500, "Failed to update avatar");
		return 1;
	}
	vault_ws_notify_user(st, claims.user_uuid, claims.device_uuid, VAULT_UPD_SYNC_SETTINGS, NULL);

	hw_buf out;
	hw_buf_init(&out);
	if (vault_build_profile_json(st, claims.user_uuid, &out) != 0) {
		hw_buf_free(&out);
		vault_resp_err(resp, 404, "User not found");
		return 1;
	}
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_revision_date(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}

	char updated_at[40] = {0};
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT updated_at FROM users WHERE uuid = ?1", -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			snprintf(updated_at, sizeof(updated_at), "%s", col_str_or_empty(st, stmt, 0));
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	int64_t ms = vault_sqlite_to_epoch_ms(updated_at);
	char num[32];
	int n = snprintf(num, sizeof(num), "%" PRId64, ms);
	vault_resp_json(resp, 200, num, n > 0 ? (size_t)n : 1);
	return 1;
}

static int handle_keys(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}

	if (strcmp(req->method, "GET") == 0) {
		hw_buf out;
		hw_buf_init(&out);
		int ok = 0;
		pthread_mutex_lock(&st->db_mu);
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT public_key, private_key FROM users WHERE uuid = ?1", -1, &stmt, NULL) ==
		    HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_ROW) {
				const char *pub = col_str_or_null(st, stmt, 0);
				const char *priv = col_str_or_null(st, stmt, 1);
				if (hw_buf_append_u8(&out, '{') == 0 && vault_json_kv_str_or_null(&out, "publicKey", pub, 0) == 0 &&
				    vault_json_kv_str_or_null(&out, "privateKey", priv, 1) == 0 && hw_buf_append_u8(&out, '}') == 0) {
					ok = 1;
				}
			}
			st->sql.finalize(stmt);
		}
		pthread_mutex_unlock(&st->db_mu);
		if (!ok) {
			hw_buf_free(&out);
			vault_resp_err(resp, 404, "User not found");
			return 1;
		}
		vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
		hw_buf_free(&out);
		return 1;
	}

	// POST /api/accounts/keys
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Missing keys payload");
		return 1;
	}
	char pub_key[4096] = {0};
	char priv_key[8192] = {0};
	if (vault_json_get_str((const char *)req->body, req->body_len, "publicKey", pub_key, sizeof(pub_key)) != 0 ||
	    vault_json_get_str((const char *)req->body, req->body_len, "encryptedPrivateKey", priv_key, sizeof(priv_key)) !=
	        0) {
		vault_resp_err(resp, 400, "publicKey and encryptedPrivateKey are required");
		return 1;
	}

	char now_ts[32];
	vault_now_sqlite(now_ts);
	int chk_ok = 0;
	int already_set = 0;
	int updated = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *chk = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT public_key, private_key FROM users WHERE uuid = ?1", -1, &chk, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(chk, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		int rc = st->sql.step(chk);
		if (rc == HW_SQLITE_ROW) {
			chk_ok = 1;
			const char *existing_pub = col_str_or_null(st, chk, 0);
			const char *existing_priv = col_str_or_null(st, chk, 1);
			if (existing_pub && *existing_pub && existing_priv && *existing_priv) {
				already_set = 1;
			}
		} else if (rc == HW_SQLITE_DONE) {
			chk_ok = 1;
		}
		st->sql.finalize(chk);
	}
	if (chk_ok && !already_set) {
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db,
		                       "UPDATE users SET public_key = ?1, private_key = ?2, updated_at = ?3 WHERE uuid = ?4",
		                       -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, pub_key, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, priv_key, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 3, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 4, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_DONE) updated = 1;
			st->sql.finalize(stmt);
		}
	}
	pthread_mutex_unlock(&st->db_mu);
	if (already_set) {
		vault_resp_err(resp, 400, "Keys are already set.");
		return 1;
	}
	if (!chk_ok || !updated) {
		vault_resp_err(resp, 500, "Failed to save keys.");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (vault_build_profile_json(st, claims.user_uuid, &out) != 0) {
		hw_buf_free(&out);
		vault_resp_err(resp, 500, "Failed to build profile");
		return 1;
	}
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_twofactor_list(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (buf_puts(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}

	int first = 1;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT atype, enabled FROM twofactor WHERE user_uuid = ?1", -1, &stmt, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			int atype = st->sql.column_int(stmt, 0);
			int enabled = st->sql.column_int(stmt, 1) != 0 ? 1 : 0;
			if (!first) (void)hw_buf_append_u8(&out, ',');
			first = 0;
			(void)hw_buf_append_u8(&out, '{');
			(void)vault_json_kv_bool(&out, "enabled", enabled, 0);
			(void)vault_json_kv_int(&out, "type", atype, 1);
			(void)vault_json_kv_str(&out, "object", "twoFactorProvider", 1);
			(void)hw_buf_append_u8(&out, '}');
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	(void)buf_puts(&out, "],\"continuationToken\":null,\"object\":\"list\"}");
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_twofactor_get_auth(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char ip_key[128];
	char u_key[128];
	format_rl_ip(req, ip_key);
	snprintf(u_key, sizeof(u_key), "u:%.120s", claims.user_uuid);
	int retry_after = 0;
	if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
	    vault_auth_rate_check(st, u_key, 0, &retry_after) != 0) {
		return vault_resp_rate_limited(resp, retry_after);
	}

	char pw[512] = {0};
	if (!req->body || req->body_len == 0 ||
	    vault_json_get_str((const char *)req->body, req->body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, pw)) {
		(void)vault_auth_rate_check(st, ip_key, 1, NULL);
		(void)vault_auth_rate_check(st, u_key, 1, NULL);
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}
	(void)vault_auth_rate_check(st, u_key, -1, NULL);

	char key[128] = {0};
	int enabled = 0;
	int found = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT data, enabled FROM twofactor WHERE user_uuid = ?1 AND atype = 0", -1, &stmt,
	                       NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			snprintf(key, sizeof(key), "%s", col_str_or_empty(st, stmt, 0));
			enabled = st->sql.column_int(stmt, 1) != 0 ? 1 : 0;
			found = 1;
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!found || key[0] == '\0') {
		uint8_t raw[20];
		if (vault_random_bytes(raw, sizeof(raw)) != 0) {
			vault_resp_err(resp, 500, "Failed to generate TOTP secret.");
			return 1;
		}
		base32_encode(raw, sizeof(raw), key, sizeof(key));
		enabled = 0;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (hw_buf_append_u8(&out, '{') != 0 || vault_json_kv_bool(&out, "enabled", enabled, 0) != 0 ||
	    vault_json_kv_str(&out, "key", key, 1) != 0 ||
	    vault_json_kv_str(&out, "object", "twoFactorAuthenticator", 1) != 0 || hw_buf_append_u8(&out, '}') != 0) {
		hw_buf_free(&out);
		return -1;
	}
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_twofactor_put_auth(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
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

	char pw[512] = {0};
	char key[128] = {0};
	char token[32] = {0};
	if (vault_json_get_str(body, body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, pw)) {
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}
	if (vault_json_get_str(body, body_len, "key", key, sizeof(key)) != 0 ||
	    vault_json_get_str(body, body_len, "token", token, sizeof(token)) != 0) {
		vault_resp_err(resp, 400, "key and token are required.");
		return 1;
	}
	uint8_t decoded_key[128];
	size_t decoded_len = 0;
	if (base32_decode(key, decoded_key, sizeof(decoded_key), &decoded_len) != 0 || decoded_len < 20) {
		vault_resp_err(resp, 400, "TOTP secret must be at least 20 bytes.");
		return 1;
	}
	int64_t matched_step = 0;
	if (!vault_totp_verify(key, token, (int64_t)time(NULL), &matched_step)) {
		vault_resp_err(resp, 400, "Invalid TOTP code.");
		return 1;
	}

	char tf_uuid[37];
	char now_ts[32];
	char new_recover[33];
	vault_uuid_v4(tf_uuid);
	vault_now_sqlite(now_ts);
	if (gen_random_chars(new_recover, 32, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != 0) {
		vault_resp_err(resp, 500, "Failed to generate recovery code.");
		return 1;
	}

	int saved = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql = "INSERT INTO twofactor (uuid, user_uuid, atype, enabled, data, last_used) "
	                  "VALUES (?1, ?2, 0, 1, ?3, ?4) "
	                  "ON CONFLICT(user_uuid, atype) DO UPDATE SET enabled = 1, data = excluded.data, "
	                  "last_used = excluded.last_used";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, tf_uuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 2, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 3, key, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_int64(stmt, 4, matched_step);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) saved = 1;
		st->sql.finalize(stmt);
	}
	if (saved) {
		saved = 0;
		stmt = NULL;
		const char *upd_user = "UPDATE users SET updated_at = ?1, "
		                       "totp_recover = COALESCE(NULLIF(totp_recover, ''), ?2) WHERE uuid = ?3";
		if (st->sql.prepare_v2(st->db, upd_user, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, new_recover, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 3, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_DONE) saved = 1;
			st->sql.finalize(stmt);
		}
	}
	pthread_mutex_unlock(&st->db_mu);
	if (!saved) {
		vault_resp_err(resp, 500, "Failed to save two-factor settings.");
		return 1;
	}
	vault_ws_notify_user(st, claims.user_uuid, claims.device_uuid, VAULT_UPD_SYNC_SETTINGS, NULL);

	hw_buf out;
	hw_buf_init(&out);
	if (hw_buf_append_u8(&out, '{') != 0 || vault_json_kv_bool(&out, "enabled", 1, 0) != 0 ||
	    vault_json_kv_str(&out, "key", key, 1) != 0 ||
	    vault_json_kv_str(&out, "object", "twoFactorAuthenticator", 1) != 0 || hw_buf_append_u8(&out, '}') != 0) {
		hw_buf_free(&out);
		return -1;
	}
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_twofactor_disable(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char ip_key[128];
	char u_key[128];
	format_rl_ip(req, ip_key);
	snprintf(u_key, sizeof(u_key), "u:%.120s", claims.user_uuid);
	int retry_after = 0;
	if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
	    vault_auth_rate_check(st, u_key, 0, &retry_after) != 0) {
		return vault_resp_rate_limited(resp, retry_after);
	}
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Missing request body.");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char pw[512] = {0};
	int64_t atype = 0;
	if (vault_json_get_str(body, body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, pw)) {
		(void)vault_auth_rate_check(st, ip_key, 1, NULL);
		(void)vault_auth_rate_check(st, u_key, 1, NULL);
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}
	(void)vault_auth_rate_check(st, u_key, -1, NULL);
	(void)vault_json_get_int(body, body_len, "type", &atype);

	char now_ts[32];
	vault_now_sqlite(now_ts);
	int saved = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "DELETE FROM twofactor WHERE user_uuid = ?1 AND atype = ?2", -1, &stmt, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_int(stmt, 2, (int)atype);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) saved = 1;
		st->sql.finalize(stmt);
	}
	if (saved && atype == 7) {
		stmt = NULL;
		if (st->sql.prepare_v2(st->db, "DELETE FROM hw_webauthn_2fa WHERE user_uuid = ?1", -1, &stmt, NULL) ==
		    HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) != HW_SQLITE_DONE) saved = 0;
			st->sql.finalize(stmt);
		} else {
			saved = 0;
		}
	}
	int remaining_2fa = 0;
	if (saved) {
		stmt = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT COUNT(*) FROM twofactor WHERE user_uuid = ?1 AND enabled != 0", -1,
		                       &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_ROW) {
				remaining_2fa = st->sql.column_int(stmt, 0);
			}
			st->sql.finalize(stmt);
		}
		saved = 0;
		stmt = NULL;
		const char *upd_sql = remaining_2fa == 0
		                          ? "UPDATE users SET totp_recover = NULL, updated_at = ?1 WHERE uuid = ?2"
		                          : "UPDATE users SET updated_at = ?1 WHERE uuid = ?2";
		if (st->sql.prepare_v2(st->db, upd_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_DONE) saved = 1;
			st->sql.finalize(stmt);
		}
		if (saved && remaining_2fa == 0) {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "UPDATE devices SET twofactor_remember = NULL WHERE user_uuid = ?1", -1,
			                       &stmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				(void)st->sql.step(stmt);
				st->sql.finalize(stmt);
			}
		}
	}
	pthread_mutex_unlock(&st->db_mu);
	if (!saved) {
		vault_resp_err(resp, 500, "Failed to disable two-factor method.");
		return 1;
	}
	vault_ws_notify_user(st, claims.user_uuid, claims.device_uuid, VAULT_UPD_SYNC_SETTINGS, NULL);

	hw_buf out;
	hw_buf_init(&out);
	if (hw_buf_append_u8(&out, '{') != 0 || vault_json_kv_bool(&out, "enabled", 0, 0) != 0 ||
	    vault_json_kv_int(&out, "type", atype, 1) != 0 ||
	    vault_json_kv_str(&out, "object", "twoFactorProvider", 1) != 0 || hw_buf_append_u8(&out, '}') != 0) {
		hw_buf_free(&out);
		return -1;
	}
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_twofactor_get_recover(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char pw[512] = {0};
	if (!req->body || req->body_len == 0 ||
	    vault_json_get_str((const char *)req->body, req->body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, pw)) {
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}

	char code[64] = {0};
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT totp_recover FROM users WHERE uuid = ?1", -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *c = col_str_or_null(st, stmt, 0);
			if (c && *c) snprintf(code, sizeof(code), "%s", c);
		}
		st->sql.finalize(stmt);
	}
	if (code[0] == '\0') {
		if (gen_random_chars(code, 32, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == 0) {
			char now_ts[32];
			vault_now_sqlite(now_ts);
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "UPDATE users SET totp_recover = ?1, updated_at = ?2 WHERE uuid = ?3", -1,
			                       &stmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, code, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 2, now_ts, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 3, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) code[0] = '\0';
				st->sql.finalize(stmt);
			} else {
				code[0] = '\0';
			}
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (code[0] == '\0') {
		vault_resp_err(resp, 500, "Failed to retrieve recovery code.");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (hw_buf_append_u8(&out, '{') != 0 || vault_json_kv_str(&out, "code", code, 0) != 0 ||
	    vault_json_kv_str(&out, "object", "twoFactorRecover", 1) != 0 || hw_buf_append_u8(&out, '}') != 0) {
		hw_buf_free(&out);
		return -1;
	}
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_twofactor_recover(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Missing request body.");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char email_raw[256] = {0};
	char email[256] = {0};
	char pw[512] = {0};
	char rec_raw[128] = {0};
	if (vault_json_get_str(body, body_len, "email", email_raw, sizeof(email_raw)) != 0 ||
	    vault_json_get_str(body, body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    vault_json_get_str(body, body_len, "recoveryCode", rec_raw, sizeof(rec_raw)) != 0) {
		vault_resp_err(resp, 400, "email, masterPasswordHash and recoveryCode are required.");
		return 1;
	}
	str_trim_lower(email_raw, email, sizeof(email));

	char ip_key[128];
	char em_key[128];
	format_rl_ip(req, ip_key);
	snprintf(em_key, sizeof(em_key), "em:%.120s", email);
	int retry_after = 0;
	if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
	    vault_auth_rate_check(st, em_key, 0, &retry_after) != 0) {
		return vault_resp_rate_limited(resp, retry_after);
	}

	char user_uuid[64] = {0};
	char db_rec_raw[128] = {0};
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT uuid, totp_recover FROM users WHERE lower(email) = ?1 AND enabled != 0", -1,
	                       &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, email, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			snprintf(user_uuid, sizeof(user_uuid), "%s", col_str_or_empty(st, stmt, 0));
			const char *r = col_str_or_null(st, stmt, 1);
			if (r && *r) snprintf(db_rec_raw, sizeof(db_rec_raw), "%s", r);
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	int pw_ok = 0;
	if (user_uuid[0] != '\0') {
		pw_ok = vault_verify_user_password(st, user_uuid, pw);
	} else {
		static const uint8_t dummy_salt[32] = "holywisp-vault-dummy-salt-00000";
		uint8_t dummy_out[32];
		(void)vault_pbkdf2_sha256(pw, strlen(pw), dummy_salt, sizeof(dummy_salt), VAULT_SERVER_KDF_ITER, dummy_out);
	}

	char sub_norm[128];
	char db_norm[128];
	size_t sub_len = normalize_recovery_code(rec_raw, sub_norm, sizeof(sub_norm));
	size_t db_len = normalize_recovery_code(db_rec_raw, db_norm, sizeof(db_norm));
	int rec_ok = (db_len > 0 && sub_len == db_len &&
	              vault_ct_equal((const uint8_t *)db_norm, (const uint8_t *)sub_norm, db_len));

	if (!pw_ok || !rec_ok) {
		(void)vault_auth_rate_check(st, ip_key, 1, NULL);
		(void)vault_auth_rate_check(st, em_key, 1, NULL);
		vault_resp_err(resp, 400, "Invalid recovery code or password.");
		return 1;
	}

	(void)vault_auth_rate_check(st, em_key, -1, NULL);

	char new_stamp[37];
	char now_ts[32];
	vault_uuid_v4(new_stamp);
	vault_now_sqlite(now_ts);

	int ok = 0;
	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int step_ok = 1;
		stmt = NULL;
		if (st->sql.prepare_v2(st->db, "DELETE FROM twofactor WHERE user_uuid = ?1", -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
			st->sql.finalize(stmt);
		} else {
			step_ok = 0;
		}
		if (step_ok) {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "DELETE FROM hw_webauthn_2fa WHERE user_uuid = ?1", -1, &stmt, NULL) ==
			    HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}
		if (step_ok) {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "UPDATE devices SET twofactor_remember = NULL WHERE user_uuid = ?1", -1,
			                       &stmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}
		if (step_ok) {
			stmt = NULL;
			const char *upd_u = "UPDATE users SET totp_recover = NULL, security_stamp = ?1, updated_at = ?2 "
			                    "WHERE uuid = ?3";
			if (st->sql.prepare_v2(st->db, upd_u, -1, &stmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, new_stamp, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 2, now_ts, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 3, user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}
		if (step_ok && st->sql.exec(st->db, "COMMIT;", NULL, NULL, NULL) == HW_SQLITE_OK) {
			ok = 1;
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!ok) {
		vault_resp_err(resp, 500, "Failed to recover two-factor settings.");
		return 1;
	}
	vault_ws_notify_user(st, user_uuid, NULL, VAULT_UPD_LOG_OUT, NULL);
	vault_ws_close_user(st, user_uuid);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_verify_password(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char ip_key[128];
	char u_key[128];
	format_rl_ip(req, ip_key);
	snprintf(u_key, sizeof(u_key), "u:%.120s", claims.user_uuid);
	int retry_after = 0;
	if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
	    vault_auth_rate_check(st, u_key, 0, &retry_after) != 0) {
		return vault_resp_rate_limited(resp, retry_after);
	}

	char pw[512] = {0};
	if (!req->body || req->body_len == 0 ||
	    vault_json_get_str((const char *)req->body, req->body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, pw)) {
		(void)vault_auth_rate_check(st, ip_key, 1, NULL);
		(void)vault_auth_rate_check(st, u_key, 1, NULL);
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}
	(void)vault_auth_rate_check(st, u_key, -1, NULL);
	static const char ok[] = "{\"masterPasswordPolicy\":{\"object\":\"masterPasswordPolicy\"}}";
	return vault_resp_json(resp, 200, ok, sizeof(ok) - 1) == 0 ? 1 : -1;
}

static int handle_accounts_password(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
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

	char cur_pw[512] = {0};
	char new_pw[512] = {0};
	char akey[1024] = {0};
	char hint[256] = {0};
	if (vault_json_get_str(body, body_len, "masterPasswordHash", cur_pw, sizeof(cur_pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, cur_pw)) {
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}
	if (vault_json_get_str(body, body_len, "newMasterPasswordHash", new_pw, sizeof(new_pw)) != 0 || new_pw[0] == '\0' ||
	    vault_json_get_str(body, body_len, "key", akey, sizeof(akey)) != 0 || akey[0] == '\0') {
		vault_resp_err(resp, 400, "newMasterPasswordHash and key are required.");
		return 1;
	}
	int has_hint = (vault_json_get_str(body, body_len, "masterPasswordHint", hint, sizeof(hint)) == 0 &&
	                hint[0] != '\0');

	uint8_t salt[64];
	uint8_t pw_hash[32];
	if (vault_random_bytes(salt, sizeof(salt)) != 0 ||
	    vault_pbkdf2_sha256(new_pw, strlen(new_pw), salt, sizeof(salt), VAULT_SERVER_KDF_ITER, pw_hash) != 0) {
		vault_resp_err(resp, 500, "Failed to hash password.");
		return 1;
	}

	char new_stamp[37];
	char now_ts[32];
	vault_uuid_v4(new_stamp);
	vault_now_sqlite(now_ts);

	int ok = 0;
	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int step_ok = 1;
		sqlite3_stmt *stmt = NULL;
		const char *upd_sql = "UPDATE users SET password_hash = ?1, salt = ?2, password_iterations = ?3, akey = ?4, "
		                      "password_hint = ?5, security_stamp = ?6, updated_at = ?7 WHERE uuid = ?8";
		if (st->sql.prepare_v2(st->db, upd_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_blob(stmt, 1, pw_hash, sizeof(pw_hash), HW_SQLITE_TRANSIENT);
			st->sql.bind_blob(stmt, 2, salt, sizeof(salt), HW_SQLITE_TRANSIENT);
			st->sql.bind_int(stmt, 3, (int)VAULT_SERVER_KDF_ITER);
			st->sql.bind_text(stmt, 4, akey, -1, HW_SQLITE_TRANSIENT);
			if (has_hint) {
				st->sql.bind_text(stmt, 5, hint, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(stmt, 5);
			}
			st->sql.bind_text(stmt, 6, new_stamp, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 7, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 8, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
			st->sql.finalize(stmt);
		} else {
			step_ok = 0;
		}
		if (step_ok) {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "DELETE FROM devices WHERE user_uuid = ?1", -1, &stmt, NULL) ==
			    HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}
		if (step_ok && st->sql.exec(st->db, "COMMIT;", NULL, NULL, NULL) == HW_SQLITE_OK) {
			ok = 1;
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!ok) {
		vault_resp_err(resp, 500, "Failed to update password.");
		return 1;
	}
	vault_ws_notify_user(st, claims.user_uuid, NULL, VAULT_UPD_LOG_OUT, NULL);
	vault_ws_close_user(st, claims.user_uuid);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_accounts_kdf(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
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

	char cur_pw[512] = {0};
	char new_pw[512] = {0};
	char akey[1024] = {0};
	if (vault_json_get_str(body, body_len, "masterPasswordHash", cur_pw, sizeof(cur_pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, cur_pw)) {
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}
	if (vault_json_get_str(body, body_len, "newMasterPasswordHash", new_pw, sizeof(new_pw)) != 0 || new_pw[0] == '\0' ||
	    vault_json_get_str(body, body_len, "key", akey, sizeof(akey)) != 0 || akey[0] == '\0') {
		vault_resp_err(resp, 400, "newMasterPasswordHash and key are required.");
		return 1;
	}

	int64_t kdf_type = 0;
	int64_t kdf_iter = 0;
	int64_t kdf_mem = 0;
	int64_t kdf_par = 0;
	if (vault_json_get_int(body, body_len, "kdf", &kdf_type) != 0) {
		vault_resp_err(resp, 400, "kdf is required.");
		return 1;
	}
	int has_iter = vault_json_get_int(body, body_len, "kdfIterations", &kdf_iter) == 0;
	int has_mem = vault_json_get_int(body, body_len, "kdfMemory", &kdf_mem) == 0;
	int has_par = vault_json_get_int(body, body_len, "kdfParallelism", &kdf_par) == 0;
	if (kdf_type == 0) {
		if (!has_iter || kdf_iter < 100000 || kdf_iter > 2000000) {
			vault_resp_err(resp, 400, "Invalid PBKDF2 iterations.");
			return 1;
		}
		has_mem = 0;
		has_par = 0;
	} else if (kdf_type == 1) {
		if (!has_iter || kdf_iter < 2 || kdf_iter > 10 || !has_mem || kdf_mem < 15 || kdf_mem > 1024 || !has_par ||
		    kdf_par < 1 || kdf_par > 16) {
			vault_resp_err(resp, 400, "Invalid Argon2id KDF parameters.");
			return 1;
		}
	} else {
		vault_resp_err(resp, 400, "Unsupported KDF type.");
		return 1;
	}

	uint8_t salt[64];
	uint8_t pw_hash[32];
	if (vault_random_bytes(salt, sizeof(salt)) != 0 ||
	    vault_pbkdf2_sha256(new_pw, strlen(new_pw), salt, sizeof(salt), VAULT_SERVER_KDF_ITER, pw_hash) != 0) {
		vault_resp_err(resp, 500, "Failed to hash password.");
		return 1;
	}

	char new_stamp[37];
	char now_ts[32];
	vault_uuid_v4(new_stamp);
	vault_now_sqlite(now_ts);

	int ok = 0;
	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int step_ok = 1;
		sqlite3_stmt *stmt = NULL;
		const char *upd_sql =
		    "UPDATE users SET client_kdf_type = ?1, client_kdf_iter = ?2, client_kdf_memory = ?3, "
		    "client_kdf_parallelism = ?4, password_hash = ?5, salt = ?6, password_iterations = ?7, akey = ?8, "
		    "security_stamp = ?9, updated_at = ?10 WHERE uuid = ?11";
		if (st->sql.prepare_v2(st->db, upd_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_int(stmt, 1, (int)kdf_type);
			st->sql.bind_int(stmt, 2, (int)kdf_iter);
			if (has_mem) {
				st->sql.bind_int64(stmt, 3, kdf_mem);
			} else {
				st->sql.bind_null(stmt, 3);
			}
			if (has_par) {
				st->sql.bind_int64(stmt, 4, kdf_par);
			} else {
				st->sql.bind_null(stmt, 4);
			}
			st->sql.bind_blob(stmt, 5, pw_hash, sizeof(pw_hash), HW_SQLITE_TRANSIENT);
			st->sql.bind_blob(stmt, 6, salt, sizeof(salt), HW_SQLITE_TRANSIENT);
			st->sql.bind_int(stmt, 7, (int)VAULT_SERVER_KDF_ITER);
			st->sql.bind_text(stmt, 8, akey, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 9, new_stamp, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 10, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 11, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
			st->sql.finalize(stmt);
		} else {
			step_ok = 0;
		}
		if (step_ok) {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "DELETE FROM devices WHERE user_uuid = ?1", -1, &stmt, NULL) ==
			    HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}
		if (step_ok && st->sql.exec(st->db, "COMMIT;", NULL, NULL, NULL) == HW_SQLITE_OK) {
			ok = 1;
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!ok) {
		vault_resp_err(resp, 500, "Failed to update KDF settings.");
		return 1;
	}
	vault_ws_notify_user(st, claims.user_uuid, NULL, VAULT_UPD_LOG_OUT, NULL);
	vault_ws_close_user(st, claims.user_uuid);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_accounts_security_stamp(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char pw[512] = {0};
	if (!req->body || req->body_len == 0 ||
	    vault_json_get_str((const char *)req->body, req->body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, pw)) {
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}

	char new_stamp[37];
	char now_ts[32];
	vault_uuid_v4(new_stamp);
	vault_now_sqlite(now_ts);

	int ok = 0;
	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int step_ok = 1;
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db, "UPDATE users SET security_stamp = ?1, updated_at = ?2 WHERE uuid = ?3", -1,
		                       &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, new_stamp, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 3, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
			st->sql.finalize(stmt);
		} else {
			step_ok = 0;
		}
		if (step_ok) {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "DELETE FROM devices WHERE user_uuid = ?1", -1, &stmt, NULL) ==
			    HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}
		if (step_ok && st->sql.exec(st->db, "COMMIT;", NULL, NULL, NULL) == HW_SQLITE_OK) {
			ok = 1;
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!ok) {
		vault_resp_err(resp, 500, "Failed to rotate security stamp.");
		return 1;
	}
	vault_ws_notify_user(st, claims.user_uuid, NULL, VAULT_UPD_LOG_OUT, NULL);
	vault_ws_close_user(st, claims.user_uuid);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_accounts_delete(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char pw[512] = {0};
	if (!req->body || req->body_len == 0 ||
	    vault_json_get_str((const char *)req->body, req->body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, pw)) {
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}

	static const char *const del_sqls[] = {
	    "DELETE FROM favorites WHERE user_uuid = ?1 OR cipher_uuid IN (SELECT uuid FROM ciphers WHERE user_uuid = ?1)",
	    "DELETE FROM folders_ciphers WHERE cipher_uuid IN (SELECT uuid FROM ciphers WHERE user_uuid = ?1) OR folder_uuid IN (SELECT uuid FROM folders WHERE user_uuid = ?1)",
	    "DELETE FROM archives WHERE user_uuid = ?1 OR cipher_uuid IN (SELECT uuid FROM ciphers WHERE user_uuid = ?1)",
	    "DELETE FROM attachments WHERE cipher_uuid IN (SELECT uuid FROM ciphers WHERE user_uuid = ?1)",
	    "DELETE FROM ciphers_collections WHERE cipher_uuid IN (SELECT uuid FROM ciphers WHERE user_uuid = ?1)",
	    "DELETE FROM users_collections WHERE user_uuid = ?1",
	    "DELETE FROM users_organizations WHERE user_uuid = ?1",
	    "DELETE FROM ciphers WHERE user_uuid = ?1",
	    "DELETE FROM folders WHERE user_uuid = ?1",
	    "DELETE FROM sends WHERE user_uuid = ?1",
	    "DELETE FROM twofactor WHERE user_uuid = ?1",
	    "DELETE FROM hw_webauthn_passkeys WHERE user_uuid = ?1",
	    "DELETE FROM hw_webauthn_2fa WHERE user_uuid = ?1",
	    "DELETE FROM devices WHERE user_uuid = ?1",
	    "DELETE FROM users WHERE uuid = ?1",
	};

	int ok = 0;
	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int step_ok = 1;
		for (size_t i = 0; i < sizeof(del_sqls) / sizeof(del_sqls[0]) && step_ok; i++) {
			sqlite3_stmt *stmt = NULL;
			if (st->sql.prepare_v2(st->db, del_sqls[i], -1, &stmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}
		if (step_ok && st->sql.exec(st->db, "COMMIT;", NULL, NULL, NULL) == HW_SQLITE_OK) {
			ok = 1;
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!ok) {
		vault_resp_err(resp, 500, "Failed to delete account.");
		return 1;
	}
	vault_ws_notify_user(st, claims.user_uuid, NULL, VAULT_UPD_LOG_OUT, NULL);
	vault_ws_close_user(st, claims.user_uuid);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_accounts_api_key(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, int rotate) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char pw[512] = {0};
	if (!req->body || req->body_len == 0 ||
	    vault_json_get_str((const char *)req->body, req->body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, pw)) {
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}

	char api_key[64] = {0};
	char rev_sql[40] = {0};
	int ok = 0;
	pthread_mutex_lock(&st->db_mu);
	if (!rotate) {
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT api_key, updated_at FROM users WHERE uuid = ?1", -1, &stmt, NULL) ==
		    HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_ROW) {
				const char *ak = col_str_or_null(st, stmt, 0);
				if (ak && *ak) {
					snprintf(api_key, sizeof(api_key), "%s", ak);
					snprintf(rev_sql, sizeof(rev_sql), "%s", col_str_or_empty(st, stmt, 1));
					ok = 1;
				}
			}
			st->sql.finalize(stmt);
		}
	}
	if (!ok) {
		static const char k_alnum[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
		if (gen_random_chars(api_key, 30, k_alnum) == 0) {
			vault_now_sqlite(rev_sql);
			sqlite3_stmt *stmt = NULL;
			if (st->sql.prepare_v2(st->db, "UPDATE users SET api_key = ?1, updated_at = ?2 WHERE uuid = ?3", -1, &stmt,
			                       NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, api_key, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 2, rev_sql, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 3, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) == HW_SQLITE_DONE) ok = 1;
				st->sql.finalize(stmt);
			}
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!ok) {
		vault_resp_err(resp, 500, "Failed to update API key.");
		return 1;
	}

	char rev_iso[40];
	vault_sqlite_to_iso8601(rev_sql, rev_iso);
	hw_buf out;
	hw_buf_init(&out);
	if (hw_buf_append_u8(&out, '{') != 0 || vault_json_kv_str(&out, "apiKey", api_key, 0) != 0 ||
	    vault_json_kv_str(&out, "revisionDate", rev_iso, 1) != 0 ||
	    vault_json_kv_str(&out, "object", "apiKey", 1) != 0 || hw_buf_append_u8(&out, '}') != 0) {
		hw_buf_free(&out);
		return -1;
	}
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_empty_auth_list(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	static const char empty_list[] = "{\"data\":[],\"continuationToken\":null,\"object\":\"list\"}";
	return vault_resp_json(resp, 200, empty_list, sizeof(empty_list) - 1) == 0 ? 1 : -1;
}

static int handle_devices_list(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (buf_puts(&out, "{\"data\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}

	int first = 1;
	int ok = 1;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql = "SELECT uuid, name, atype, created_at FROM devices WHERE user_uuid = ?1 ORDER BY updated_at DESC";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *duuid = col_str_or_empty(st, stmt, 0);
			const char *dname = col_str_or_empty(st, stmt, 1);
			int dtype = st->sql.column_int(stmt, 2);
			char created_iso[40];
			vault_sqlite_to_iso8601(col_str_or_empty(st, stmt, 3), created_iso);

			if (!first && hw_buf_append_u8(&out, ',') != 0) {
				ok = 0;
				break;
			}
			first = 0;
			if (hw_buf_append_u8(&out, '{') != 0 || vault_json_kv_str(&out, "id", duuid, 0) != 0 ||
			    vault_json_kv_str(&out, "identifier", duuid, 1) != 0 ||
			    vault_json_kv_str(&out, "name", dname, 1) != 0 || vault_json_kv_int(&out, "type", dtype, 1) != 0 ||
			    vault_json_kv_str(&out, "creationDate", created_iso, 1) != 0 ||
			    buf_puts(&out, ",\"encryptedUserKey\":null,\"encryptedPublicKey\":null,\"encryptedPrivateKey\":null") !=
			        0 ||
			    vault_json_kv_str(&out, "object", "device", 1) != 0 || hw_buf_append_u8(&out, '}') != 0) {
				ok = 0;
				break;
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!ok || buf_puts(&out, "],\"continuationToken\":null,\"object\":\"list\"}") != 0) {
		hw_buf_free(&out);
		return -1;
	}
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

typedef struct vault_global_domain_group {
	int type;
	const char *domains_json;
} vault_global_domain_group;

static const vault_global_domain_group k_global_equiv_domains[] = {
    {0, "[\"apple.com\",\"icloud.com\",\"me.com\"]"},
    {1, "[\"google.com\",\"gmail.com\",\"youtube.com\",\"android.com\"]"},
    {2, "[\"microsoft.com\",\"live.com\",\"outlook.com\",\"hotmail.com\",\"xbox.com\",\"office.com\"]"},
    {3, "[\"amazon.com\",\"amazon.co.uk\",\"amazon.de\",\"amazon.ca\",\"amazon.jp\",\"audible.com\"]"},
    {4, "[\"yahoo.com\",\"ymail.com\",\"rocketmail.com\",\"aol.com\"]"},
    {5, "[\"steampowered.com\",\"steamcommunity.com\"]"},
    {6, "[\"dropbox.com\",\"dropboxusercontent.com\"]"},
    {7, "[\"facebook.com\",\"fb.com\",\"messenger.com\",\"instagram.com\",\"meta.com\"]"},
    {8, "[\"reddit.com\",\"redd.it\",\"old.reddit.com\"]"},
    {9, "[\"github.com\",\"github.io\",\"githubusercontent.com\"]"},
    {10, "[\"paypal.com\",\"paypal.me\",\"venmo.com\"]"},
    {11, "[\"ebay.com\",\"ebay.co.uk\",\"ebay.de\",\"ebay.ca\",\"ebay.com.au\"]"},
    {12, "[\"netflix.com\",\"nflxext.com\"]"},
    {13, "[\"spotify.com\",\"spoti.fi\"]"},
    {14, "[\"discord.com\",\"discordapp.com\",\"discord.gg\"]"},
    {15, "[\"proton.me\",\"protonmail.com\",\"protonvpn.com\"]"},
    {16, "[\"cloudflare.com\",\"dash.cloudflare.com\"]"},
    {17, "[\"twitch.tv\",\"twitch.com\"]"},
    {18, "[\"adobe.com\",\"behance.net\",\"creativecloud.adobe.com\"]"},
    {19, "[\"sony.com\",\"playstation.com\",\"sonyentertainmentnetwork.com\"]"},
    {20, "[\"nintendo.com\",\"nintendo.co.uk\",\"nintendo.co.jp\"]"},
    {21, "[\"epicgames.com\",\"unrealengine.com\",\"fortnite.com\"]"},
    {22, "[\"blizzard.com\",\"battle.net\"]"},
    {23, "[\"twitter.com\",\"x.com\"]"},
    {24, "[\"linkedin.com\",\"lnkd.in\"]"},
};

int vault_append_domains_json_locked(vault_state *st, const char *user_uuid, hw_buf *out) {
	if (!st || !user_uuid || !out) return -1;

	uint64_t excluded_mask = 0;
	sqlite3_stmt *stmt = NULL;
	const char *eq_emit = "[]";
	int ok = 1;

	if (st->sql.prepare_v2(st->db, "SELECT equivalent_domains, excluded_globals FROM users WHERE uuid = ?1", -1, &stmt,
	                       NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *d = col_str_or_null(st, stmt, 0);
			if (d && d[0] == '[') eq_emit = d;
			const char *ex = col_str_or_null(st, stmt, 1);
			if (ex && ex[0] == '[') {
				const char *ep = ex + 1;
				while (*ep && *ep != ']') {
					while (*ep && (*ep == ' ' || *ep == '\t' || *ep == '\r' || *ep == '\n' || *ep == ',')) ep++;
					if (!*ep || *ep == ']') break;
					char *endp = NULL;
					long id = strtol(ep, &endp, 10);
					if (endp == ep) break;
					if (id >= 0 && id < 64) excluded_mask |= (1ULL << (unsigned)id);
					ep = endp;
				}
			}
		}
		if (buf_puts(out, "{\"equivalentDomains\":") != 0 || buf_puts(out, eq_emit) != 0) ok = 0;
		st->sql.finalize(stmt);
	} else {
		if (buf_puts(out, "{\"equivalentDomains\":[]") != 0) ok = 0;
	}

	if (!ok || buf_puts(out, ",\"globalEquivalentDomains\":[") != 0) return -1;
	for (size_t i = 0; i < sizeof(k_global_equiv_domains) / sizeof(k_global_equiv_domains[0]); i++) {
		int gid = k_global_equiv_domains[i].type;
		int is_excl = (gid >= 0 && gid < 64 && ((excluded_mask & (1ULL << (unsigned)gid)) != 0)) ? 1 : 0;
		if (i > 0 && hw_buf_append_u8(out, ',') != 0) return -1;
		if (hw_buf_append_u8(out, '{') != 0 || vault_json_kv_int(out, "type", gid, 0) != 0 ||
		    buf_puts(out, ",\"domains\":") != 0 || buf_puts(out, k_global_equiv_domains[i].domains_json) != 0 ||
		    vault_json_kv_bool(out, "excluded", is_excl, 1) != 0 || hw_buf_append_u8(out, '}') != 0) {
			return -1;
		}
	}
	if (buf_puts(out, "],\"object\":\"domains\"}") != 0) return -1;
	return 0;
}

static int handle_settings_domains(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}

	if (strcmp(req->method, "PUT") == 0 || strcmp(req->method, "POST") == 0) {
		char *eq_raw = NULL;
		char *ex_raw = NULL;
		size_t eq_len = 0;
		size_t ex_len = 0;
		if (req->body && req->body_len > 0) {
			eq_raw = vault_json_get_raw((const char *)req->body, req->body_len, "equivalentDomains", &eq_len);
			ex_raw = vault_json_get_raw((const char *)req->body, req->body_len, "excludedGlobalEquivalentDomains",
			                            &ex_len);
		}
		const char *eq_val = "[]";
		const char *ex_val = "[]";
		if (eq_raw) {
			if (eq_len == 4 && memcmp(eq_raw, "null", 4) == 0) {
				eq_val = "[]";
			} else if (eq_raw[0] == '[') {
				eq_val = eq_raw;
			} else {
				free(eq_raw);
				free(ex_raw);
				vault_resp_err(resp, 400, "equivalentDomains must be a JSON array.");
				return 1;
			}
		}
		if (ex_raw) {
			if (ex_len == 4 && memcmp(ex_raw, "null", 4) == 0) {
				ex_val = "[]";
			} else if (ex_raw[0] == '[') {
				ex_val = ex_raw;
			} else {
				free(eq_raw);
				free(ex_raw);
				vault_resp_err(resp, 400, "excludedGlobalEquivalentDomains must be a JSON array.");
				return 1;
			}
		}

		char now_ts[32];
		vault_now_sqlite(now_ts);
		int saved = 0;
		pthread_mutex_lock(&st->db_mu);
		sqlite3_stmt *stmt = NULL;
		const char *upd_sql =
		    "UPDATE users SET equivalent_domains = ?1, excluded_globals = ?2, updated_at = ?3 WHERE uuid = ?4";
		if (st->sql.prepare_v2(st->db, upd_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, eq_val, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, ex_val, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 3, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 4, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_DONE) saved = 1;
			st->sql.finalize(stmt);
		}
		pthread_mutex_unlock(&st->db_mu);
		free(eq_raw);
		free(ex_raw);
		if (!saved) {
			vault_resp_err(resp, 500, "Failed to update equivalent domains.");
			return 1;
		}
		vault_ws_notify_user(st, claims.user_uuid, claims.device_uuid, VAULT_UPD_SYNC_SETTINGS, NULL);
	}

	hw_buf out;
	hw_buf_init(&out);
	pthread_mutex_lock(&st->db_mu);
	int dom_rc = vault_append_domains_json_locked(st, claims.user_uuid, &out);
	pthread_mutex_unlock(&st->db_mu);
	if (dom_rc != 0) {
		hw_buf_free(&out);
		return -1;
	}
	vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return 1;
}

static int handle_device_token_noop(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_device_obj(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *dev_id) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char now_sql[32], now_iso[40];
	vault_now_sqlite(now_sql);
	vault_sqlite_to_iso8601(now_sql, now_iso);
	const char *id = (dev_id && *dev_id) ? dev_id : claims.device_uuid;
	hw_buf b;
	hw_buf_init(&b);
	if (hw_buf_append_u8(&b, '{') != 0 || vault_json_kv_str(&b, "id", id, 0) != 0 ||
	    vault_json_kv_str(&b, "identifier", id, 1) != 0 || vault_json_kv_str(&b, "name", "Device", 1) != 0 ||
	    vault_json_kv_int(&b, "type", 0, 1) != 0 || vault_json_kv_str(&b, "creationDate", now_iso, 1) != 0 ||
	    buf_puts(&b, ",\"encryptedUserKey\":null,\"encryptedPublicKey\":null,\"encryptedPrivateKey\":null") != 0 ||
	    vault_json_kv_str(&b, "object", "device", 1) != 0 || hw_buf_append_u8(&b, '}') != 0) {
		hw_buf_free(&b);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
	return rc == 0 ? 1 : -1;
}

static int handle_user_public_key(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                  const char *user_id) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	if (!user_id || !valid_id_segment(user_id, strlen(user_id))) {
		vault_resp_err(resp, 400, "Invalid user ID.");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	int found = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT uuid, public_key FROM users WHERE uuid = ?1", -1, &stmt, NULL) ==
	    HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, user_id, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *uid = col_str_or_empty(st, stmt, 0);
			const char *pub = col_str_or_null(st, stmt, 1);
			if (pub && *pub) {
				if (hw_buf_append_u8(&out, '{') == 0 && vault_json_kv_str(&out, "userId", uid, 0) == 0 &&
				    vault_json_kv_str(&out, "publicKey", pub, 1) == 0 &&
				    vault_json_kv_str(&out, "object", "userKey", 1) == 0 && hw_buf_append_u8(&out, '}') == 0) {
					found = 1;
				}
			}
		}
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!found) {
		hw_buf_free(&out);
		vault_resp_err(resp, 404, "User public key not found.");
		return 1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_accounts_email_token(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char ip_key[128];
	char u_key[128];
	format_rl_ip(req, ip_key);
	snprintf(u_key, sizeof(u_key), "u:%.120s", claims.user_uuid);
	int retry_after = 0;
	if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
	    vault_auth_rate_check(st, u_key, 0, &retry_after) != 0) {
		return vault_resp_rate_limited(resp, retry_after);
	}
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Missing request body.");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char pw[512] = {0};
	char new_email_raw[256] = {0};
	char new_email[256] = {0};
	if (vault_json_get_str(body, body_len, "masterPasswordHash", pw, sizeof(pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, pw)) {
		(void)vault_auth_rate_check(st, ip_key, 1, NULL);
		(void)vault_auth_rate_check(st, u_key, 1, NULL);
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}
	(void)vault_auth_rate_check(st, u_key, -1, NULL);

	if (vault_json_get_str(body, body_len, "newEmail", new_email_raw, sizeof(new_email_raw)) != 0) {
		vault_resp_err(resp, 400, "newEmail is required.");
		return 1;
	}
	str_trim_lower(new_email_raw, new_email, sizeof(new_email));
	if (new_email[0] == '\0' || strchr(new_email, '@') == NULL) {
		vault_resp_err(resp, 400, "Invalid email address.");
		return 1;
	}

	char token[8] = {0};
	if (gen_random_chars(token, 6, "0123456789") != 0) {
		vault_resp_err(resp, 500, "Failed to generate email token.");
		return 1;
	}
	char now_ts[32];
	vault_now_sqlite(now_ts);

	int dup = 0;
	int saved = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *chk = NULL;
	if (st->sql.prepare_v2(st->db, "SELECT 1 FROM users WHERE lower(email) = ?1", -1, &chk, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(chk, 1, new_email, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(chk) == HW_SQLITE_ROW) dup = 1;
		st->sql.finalize(chk);
	}
	if (!dup) {
		sqlite3_stmt *stmt = NULL;
		const char *upd_sql = "UPDATE users SET email_new = ?1, email_new_token = ?2, updated_at = ?3 WHERE uuid = ?4";
		if (st->sql.prepare_v2(st->db, upd_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, new_email, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, token, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 3, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 4, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_DONE) saved = 1;
			st->sql.finalize(stmt);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (dup) {
		vault_resp_err(resp, 400, "Email already in use.");
		return 1;
	}
	if (!saved) {
		vault_resp_err(resp, 500, "Failed to save email change token.");
		return 1;
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_accounts_email(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char ip_key[128];
	char u_key[128];
	format_rl_ip(req, ip_key);
	snprintf(u_key, sizeof(u_key), "u:%.120s", claims.user_uuid);
	int retry_after = 0;
	if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
	    vault_auth_rate_check(st, u_key, 0, &retry_after) != 0) {
		return vault_resp_rate_limited(resp, retry_after);
	}
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Missing request body.");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char cur_pw[512] = {0};
	char new_pw[512] = {0};
	char akey[1024] = {0};
	char new_email_raw[256] = {0};
	char new_email[256] = {0};
	if (vault_json_get_str(body, body_len, "masterPasswordHash", cur_pw, sizeof(cur_pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, cur_pw)) {
		(void)vault_auth_rate_check(st, ip_key, 1, NULL);
		(void)vault_auth_rate_check(st, u_key, 1, NULL);
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}
	(void)vault_auth_rate_check(st, u_key, -1, NULL);

	if (vault_json_get_str(body, body_len, "newMasterPasswordHash", new_pw, sizeof(new_pw)) != 0 || new_pw[0] == '\0' ||
	    vault_json_get_str(body, body_len, "key", akey, sizeof(akey)) != 0 || akey[0] == '\0' ||
	    vault_json_get_str(body, body_len, "newEmail", new_email_raw, sizeof(new_email_raw)) != 0) {
		vault_resp_err(resp, 400, "newMasterPasswordHash, key and newEmail are required.");
		return 1;
	}
	str_trim_lower(new_email_raw, new_email, sizeof(new_email));
	if (new_email[0] == '\0' || strchr(new_email, '@') == NULL) {
		vault_resp_err(resp, 400, "Invalid email address.");
		return 1;
	}

	uint8_t salt[64];
	uint8_t pw_hash[32];
	if (vault_random_bytes(salt, sizeof(salt)) != 0 ||
	    vault_pbkdf2_sha256(new_pw, strlen(new_pw), salt, sizeof(salt), VAULT_SERVER_KDF_ITER, pw_hash) != 0) {
		vault_resp_err(resp, 500, "Failed to hash password.");
		return 1;
	}

	char new_stamp[37];
	char now_ts[32];
	vault_uuid_v4(new_stamp);
	vault_now_sqlite(now_ts);

	int dup = 0;
	int ok = 0;
	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int step_ok = 1;
		sqlite3_stmt *stmt = NULL;
		if (st->sql.prepare_v2(st->db, "SELECT 1 FROM users WHERE lower(email) = ?1 AND uuid != ?2", -1, &stmt, NULL) ==
		    HW_SQLITE_OK) {
			st->sql.bind_text(stmt, 1, new_email, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 2, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) == HW_SQLITE_ROW) {
				dup = 1;
				step_ok = 0;
			}
			st->sql.finalize(stmt);
		} else {
			step_ok = 0;
		}
		if (step_ok) {
			stmt = NULL;
			const char *upd_sql =
			    "UPDATE users SET email = ?1, password_hash = ?2, salt = ?3, password_iterations = ?4, akey = ?5, "
			    "security_stamp = ?6, email_new = NULL, email_new_token = NULL, updated_at = ?7 WHERE uuid = ?8";
			if (st->sql.prepare_v2(st->db, upd_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, new_email, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_blob(stmt, 2, pw_hash, sizeof(pw_hash), HW_SQLITE_TRANSIENT);
				st->sql.bind_blob(stmt, 3, salt, sizeof(salt), HW_SQLITE_TRANSIENT);
				st->sql.bind_int(stmt, 4, (int)VAULT_SERVER_KDF_ITER);
				st->sql.bind_text(stmt, 5, akey, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 6, new_stamp, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 7, now_ts, -1, HW_SQLITE_TRANSIENT);
				st->sql.bind_text(stmt, 8, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}
		if (step_ok) {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "DELETE FROM devices WHERE user_uuid = ?1", -1, &stmt, NULL) ==
			    HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}
		if (step_ok && st->sql.exec(st->db, "COMMIT;", NULL, NULL, NULL) == HW_SQLITE_OK) {
			ok = 1;
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	if (dup) {
		vault_resp_err(resp, 400, "Email already in use.");
		return 1;
	}
	if (!ok) {
		vault_resp_err(resp, 500, "Failed to update email.");
		return 1;
	}
	vault_ws_notify_user(st, claims.user_uuid, NULL, VAULT_UPD_LOG_OUT, NULL);
	vault_ws_close_user(st, claims.user_uuid);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_accounts_key_rotation_data(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	if (buf_puts(&out, "{\"webAuthnKeys\":[") != 0) {
		hw_buf_free(&out);
		return -1;
	}

	int first = 1;
	int ok = 1;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *sql =
	    "SELECT id, name, encrypted_user_key, encrypted_public_key, encrypted_private_key, prf_status "
	    "FROM hw_webauthn_passkeys WHERE user_uuid = ?1 AND encrypted_user_key IS NOT NULL ORDER BY created_at ASC";
	if (st->sql.prepare_v2(st->db, sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		while (st->sql.step(stmt) == HW_SQLITE_ROW) {
			const char *pid = col_str_or_empty(st, stmt, 0);
			const char *pname = col_str_or_empty(st, stmt, 1);
			const char *euk = col_str_or_empty(st, stmt, 2);
			const char *epub = col_str_or_null(st, stmt, 3);
			const char *epriv = col_str_or_null(st, stmt, 4);
			int64_t prf_status = st->sql.column_int64(stmt, 5);
			int supports_prf = (prf_status != 2);

			if (!first && hw_buf_append_u8(&out, ',') != 0) {
				ok = 0;
				break;
			}
			first = 0;
			if (hw_buf_append_u8(&out, '{') != 0 || vault_json_kv_str(&out, "id", pid, 0) != 0 ||
			    vault_json_kv_str(&out, "name", pname, 1) != 0 ||
			    vault_json_kv_str(&out, "encryptedUserKey", euk, 1) != 0 ||
			    vault_json_kv_str_or_null(&out, "encryptedPublicKey", epub, 1) != 0 ||
			    vault_json_kv_str_or_null(&out, "encryptedPrivateKey", epriv, 1) != 0 ||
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

	if (!ok ||
	    buf_puts(&out, "],\"emergencyAccessGrants\":[],\"orgResetPasswordKeys\":[],\"object\":\"keyRotationData\"}") !=
	        0) {
		hw_buf_free(&out);
		return -1;
	}
	int rc = vault_resp_json(resp, 200, (const char *)hw_buf_head(&out), hw_buf_avail(&out));
	hw_buf_free(&out);
	return rc == 0 ? 1 : -1;
}

static int handle_accounts_rotate_keys(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	vault_claims claims;
	if (vault_jwt_verify_request(st, req, &claims) != 0) {
		vault_resp_err(resp, 401, "Unauthorized");
		return 1;
	}
	char ip_key[128];
	char u_key[128];
	format_rl_ip(req, ip_key);
	snprintf(u_key, sizeof(u_key), "u:%.120s", claims.user_uuid);
	int retry_after = 0;
	if (vault_auth_rate_check(st, ip_key, 0, &retry_after) != 0 ||
	    vault_auth_rate_check(st, u_key, 0, &retry_after) != 0) {
		return vault_resp_rate_limited(resp, retry_after);
	}
	if (!req->body || req->body_len == 0) {
		vault_resp_err(resp, 400, "Missing request body.");
		return 1;
	}
	const char *body = (const char *)req->body;
	size_t body_len = req->body_len;

	char old_pw[512] = {0};
	if (vault_json_get_str(body, body_len, "oldMasterKeyAuthenticationHash", old_pw, sizeof(old_pw)) != 0 ||
	    !vault_verify_user_password(st, claims.user_uuid, old_pw)) {
		(void)vault_auth_rate_check(st, ip_key, 1, NULL);
		(void)vault_auth_rate_check(st, u_key, 1, NULL);
		vault_resp_err(resp, 400, "Invalid password.");
		return 1;
	}
	(void)vault_auth_rate_check(st, u_key, -1, NULL);

	size_t aud_len = 0;
	char *aud_raw = vault_json_get_raw(body, body_len, "accountUnlockData", &aud_len);
	size_t mpud_len = 0;
	char *mpud_raw = aud_raw ? vault_json_get_raw(aud_raw, aud_len, "masterPasswordUnlockData", &mpud_len) : NULL;
	free(aud_raw);
	if (!mpud_raw || mpud_len == 0 || mpud_raw[0] != '{') {
		free(mpud_raw);
		vault_resp_err(resp, 400, "accountUnlockData.masterPasswordUnlockData is required.");
		return 1;
	}

	char new_pw[512] = {0};
	char new_akey[1024] = {0};
	int has_new_pw = (vault_json_get_str(mpud_raw, mpud_len, "masterKeyAuthenticationHash", new_pw, sizeof(new_pw)) ==
	                      0 &&
	                  new_pw[0] != '\0');
	int has_new_akey =
	    ((vault_json_get_str(mpud_raw, mpud_len, "masterKeyEncryptedUserKey", new_akey, sizeof(new_akey)) == 0 ||
	      vault_json_get_str(mpud_raw, mpud_len, "masterKeyWrappedUserKey", new_akey, sizeof(new_akey)) == 0) &&
	     new_akey[0] != '\0');
	if (!has_new_pw || !has_new_akey) {
		free(mpud_raw);
		vault_resp_err(resp, 400, "masterKeyAuthenticationHash and masterKeyEncryptedUserKey are required.");
		return 1;
	}

	int64_t kdf_type = 0;
	int64_t kdf_iter = (int64_t)VAULT_SERVER_KDF_ITER;
	int64_t kdf_mem = 0;
	int64_t kdf_par = 0;
	if (vault_json_get_int(mpud_raw, mpud_len, "kdfType", &kdf_type) != 0) {
		(void)vault_json_get_int(mpud_raw, mpud_len, "kdf", &kdf_type);
	}
	int has_iter = (vault_json_get_int(mpud_raw, mpud_len, "kdfIterations", &kdf_iter) == 0 ||
	                vault_json_get_int(mpud_raw, mpud_len, "iterations", &kdf_iter) == 0);
	int has_mem = (vault_json_get_int(mpud_raw, mpud_len, "kdfMemory", &kdf_mem) == 0 ||
	               vault_json_get_int(mpud_raw, mpud_len, "memory", &kdf_mem) == 0);
	int has_par = (vault_json_get_int(mpud_raw, mpud_len, "kdfParallelism", &kdf_par) == 0 ||
	               vault_json_get_int(mpud_raw, mpud_len, "parallelism", &kdf_par) == 0);
	free(mpud_raw);

	if (kdf_type == 0) {
		if (!has_iter) kdf_iter = (int64_t)VAULT_SERVER_KDF_ITER;
		if (kdf_iter < 100000 || kdf_iter > 2000000) {
			vault_resp_err(resp, 400, "Invalid PBKDF2 iterations.");
			return 1;
		}
		has_mem = 0;
		has_par = 0;
	} else if (kdf_type == 1) {
		if (!has_iter || kdf_iter < 2 || kdf_iter > 10 || !has_mem || kdf_mem < 15 || kdf_mem > 1024 || !has_par ||
		    kdf_par < 1 || kdf_par > 16) {
			vault_resp_err(resp, 400, "Invalid Argon2id KDF parameters.");
			return 1;
		}
	} else {
		vault_resp_err(resp, 400, "Unsupported KDF type.");
		return 1;
	}

	char new_priv[8192] = {0};
	char new_pub[4096] = {0};
	int has_priv = 0;
	int has_pub = 0;
	size_t ak_len = 0;
	char *ak_raw = vault_json_get_raw(body, body_len, "accountKeys", &ak_len);
	if (ak_raw && ak_len > 0 && ak_raw[0] == '{') {
		if ((vault_json_get_str(ak_raw, ak_len, "userKeyEncryptedAccountPrivateKey", new_priv, sizeof(new_priv)) == 0 ||
		     vault_json_get_str(ak_raw, ak_len, "encryptedPrivateKey", new_priv, sizeof(new_priv)) == 0) &&
		    new_priv[0] != '\0') {
			has_priv = 1;
		}
		if ((vault_json_get_str(ak_raw, ak_len, "accountPublicKey", new_pub, sizeof(new_pub)) == 0 ||
		     vault_json_get_str(ak_raw, ak_len, "publicKey", new_pub, sizeof(new_pub)) == 0) &&
		    new_pub[0] != '\0') {
			has_pub = 1;
		}
	}
	free(ak_raw);

	size_t ciphers_len = 0;
	char *ciphers_raw = vault_json_get_raw(body, body_len, "ciphers", &ciphers_len);
	size_t folders_len = 0;
	char *folders_raw = vault_json_get_raw(body, body_len, "folders", &folders_len);
	size_t sends_len = 0;
	char *sends_raw = vault_json_get_raw(body, body_len, "sends", &sends_len);

	uint8_t salt[64];
	uint8_t pw_hash[32];
	if (vault_random_bytes(salt, sizeof(salt)) != 0 ||
	    vault_pbkdf2_sha256(new_pw, strlen(new_pw), salt, sizeof(salt), VAULT_SERVER_KDF_ITER, pw_hash) != 0) {
		free(ciphers_raw);
		free(folders_raw);
		free(sends_raw);
		vault_resp_err(resp, 500, "Failed to hash password.");
		return 1;
	}

	char new_stamp[37];
	char now_ts[32];
	vault_uuid_v4(new_stamp);
	vault_now_sqlite(now_ts);

	int ok = 0;
	pthread_mutex_lock(&st->db_mu);
	if (st->sql.exec(st->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == HW_SQLITE_OK) {
		int step_ok = 1;
		sqlite3_stmt *stmt = NULL;
		const char *upd_user =
		    "UPDATE users SET password_hash = ?1, salt = ?2, password_iterations = ?3, akey = ?4, "
		    "private_key = COALESCE(?5, private_key), public_key = COALESCE(?6, public_key), "
		    "client_kdf_type = ?7, client_kdf_iter = ?8, client_kdf_memory = ?9, client_kdf_parallelism = ?10, "
		    "security_stamp = ?11, updated_at = ?12 WHERE uuid = ?13";
		if (st->sql.prepare_v2(st->db, upd_user, -1, &stmt, NULL) == HW_SQLITE_OK) {
			st->sql.bind_blob(stmt, 1, pw_hash, sizeof(pw_hash), HW_SQLITE_TRANSIENT);
			st->sql.bind_blob(stmt, 2, salt, sizeof(salt), HW_SQLITE_TRANSIENT);
			st->sql.bind_int(stmt, 3, (int)VAULT_SERVER_KDF_ITER);
			st->sql.bind_text(stmt, 4, new_akey, -1, HW_SQLITE_TRANSIENT);
			if (has_priv) {
				st->sql.bind_text(stmt, 5, new_priv, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(stmt, 5);
			}
			if (has_pub) {
				st->sql.bind_text(stmt, 6, new_pub, -1, HW_SQLITE_TRANSIENT);
			} else {
				st->sql.bind_null(stmt, 6);
			}
			st->sql.bind_int(stmt, 7, (int)kdf_type);
			st->sql.bind_int(stmt, 8, (int)kdf_iter);
			if (has_mem) {
				st->sql.bind_int64(stmt, 9, kdf_mem);
			} else {
				st->sql.bind_null(stmt, 9);
			}
			if (has_par) {
				st->sql.bind_int64(stmt, 10, kdf_par);
			} else {
				st->sql.bind_null(stmt, 10);
			}
			st->sql.bind_text(stmt, 11, new_stamp, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 12, now_ts, -1, HW_SQLITE_TRANSIENT);
			st->sql.bind_text(stmt, 13, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
			if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
			st->sql.finalize(stmt);
		} else {
			step_ok = 0;
		}

		// Update rotated folders
		if (step_ok && folders_raw && folders_len >= 2 && folders_raw[0] == '[') {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db,
			                       "UPDATE folders SET name = ?1, updated_at = ?2 WHERE uuid = ?3 AND user_uuid = ?4",
			                       -1, &stmt, NULL) == HW_SQLITE_OK) {
				const char *fp = folders_raw + 1;
				const char *fend = folders_raw + folders_len;
				const char *felem = NULL;
				size_t felen = 0;
				size_t fcount = 0;
				while (step_ok && auth_json_array_next(&fp, fend, &felem, &felen)) {
					if (++fcount > 10000u) {
						step_ok = 0;
						break;
					}
					char fid[64] = {0};
					char *fname = NULL;
					if (vault_json_get_str(felem, felen, "id", fid, sizeof(fid)) != 0 ||
					    !valid_id_segment(fid, strlen(fid)) ||
					    vault_json_get_str_alloc(felem, felen, "name", &fname, NULL) != 0 || !fname) {
						free(fname);
						step_ok = 0;
						break;
					}
					st->sql.reset(stmt);
					st->sql.clear_bindings(stmt);
					st->sql.bind_text(stmt, 1, fname, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 2, now_ts, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 3, fid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 4, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
					free(fname);
				}
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}

		// Update rotated personal ciphers
		if (step_ok && ciphers_raw && ciphers_len >= 2 && ciphers_raw[0] == '[') {
			stmt = NULL;
			const char *upd_c =
			    "UPDATE ciphers SET atype = COALESCE(?1, atype), name = COALESCE(?2, name), notes = ?3, "
			    "fields = ?4, data = COALESCE(?5, data), password_history = ?6, \"key\" = ?7, updated_at = ?8 "
			    "WHERE uuid = ?9 AND user_uuid = ?10 AND organization_uuid IS NULL";
			if (st->sql.prepare_v2(st->db, upd_c, -1, &stmt, NULL) == HW_SQLITE_OK) {
				static const char *const type_keys[5] = {"login", "secureNote", "card", "identity", "sshKey"};
				const char *cp = ciphers_raw + 1;
				const char *cend = ciphers_raw + ciphers_len;
				const char *celem = NULL;
				size_t celen = 0;
				size_t ccount = 0;
				while (step_ok && auth_json_array_next(&cp, cend, &celem, &celen)) {
					if (++ccount > 10000u) {
						step_ok = 0;
						break;
					}
					char cid[64] = {0};
					if (vault_json_get_str(celem, celen, "id", cid, sizeof(cid)) != 0 ||
					    !valid_id_segment(cid, strlen(cid))) {
						step_ok = 0;
						break;
					}
					int64_t ctype = 0;
					int has_ctype = (vault_json_get_int(celem, celen, "type", &ctype) == 0 && ctype >= 1 && ctype <= 5);
					char *cname = NULL;
					char *cnotes = NULL;
					char *ckey = NULL;
					if (vault_json_get_str_alloc(celem, celen, "name", &cname, NULL) < 0 ||
					    vault_json_get_str_alloc(celem, celen, "notes", &cnotes, NULL) < 0 ||
					    vault_json_get_str_alloc(celem, celen, "key", &ckey, NULL) < 0) {
						free(cname);
						free(cnotes);
						free(ckey);
						step_ok = 0;
						break;
					}
					size_t cflen = 0;
					char *cfields = vault_json_get_raw(celem, celen, "fields", &cflen);
					if (cfields && (cflen == 0 || strcmp(cfields, "null") == 0)) {
						free(cfields);
						cfields = NULL;
					}
					size_t cplen = 0;
					char *cpw_hist = vault_json_get_raw(celem, celen, "passwordHistory", &cplen);
					if (cpw_hist && (cplen == 0 || strcmp(cpw_hist, "null") == 0)) {
						free(cpw_hist);
						cpw_hist = NULL;
					}
					char *cdata = NULL;
					size_t cdlen = 0;
					if (has_ctype) {
						cdata = vault_json_get_raw(celem, celen, type_keys[ctype - 1], &cdlen);
						if (cdata && (cdlen == 0 || strcmp(cdata, "null") == 0)) {
							free(cdata);
							cdata = NULL;
						}
					} else {
						for (int t = 0; t < 5 && !cdata; t++) {
							cdata = vault_json_get_raw(celem, celen, type_keys[t], &cdlen);
							if (cdata && (cdlen == 0 || strcmp(cdata, "null") == 0)) {
								free(cdata);
								cdata = NULL;
							}
						}
					}

					st->sql.reset(stmt);
					st->sql.clear_bindings(stmt);
					if (has_ctype) {
						st->sql.bind_int(stmt, 1, (int)ctype);
					} else {
						st->sql.bind_null(stmt, 1);
					}
					if (cname) {
						st->sql.bind_text(stmt, 2, cname, -1, HW_SQLITE_TRANSIENT);
					} else {
						st->sql.bind_null(stmt, 2);
					}
					if (cnotes && cnotes[0]) {
						st->sql.bind_text(stmt, 3, cnotes, -1, HW_SQLITE_TRANSIENT);
					} else {
						st->sql.bind_null(stmt, 3);
					}
					if (cfields) {
						st->sql.bind_text(stmt, 4, cfields, -1, HW_SQLITE_TRANSIENT);
					} else {
						st->sql.bind_null(stmt, 4);
					}
					if (cdata) {
						st->sql.bind_text(stmt, 5, cdata, -1, HW_SQLITE_TRANSIENT);
					} else {
						st->sql.bind_null(stmt, 5);
					}
					if (cpw_hist) {
						st->sql.bind_text(stmt, 6, cpw_hist, -1, HW_SQLITE_TRANSIENT);
					} else {
						st->sql.bind_null(stmt, 6);
					}
					if (ckey && ckey[0]) {
						st->sql.bind_text(stmt, 7, ckey, -1, HW_SQLITE_TRANSIENT);
					} else {
						st->sql.bind_null(stmt, 7);
					}
					st->sql.bind_text(stmt, 8, now_ts, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 9, cid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 10, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;

					free(cname);
					free(cnotes);
					free(ckey);
					free(cfields);
					free(cpw_hist);
					free(cdata);
				}
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}

		// Update rotated sends
		if (step_ok && sends_raw && sends_len >= 2 && sends_raw[0] == '[') {
			stmt = NULL;
			const char *upd_s = "UPDATE sends SET akey = ?1, name = COALESCE(?2, name), notes = COALESCE(?3, notes), "
			                    "data = COALESCE(?4, data), revision_date = ?5 WHERE uuid = ?6 AND user_uuid = ?7";
			if (st->sql.prepare_v2(st->db, upd_s, -1, &stmt, NULL) == HW_SQLITE_OK) {
				const char *sp = sends_raw + 1;
				const char *send_end = sends_raw + sends_len;
				const char *selem = NULL;
				size_t selen = 0;
				size_t scount = 0;
				while (step_ok && auth_json_array_next(&sp, send_end, &selem, &selen)) {
					if (++scount > 10000u) {
						step_ok = 0;
						break;
					}
					char sid[64] = {0};
					char *skey = NULL;
					char *sname = NULL;
					char *snotes = NULL;
					if (vault_json_get_str(selem, selen, "id", sid, sizeof(sid)) != 0 ||
					    !valid_id_segment(sid, strlen(sid)) ||
					    vault_json_get_str_alloc(selem, selen, "key", &skey, NULL) != 0 || !skey || !skey[0]) {
						free(skey);
						step_ok = 0;
						break;
					}
					if (vault_json_get_str_alloc(selem, selen, "name", &sname, NULL) < 0 ||
					    vault_json_get_str_alloc(selem, selen, "notes", &snotes, NULL) < 0) {
						free(skey);
						free(sname);
						free(snotes);
						step_ok = 0;
						break;
					}
					size_t sdlen = 0;
					char *sdata = vault_json_get_raw(selem, selen, "text", &sdlen);
					if (!sdata || sdlen == 0 || strcmp(sdata, "null") == 0) {
						free(sdata);
						sdata = vault_json_get_raw(selem, selen, "file", &sdlen);
						if (sdata && (sdlen == 0 || strcmp(sdata, "null") == 0)) {
							free(sdata);
							sdata = NULL;
						}
					}

					st->sql.reset(stmt);
					st->sql.clear_bindings(stmt);
					st->sql.bind_text(stmt, 1, skey, -1, HW_SQLITE_TRANSIENT);
					if (sname) {
						st->sql.bind_text(stmt, 2, sname, -1, HW_SQLITE_TRANSIENT);
					} else {
						st->sql.bind_null(stmt, 2);
					}
					if (snotes) {
						st->sql.bind_text(stmt, 3, snotes, -1, HW_SQLITE_TRANSIENT);
					} else {
						st->sql.bind_null(stmt, 3);
					}
					if (sdata) {
						st->sql.bind_text(stmt, 4, sdata, -1, HW_SQLITE_TRANSIENT);
					} else {
						st->sql.bind_null(stmt, 4);
					}
					st->sql.bind_text(stmt, 5, now_ts, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 6, sid, -1, HW_SQLITE_TRANSIENT);
					st->sql.bind_text(stmt, 7, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
					if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;

					free(skey);
					free(sname);
					free(snotes);
					free(sdata);
				}
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}

		if (step_ok) {
			stmt = NULL;
			if (st->sql.prepare_v2(st->db, "DELETE FROM devices WHERE user_uuid = ?1", -1, &stmt, NULL) ==
			    HW_SQLITE_OK) {
				st->sql.bind_text(stmt, 1, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
				if (st->sql.step(stmt) != HW_SQLITE_DONE) step_ok = 0;
				st->sql.finalize(stmt);
			} else {
				step_ok = 0;
			}
		}
		if (step_ok && st->sql.exec(st->db, "COMMIT;", NULL, NULL, NULL) == HW_SQLITE_OK) {
			ok = 1;
		} else {
			(void)st->sql.exec(st->db, "ROLLBACK;", NULL, NULL, NULL);
		}
	}
	pthread_mutex_unlock(&st->db_mu);

	free(ciphers_raw);
	free(folders_raw);
	free(sends_raw);

	if (!ok) {
		vault_resp_err(resp, 500, "Failed to rotate user account keys.");
		return 1;
	}
	vault_ws_notify_user(st, claims.user_uuid, NULL, VAULT_UPD_LOG_OUT, NULL);
	vault_ws_close_user(st, claims.user_uuid);
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_accounts_set_password(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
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

	char new_pw[512] = {0};
	char akey[1024] = {0};
	char hint[256] = {0};
	char pub_key[4096] = {0};
	char priv_key[8192] = {0};
	int has_hint = 0;
	int has_pub = 0;
	int has_priv = 0;

	if (vault_json_get_str(body, body_len, "masterPasswordHash", new_pw, sizeof(new_pw)) != 0 || new_pw[0] == '\0') {
		vault_resp_err(resp, 400, "masterPasswordHash is required.");
		return 1;
	}
	if ((vault_json_get_str(body, body_len, "key", akey, sizeof(akey)) != 0 &&
	     vault_json_get_str(body, body_len, "userSymmetricKey", akey, sizeof(akey)) != 0) ||
	    akey[0] == '\0') {
		vault_resp_err(resp, 400, "key is required.");
		return 1;
	}
	if (vault_json_get_str(body, body_len, "masterPasswordHint", hint, sizeof(hint)) == 0 && hint[0] != '\0') {
		has_hint = 1;
	}

	size_t keys_len = 0;
	char *keys_raw = vault_json_get_raw(body, body_len, "keys", &keys_len);
	if (keys_raw && keys_len > 0 && keys_raw[0] == '{') {
		if (vault_json_get_str(keys_raw, keys_len, "publicKey", pub_key, sizeof(pub_key)) == 0 && pub_key[0] != '\0') {
			has_pub = 1;
		}
		if (vault_json_get_str(keys_raw, keys_len, "encryptedPrivateKey", priv_key, sizeof(priv_key)) == 0 &&
		    priv_key[0] != '\0') {
			has_priv = 1;
		}
	}
	free(keys_raw);

	int64_t kdf_type = 0;
	int64_t kdf_iter = (int64_t)VAULT_SERVER_KDF_ITER;
	int64_t kdf_mem = 0;
	int64_t kdf_par = 0;
	if (vault_json_get_int(body, body_len, "kdf", &kdf_type) != 0) {
		(void)vault_json_get_int(body, body_len, "kdfType", &kdf_type);
	}
	int has_iter = vault_json_get_int(body, body_len, "kdfIterations", &kdf_iter) == 0;
	int has_mem = vault_json_get_int(body, body_len, "kdfMemory", &kdf_mem) == 0;
	int has_par = vault_json_get_int(body, body_len, "kdfParallelism", &kdf_par) == 0;
	if (kdf_type == 0) {
		if (!has_iter) kdf_iter = (int64_t)VAULT_SERVER_KDF_ITER;
		if (kdf_iter < 100000 || kdf_iter > 2000000) {
			vault_resp_err(resp, 400, "Invalid PBKDF2 iterations.");
			return 1;
		}
		has_mem = 0;
		has_par = 0;
	} else if (kdf_type == 1) {
		if (!has_iter || kdf_iter < 2 || kdf_iter > 10 || !has_mem || kdf_mem < 15 || kdf_mem > 1024 || !has_par ||
		    kdf_par < 1 || kdf_par > 16) {
			vault_resp_err(resp, 400, "Invalid Argon2id KDF parameters.");
			return 1;
		}
	} else {
		vault_resp_err(resp, 400, "Unsupported KDF type.");
		return 1;
	}

	uint8_t salt[64];
	uint8_t pw_hash[32];
	if (vault_random_bytes(salt, sizeof(salt)) != 0 ||
	    vault_pbkdf2_sha256(new_pw, strlen(new_pw), salt, sizeof(salt), VAULT_SERVER_KDF_ITER, pw_hash) != 0) {
		vault_resp_err(resp, 500, "Failed to hash password.");
		return 1;
	}

	char new_stamp[37];
	char now_ts[32];
	vault_uuid_v4(new_stamp);
	vault_now_sqlite(now_ts);

	int updated = 0;
	pthread_mutex_lock(&st->db_mu);
	sqlite3_stmt *stmt = NULL;
	const char *upd_sql =
	    "UPDATE users SET password_hash = ?1, salt = ?2, password_iterations = ?3, akey = ?4, "
	    "client_kdf_type = ?5, client_kdf_iter = ?6, client_kdf_memory = ?7, client_kdf_parallelism = ?8, "
	    "password_hint = COALESCE(?9, password_hint), public_key = COALESCE(?10, public_key), "
	    "private_key = COALESCE(?11, private_key), security_stamp = ?12, updated_at = ?13 WHERE uuid = ?14";
	if (st->sql.prepare_v2(st->db, upd_sql, -1, &stmt, NULL) == HW_SQLITE_OK) {
		st->sql.bind_blob(stmt, 1, pw_hash, sizeof(pw_hash), HW_SQLITE_TRANSIENT);
		st->sql.bind_blob(stmt, 2, salt, sizeof(salt), HW_SQLITE_TRANSIENT);
		st->sql.bind_int(stmt, 3, (int)VAULT_SERVER_KDF_ITER);
		st->sql.bind_text(stmt, 4, akey, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_int(stmt, 5, (int)kdf_type);
		st->sql.bind_int(stmt, 6, (int)kdf_iter);
		if (has_mem) {
			st->sql.bind_int64(stmt, 7, kdf_mem);
		} else {
			st->sql.bind_null(stmt, 7);
		}
		if (has_par) {
			st->sql.bind_int64(stmt, 8, kdf_par);
		} else {
			st->sql.bind_null(stmt, 8);
		}
		if (has_hint) {
			st->sql.bind_text(stmt, 9, hint, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(stmt, 9);
		}
		if (has_pub) {
			st->sql.bind_text(stmt, 10, pub_key, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(stmt, 10);
		}
		if (has_priv) {
			st->sql.bind_text(stmt, 11, priv_key, -1, HW_SQLITE_TRANSIENT);
		} else {
			st->sql.bind_null(stmt, 11);
		}
		st->sql.bind_text(stmt, 12, new_stamp, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 13, now_ts, -1, HW_SQLITE_TRANSIENT);
		st->sql.bind_text(stmt, 14, claims.user_uuid, -1, HW_SQLITE_TRANSIENT);
		if (st->sql.step(stmt) == HW_SQLITE_DONE) updated = 1;
		st->sql.finalize(stmt);
	}
	pthread_mutex_unlock(&st->db_mu);

	if (!updated) {
		vault_resp_err(resp, 500, "Failed to set password.");
		return 1;
	}
	return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
}

static int handle_now(hw_app_http_resp *resp) {
	char now_sql[32];
	char now_iso[40];
	vault_now_sqlite(now_sql);
	vault_sqlite_to_iso8601(now_sql, now_iso);
	char json[64];
	int n = snprintf(json, sizeof(json), "\"%s\"", now_iso);
	if (n < 0 || (size_t)n >= sizeof(json)) return -1;
	return vault_resp_json(resp, 200, json, (size_t)n) == 0 ? 1 : -1;
}

// ---- Auth HTTP router -------------------------------------------------------------------------

int vault_handle_auth_http(vault_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (!st || !req || !req->method || !req->path || !resp) return 0;

	const char *m = req->method;
	const char *p = req->path;

	if (strcmp(m, "GET") == 0 && strcmp(p, "/api/config") == 0) {
		return handle_config(st, req, resp);
	}
	if (strcmp(m, "GET") == 0 && strcmp(p, "/api/now") == 0) {
		return handle_now(resp);
	}
	if (strcmp(m, "GET") == 0 && strcmp(p, "/api/devices/knowndevice") == 0) {
		return vault_resp_json(resp, 200, "false", 5) == 0 ? 1 : -1;
	}
	if (strcmp(m, "GET") == 0 && strcmp(p, "/api/devices") == 0) {
		return handle_devices_list(st, req, resp);
	}
	if (strcmp(m, "GET") == 0 && (strcmp(p, "/api/auth-requests/pending") == 0 ||
	                              strcmp(p, "/api/auth-requests") == 0 || strcmp(p, "/api/tasks") == 0)) {
		return handle_empty_auth_list(st, req, resp);
	}
	if ((strcmp(m, "GET") == 0 || strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) &&
	    strcmp(p, "/api/settings/domains") == 0) {
		return handle_settings_domains(st, req, resp);
	}
	if (strcmp(m, "GET") == 0 && strncmp(p, "/api/devices/identifier/", 24) == 0) {
		return handle_device_obj(st, req, resp, p + 24);
	}
	if ((strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) && strncmp(p, "/api/devices/identifier/", 24) == 0) {
		return handle_device_token_noop(st, req, resp);
	}
	if (strcmp(m, "PUT") == 0 && strncmp(p, "/api/devices/", 13) == 0) {
		const char *rest = p + 13;
		const char *slash = strchr(rest, '/');
		if (slash && strcmp(slash + 1, "keys") == 0) {
			char dev_id[64];
			size_t n = (size_t)(slash - rest);
			if (n >= sizeof(dev_id)) n = sizeof(dev_id) - 1;
			memcpy(dev_id, rest, n);
			dev_id[n] = '\0';
			return handle_device_obj(st, req, resp, dev_id);
		}
	}
	if (strcmp(m, "POST") == 0 && (strcmp(p, "/api/devices/lost-trust") == 0 ||
	                               strcmp(p, "/api/devices/untrust") == 0 || strcmp(p, "/api/events/collect") == 0)) {
		return handle_device_token_noop(st, req, resp);
	}
	if (strcmp(m, "GET") == 0 && strncmp(p, "/api/users/", 11) == 0) {
		const char *rest = p + 11;
		const char *slash = strchr(rest, '/');
		if (slash && strcmp(slash + 1, "public-key") == 0) {
			size_t id_len = (size_t)(slash - rest);
			if (valid_id_segment(rest, id_len)) {
				char target_id[64];
				memcpy(target_id, rest, id_len);
				target_id[id_len] = '\0';
				return handle_user_public_key(st, req, resp, target_id);
			}
			vault_resp_err(resp, 400, "Invalid user ID.");
			return 1;
		}
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/password-hint") == 0) {
		return vault_resp_json(resp, 200, "", 0) == 0 ? 1 : -1;
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/verify-password") == 0) {
		return handle_verify_password(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/password") == 0) {
		return handle_accounts_password(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/set-password") == 0) {
		return handle_accounts_set_password(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/email-token") == 0) {
		return handle_accounts_email_token(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/email") == 0) {
		return handle_accounts_email(st, req, resp);
	}
	if (strcmp(m, "GET") == 0 && strcmp(p, "/api/accounts/key-management/key-rotation-data") == 0) {
		return handle_accounts_key_rotation_data(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/key-management/rotate-user-account-keys") == 0) {
		return handle_accounts_rotate_keys(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/kdf") == 0) {
		return handle_accounts_kdf(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/security-stamp") == 0) {
		return handle_accounts_security_stamp(st, req, resp);
	}
	if ((strcmp(m, "DELETE") == 0 && strcmp(p, "/api/accounts") == 0) ||
	    (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/delete") == 0)) {
		return handle_accounts_delete(st, req, resp);
	}
	if (strcmp(m, "PUT") == 0 && strcmp(p, "/api/accounts/avatar") == 0) {
		return handle_accounts_avatar(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/api-key") == 0) {
		return handle_accounts_api_key(st, req, resp, 0);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/accounts/rotate-api-key") == 0) {
		return handle_accounts_api_key(st, req, resp, 1);
	}
	if (strcmp(m, "POST") == 0 &&
	    (strcmp(p, "/identity/accounts/prelogin") == 0 || strcmp(p, "/identity/accounts/prelogin/password") == 0 ||
	     strcmp(p, "/api/accounts/prelogin") == 0 || strcmp(p, "/api/accounts/prelogin/password") == 0)) {
		return handle_prelogin(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/identity/connect/token") == 0) {
		return handle_connect_token(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && (strcmp(p, "/identity/accounts/register/send-verification-email") == 0 ||
	                               strcmp(p, "/api/accounts/register/send-verification-email") == 0)) {
		return handle_register_send_verification(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && (strcmp(p, "/identity/accounts/register/verification-email-clicked") == 0 ||
	                               strcmp(p, "/api/accounts/register/verification-email-clicked") == 0)) {
		return handle_register_email_clicked(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 &&
	    (strcmp(p, "/api/accounts/register") == 0 || strcmp(p, "/identity/accounts/register") == 0 ||
	     strcmp(p, "/identity/accounts/register/finish") == 0)) {
		return handle_register(st, req, resp);
	}
	if ((strcmp(m, "GET") == 0 || strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) &&
	    strcmp(p, "/api/accounts/profile") == 0) {
		return handle_profile(st, req, resp);
	}
	if (strcmp(m, "GET") == 0 && strcmp(p, "/api/accounts/revision-date") == 0) {
		return handle_revision_date(st, req, resp);
	}
	if ((strcmp(m, "GET") == 0 || strcmp(m, "POST") == 0) && strcmp(p, "/api/accounts/keys") == 0) {
		return handle_keys(st, req, resp);
	}
	if (strcmp(m, "GET") == 0 && strcmp(p, "/api/two-factor") == 0) {
		return handle_twofactor_list(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/two-factor/get-authenticator") == 0) {
		return handle_twofactor_get_auth(st, req, resp);
	}
	if ((strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) && strcmp(p, "/api/two-factor/authenticator") == 0) {
		return handle_twofactor_put_auth(st, req, resp);
	}
	if ((strcmp(m, "PUT") == 0 || strcmp(m, "POST") == 0) && strcmp(p, "/api/two-factor/disable") == 0) {
		return handle_twofactor_disable(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/two-factor/get-recover") == 0) {
		return handle_twofactor_get_recover(st, req, resp);
	}
	if (strcmp(m, "POST") == 0 && strcmp(p, "/api/two-factor/recover") == 0) {
		return handle_twofactor_recover(st, req, resp);
	}
	return 0;
}
