/*
 * server/acme_client.h implementation: native C11 ACME v2 (RFC 8555) HTTP-01 client,
 * domain eligibility gate, distributed lock + challenge coordination, OpenResty-compatible
 * JSON Redis storage, and background issuance + 30-day renewal worker thread.
 */
#include "acme_client.h"

#include "byod_router.h"

#ifdef HW_HAVE_OPENSSL

#include "holywisp/base64.h"
#include "holywisp/buf.h"
#include "holywisp/cert.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/net.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <netdb.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ecdsa.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <sys/socket.h>

#define ACME_TAG           "acme"
#define ACME_QUEUE_CAP     1024
#define ACME_DOMAINS_MAX   4096
#define ACME_NEG_CAP       512
#define ACME_NEG_TTL_MS    60000ULL
#define ACME_CHAL_MAX      64
#define ACME_HTTP_MAX_BODY (1024u * 1024u)
#define ACME_HTTP_MAX_HDR  (64u * 1024u)

typedef struct acme_neg_entry {
	char domain[256];
	uint64_t expires_at_ms;
} acme_neg_entry;

typedef struct acme_domain_state {
	char domain[256];
	int queued;
	int in_flight;
	uint32_t failures;
	uint64_t backoff_until_ms;
	uint64_t last_touch_ms;
	uint64_t next_check_ms;
	int64_t cert_not_after;
} acme_domain_state;

typedef struct acme_challenge_slot {
	char token[128];
	char key_auth[256];
	uint64_t expires_at_ms;
} acme_challenge_slot;

struct hw_acme_client {
	hw_acme_config cfg;
	hw_redis *redis;
	SSL_CTX *http_ssl_ctx;

	// Worker queue + per-domain backoff state (protected by `mu`; never held across network I/O).
	pthread_mutex_t mu;
	pthread_cond_t cond;
	char queue[ACME_QUEUE_CAP][256];
	size_t q_head;
	size_t q_tail;
	size_t q_count;
	acme_domain_state *domains;
	size_t domain_count;
	size_t domain_cap;
	acme_neg_entry neg_cache[ACME_NEG_CAP];
	size_t neg_count;
	size_t neg_cursor;
	int stop;
	int started;
	pthread_t th;

	// Runtime wiring updates (protected by `wire_mu`).
	pthread_mutex_t wire_mu;
	hw_site_table *sites;
	hw_tls_tcp_ctx *tls_ctx;
	hw_acme_invalidate_cb on_cert_ready;
	void *on_cert_ready_ud;

	// Active HTTP-01 challenges in memory (protected by `chal_mu`).
	pthread_mutex_t chal_mu;
	acme_challenge_slot challenges[ACME_CHAL_MAX];
	size_t challenge_count;

	// Serializes ACME directory/account/order protocol state (protected by `work_mu`).
	pthread_mutex_t work_mu;
	EVP_PKEY *acct_key;
	char jwk_json[256];
	char thumbprint[64];
	char dir_new_nonce[512];
	char dir_new_account[512];
	char dir_new_order[512];
	char account_url[512];
	char nonce[256];
	char instance_token[33];
};

// ---- Lookup tables ---------------------------------------------------------------------------

static const char ACME_HEX_LOWER[] = "0123456789abcdef";

static const uint8_t ACME_WS_LUT[256] = {
	[' '] = 1, ['\t'] = 1, ['\r'] = 1, ['\n'] = 1,
};

static const int8_t ACME_HEX_VAL_LUT[256] = {
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,-1,-1,-1,-1,-1,-1,
	-1,10,11,12,13,14,15,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,10,11,12,13,14,15,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
	-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
};

// RFC 1035/6066 domain char map: returns lowercase char for valid label char, 0 otherwise.
static const uint8_t ACME_DOM_LUT[256] = {
	['-'] = '-', ['.'] = '.',
	['0'] = '0', ['1'] = '1', ['2'] = '2', ['3'] = '3', ['4'] = '4',
	['5'] = '5', ['6'] = '6', ['7'] = '7', ['8'] = '8', ['9'] = '9',
	['A'] = 'a', ['B'] = 'b', ['C'] = 'c', ['D'] = 'd', ['E'] = 'e',
	['F'] = 'f', ['G'] = 'g', ['H'] = 'h', ['I'] = 'i', ['J'] = 'j',
	['K'] = 'k', ['L'] = 'l', ['M'] = 'm', ['N'] = 'n', ['O'] = 'o',
	['P'] = 'p', ['Q'] = 'q', ['R'] = 'r', ['S'] = 's', ['T'] = 't',
	['U'] = 'u', ['V'] = 'v', ['W'] = 'w', ['X'] = 'x', ['Y'] = 'y', ['Z'] = 'z',
	['a'] = 'a', ['b'] = 'b', ['c'] = 'c', ['d'] = 'd', ['e'] = 'e',
	['f'] = 'f', ['g'] = 'g', ['h'] = 'h', ['i'] = 'i', ['j'] = 'j',
	['k'] = 'k', ['l'] = 'l', ['m'] = 'm', ['n'] = 'n', ['o'] = 'o',
	['p'] = 'p', ['q'] = 'q', ['r'] = 'r', ['s'] = 's', ['t'] = 't',
	['u'] = 'u', ['v'] = 'v', ['w'] = 'w', ['x'] = 'x', ['y'] = 'y', ['z'] = 'z',
};

static const uint8_t *find_crlf_acme(const uint8_t *buf, size_t len) {
	if (len < 2) return NULL;
	const uint8_t *p = buf;
	const uint8_t *end = buf + len - 1;
	while (p < end) {
		const uint8_t *cr = memchr(p, '\r', (size_t)(end - p));
		if (!cr) return NULL;
		if (cr[1] == '\n') return cr;
		p = cr + 1;
	}
	return NULL;
}

static size_t find_hdr_end_acme(const uint8_t *buf, size_t len) {
	if (len < 4) return 0;
	const uint8_t *p = buf;
	const uint8_t *end = buf + len - 3;
	while (p < end) {
		const uint8_t *cr = memchr(p, '\r', (size_t)(end - p));
		if (!cr) return 0;
		if (cr[1] == '\n' && cr[2] == '\r' && cr[3] == '\n') return (size_t)(cr - buf) + 4u;
		p = cr + 1;
	}
	return 0;
}

static void acme_copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	size_t len = src ? strlen(src) : 0;
	if (len >= cap) len = cap - 1;
	if (len > 0) memcpy(dst, src, len);
	dst[len] = '\0';
}

// ---- Base64url & JSON helpers ----------------------------------------------------------------

static int b64url_encode(const uint8_t *in, size_t len, char *out, size_t cap) {
	size_t std_cap = HW_BASE64_LEN(len);
	char stack_tmp[256];
	char *heap_tmp = NULL;
	char *tmp = (std_cap <= sizeof(stack_tmp)) ? stack_tmp : (heap_tmp = malloc(std_cap));
	if (!tmp) return -1;
	size_t n = hw_base64_encode(in, len, tmp, std_cap);
	if (n == 0 && len > 0) {
		free(heap_tmp);
		return -1;
	}
	while (n > 0 && tmp[n - 1] == '=') n--;
	if (n + 1 > cap) {
		free(heap_tmp);
		return -1;
	}
	for (size_t i = 0; i < n; i++) {
		char ch = tmp[i];
		out[i] = (ch == '+') ? '-' : ((ch == '/') ? '_' : ch);
	}
	out[n] = '\0';
	free(heap_tmp);
	return 0;
}

static int buf_append_str(hw_buf *b, const char *s) {
	return hw_buf_append(b, s, strlen(s));
}

static int buf_append_json_str(hw_buf *b, const char *s, size_t len) {
	if (hw_buf_reserve(b, len + 2) != 0) return -1;
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	size_t i = 0;
	while (i < len) {
		size_t run = i;
		while (i < len) {
			unsigned char ch = (unsigned char)s[i];
			if (ch < 0x20 || ch == 0x7f || ch == '"' || ch == '\\') break;
			i++;
		}
		if (i > run && hw_buf_append(b, s + run, i - run) != 0) return -1;
		if (i >= len) break;
		unsigned char ch = (unsigned char)s[i++];
		switch (ch) {
		case '"':
			if (hw_buf_append(b, "\\\"", 2) != 0) return -1;
			break;
		case '\\':
			if (hw_buf_append(b, "\\\\", 2) != 0) return -1;
			break;
		case '\n':
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
			break;
		case '\r':
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
			break;
		case '\t':
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
			break;
		default: {
			char esc[6] = {'\\', 'u', '0', '0', ACME_HEX_LOWER[(ch >> 4) & 0xf], ACME_HEX_LOWER[ch & 0xf]};
			if (hw_buf_append(b, esc, sizeof(esc)) != 0) return -1;
			break;
		}
		}
	}
	return hw_buf_append_u8(b, '"');
}

static size_t json_skip_ws(const char *s, size_t len, size_t i) {
	while (i < len && ACME_WS_LUT[(unsigned char)s[i]]) i++;
	return i;
}

static size_t json_skip_string(const char *s, size_t len, size_t i) {
	if (i >= len || s[i] != '"') return len;
	i++;
	while (i < len) {
		if (s[i] == '\\' && i + 1 < len) {
			i += 2;
		} else if (s[i] == '"') {
			return i + 1;
		} else {
			i++;
		}
	}
	return len;
}

static size_t json_skip_value(const char *s, size_t len, size_t i) {
	i = json_skip_ws(s, len, i);
	if (i >= len) return len;
	if (s[i] == '"') return json_skip_string(s, len, i);
	if (s[i] == '{' || s[i] == '[') {
		int depth = 0;
		while (i < len) {
			if (s[i] == '"') {
				i = json_skip_string(s, len, i);
				continue;
			}
			if (s[i] == '{' || s[i] == '[') {
				depth++;
			} else if (s[i] == '}' || s[i] == ']') {
				depth--;
				if (depth <= 0) return i + 1;
			}
			i++;
		}
		return len;
	}
	while (i < len && s[i] != ',' && s[i] != '}' && s[i] != ']' && !ACME_WS_LUT[(unsigned char)s[i]]) {
		i++;
	}
	return i;
}

static char *json_decode_string_at(const char *s, size_t len, size_t i, size_t *out_len) {
	if (i >= len || s[i] != '"') return NULL;
	i++;
	size_t start = i;
	// Single-alloc upper bound: JSON unescaping never expands length.
	char *res = malloc(len - start + 1);
	if (!res) return NULL;
	size_t olen = 0;
	while (i < len && s[i] != '"') {
		if (s[i] == '\\') {
			i++;
			if (i >= len) goto fail;
			char esc = s[i++];
			switch (esc) {
			case '"':
			case '\\':
			case '/':
				res[olen++] = esc;
				break;
			case 'b':
				res[olen++] = '\b';
				break;
			case 'f':
				res[olen++] = '\f';
				break;
			case 'n':
				res[olen++] = '\n';
				break;
			case 'r':
				res[olen++] = '\r';
				break;
			case 't':
				res[olen++] = '\t';
				break;
			case 'u': {
				if (i + 4 > len) goto fail;
				int8_t h0 = ACME_HEX_VAL_LUT[(unsigned char)s[i]];
				int8_t h1 = ACME_HEX_VAL_LUT[(unsigned char)s[i + 1]];
				int8_t h2 = ACME_HEX_VAL_LUT[(unsigned char)s[i + 2]];
				int8_t h3 = ACME_HEX_VAL_LUT[(unsigned char)s[i + 3]];
				if ((h0 | h1 | h2 | h3) < 0) goto fail;
				unsigned cp = (unsigned)(((int)h0 << 12) | ((int)h1 << 8) | ((int)h2 << 4) | (int)h3);
				i += 4;
				res[olen++] = (cp < 0x80) ? (char)cp : '?';
				break;
			}
			default:
				goto fail;
			}
		} else {
			size_t run = i;
			while (i < len && s[i] != '"' && s[i] != '\\') i++;
			size_t rlen = i - run;
			memcpy(res + olen, s + run, rlen);
			olen += rlen;
		}
	}
	if (i >= len || s[i] != '"') goto fail;
	res[olen] = '\0';
	if (out_len) *out_len = olen;
	return res;
fail:
	free(res);
	return NULL;
}

// Find top-level key `key` inside JSON object `obj[0..len)` and return the start/end indices
// of its raw JSON value. Returns 1 if found, 0 if not found.
static int json_find_top_value(const char *obj, size_t len, const char *key, size_t *val_start, size_t *val_end) {
	size_t i = json_skip_ws(obj, len, 0);
	if (i >= len || obj[i] != '{') return 0;
	i++;
	size_t klen = strlen(key);
	while (i < len) {
		i = json_skip_ws(obj, len, i);
		if (i >= len || obj[i] == '}') break;
		if (obj[i] == ',') {
			i++;
			continue;
		}
		if (obj[i] != '"') break;
		size_t key_len_dec = 0;
		char *kdec = json_decode_string_at(obj, len, i, &key_len_dec);
		i = json_skip_string(obj, len, i);
		i = json_skip_ws(obj, len, i);
		if (i >= len || obj[i] != ':') {
			free(kdec);
			break;
		}
		i = json_skip_ws(obj, len, i + 1);
		size_t vs = i;
		size_t ve = json_skip_value(obj, len, vs);
		int match = (kdec && key_len_dec == klen && memcmp(kdec, key, klen) == 0);
		free(kdec);
		if (match) {
			*val_start = vs;
			*val_end = ve;
			return 1;
		}
		i = ve;
	}
	return 0;
}

static int json_copy_top_string(const char *obj, size_t len, const char *key, char *out, size_t cap) {
	size_t vs = 0, ve = 0;
	if (!json_find_top_value(obj, len, key, &vs, &ve)) return -1;
	size_t dlen = 0;
	char *val = json_decode_string_at(obj, ve, vs, &dlen);
	if (!val) return -1;
	if (dlen + 1 > cap) {
		free(val);
		return -1;
	}
	memcpy(out, val, dlen + 1);
	free(val);
	return 0;
}

// ---- Domain validation & eligibility gate ----------------------------------------------------

int hw_acme_validate_domain(const char *domain, char out[256]) {
	if (!domain || !*domain) return -1;

	size_t n = 0;
	while (domain[n] != '\0') {
		unsigned char ch = (unsigned char)domain[n];
		if (ch <= 0x20 || ch >= 0x7f || n >= 255) return -1;
		n++;
	}

	// Allow at most one trailing DNS root dot.
	if (n > 0 && domain[n - 1] == '.') n--;
	if (n == 0 || n >= 254) return -1;
	if (domain[0] == '.' || domain[n - 1] == '.') return -1;

	char norm[256];
	size_t label_len = 0;
	int label_count = 1;
	int last_label_all_digits = 1;

	for (size_t i = 0; i < n; i++) {
		uint8_t mapped = ACME_DOM_LUT[(unsigned char)domain[i]];
		if (!mapped) return -1;
		if (mapped == '.') {
			if (label_len == 0 || norm[i - 1] == '-') return -1;
			norm[i] = '.';
			label_len = 0;
			label_count++;
			last_label_all_digits = 1;
		} else {
			if (mapped == '-' && label_len == 0) return -1;
			if (++label_len > 63) return -1;
			norm[i] = (char)mapped;
			if (mapped < '0' || mapped > '9') last_label_all_digits = 0;
		}
	}
	if (label_len == 0 || norm[n - 1] == '-') return -1;
	norm[n] = '\0';

	// Require at least two labels (reject single-label names like "localhost") and reject IP
	// literals (all-numeric TLD or 0x-prefixed final label catches dotted IPv4 and hex/octal IP
	// forms; inet_pton catches any IPv4/IPv6 literal).
	if (label_count < 2 || last_label_all_digits) return -1;
	const char *last_label = norm + n - label_len;
	if (label_len >= 2 && last_label[0] == '0' && last_label[1] == 'x') return -1;

	struct in_addr v4;
	struct in6_addr v6;
	if (inet_pton(AF_INET, norm, &v4) == 1 || inet_pton(AF_INET6, norm, &v6) == 1) return -1;

	if (out) memcpy(out, norm, n + 1);
	return 0;
}

static int site_table_allows_domain(const hw_site_table *st, const char *norm) {
	if (!st || st->count <= 0) return 0;
	size_t nlen = strlen(norm);
	for (int i = 0; i < st->count; i++) {
		const hw_site *s = &st->sites[i];
		// Check explicit server_names (including wildcards like *.fracit.al in s->hosts),
		// regardless of default_server/catch_all, while never matching catch-all "_" or "*".
		if (s->hosts.count > 0 && hw_hostlist_allows(&s->hosts, norm, nlen)) return 1;
	}
	return 0;
}

static int is_internal_hostname(const char *norm) {
	static const struct {
		const char *s;
		size_t len;
	} suffixes[] = {
	    {".internal", 9}, {".local", 6}, {".localhost", 10}, {".lan", 4}, {".invalid", 8},
	    {".arpa", 5}, {".localdomain", 12}, {".test", 5}, {".example", 8}, {".corp", 5},
	};
	size_t nlen = strlen(norm);
	for (size_t i = 0; i < HW_ARRAY_LEN(suffixes); i++) {
		size_t slen = suffixes[i].len;
		if (nlen > slen && memcmp(norm + nlen - slen, suffixes[i].s, slen) == 0) return 1;
	}
	return 0;
}

int hw_acme_domain_eligible(hw_acme_client *c, const char *domain, char norm_out[256]) {
	if (!c || !domain) return 0;
	char norm[256];
	if (hw_acme_validate_domain(domain, norm) != 0) return 0;
	if (norm_out) memcpy(norm_out, norm, strlen(norm) + 1);
	if (is_internal_hostname(norm)) return 0;
	// Prevent recursive crawler probes like www.www.foo.int.eli.gift from burning ACME quota.
	if (strncmp(norm, "www.www.", 8) == 0) return 0;

	// 1. Configured explicit server_name check.
	pthread_mutex_lock(&c->wire_mu);
	hw_site_table *st = c->sites;
	if (st) atomic_fetch_add_explicit(&st->refs, 1, memory_order_relaxed);
	pthread_mutex_unlock(&c->wire_mu);

	int matched = site_table_allows_domain(st, norm);
	hw_site_table_unref(st);
	if (matched) return 1;

	// 2. Redis linkroute:v1 hash check across rightmost parent suffixes (never bare TLD).
	if (c->redis) {
		size_t nlen = strlen(norm);
		const char *cands[64];
		size_t cand_lens[64];
		int total_cands = 0;
		const char *cur = norm;
		const char *end = norm + nlen;
		while (cur < end && total_cands < 64) {
			const char *dot = memchr(cur, '.', (size_t)(end - cur));
			if (!dot) break; // stop before bare TLD
			cands[total_cands] = cur;
			cand_lens[total_cands] = (size_t)(end - cur);
			total_cands++;
			cur = dot + 1;
		}
		const char *argv[12];
		size_t alen[12];
		argv[0] = "HMGET";
		alen[0] = 5;
		argv[1] = c->cfg.linkroute_key[0] ? c->cfg.linkroute_key : "linkroute:v1";
		alen[1] = strlen(argv[1]);
		int argc = 2;
		int start = total_cands > 8 ? (total_cands - 8) : 0;
		for (int i = start; i < total_cands && argc < 10; i++) {
			if (cand_lens[i] == 7 && memcmp(cands[i], "__ready", 7) == 0) continue;
			argv[argc] = cands[i];
			alen[argc] = cand_lens[i];
			argc++;
		}
		if (argc > 2) {
			hw_resp_value rep;
			memset(&rep, 0, sizeof(rep));
			if (hw_redis_cmd(c->redis, argc, argv, alen, &rep) == 0 && rep.type == HW_RESP_ARRAY) {
				int eligible = 0;
				for (size_t i = 0; i < rep.count; i++) {
					const hw_resp_value *v = &rep.elems[i];
					if ((v->type == HW_RESP_BULK_STRING || v->type == HW_RESP_SIMPLE_STRING) && v->str && v->len > 0) {
						eligible = 1;
						break;
					}
				}
				hw_resp_value_free(&rep);
				if (eligible) return 1;
			} else {
				hw_resp_value_free(&rep);
			}
		}
	}

	// 3. Auto-resolve BYOD CNAME chain (byod.fracit.al, byod.abstracteducation.loan,
	// byod.splash.best, byod.holyunb.locker, byod.stomp.fracit.al).
	char cname_site[HW_BYOD_SITE_MAX];
	if (hw_byod_resolve_cname(norm, cname_site, sizeof(cname_site)) == 1) return 1;
	return 0;
}

// ---- HTTP/1.1 client over OpenSSL / POSIX socket ---------------------------------------------

typedef struct acme_http_resp {
	int status;
	char replay_nonce[256];
	char location[512];
	hw_buf body;
} acme_http_resp;

static void acme_http_resp_free(acme_http_resp *r) {
	if (!r) return;
	hw_buf_free(&r->body);
}

static int parse_http_url(const char *url, int *use_tls, char *host, size_t host_cap, char *port, size_t port_cap,
                          char *host_hdr, size_t hdr_cap, char *path, size_t path_cap) {
	if (!url || !*url) return -1;
	// Reject control bytes, whitespace (including CR/LF), and non-ASCII anywhere in the URL.
	for (const char *u = url; *u; u++) {
		unsigned char ch = (unsigned char)*u;
		if (ch <= 0x20 || ch >= 0x7f) return -1;
	}
	const char *p = NULL;
	if (strncmp(url, "https://", 8) == 0) {
		*use_tls = 1;
		p = url + 8;
	} else if (strncmp(url, "http://", 7) == 0) {
		*use_tls = 0;
		p = url + 7;
	} else {
		return -1;
	}

	const char *slash = strchr(p, '/');
	const char *auth_end = slash ? slash : (p + strlen(p));
	if (auth_end == p) return -1;

	size_t auth_len = (size_t)(auth_end - p);
	if (auth_len >= hdr_cap) return -1;
	memcpy(host_hdr, p, auth_len);
	host_hdr[auth_len] = '\0';

	if (p[0] == '[') {
		const char *rb = memchr(p, ']', auth_len);
		if (!rb || rb == p + 1) return -1;
		size_t hlen = (size_t)(rb - (p + 1));
		if (hlen >= host_cap) return -1;
		memcpy(host, p + 1, hlen);
		host[hlen] = '\0';
		if (rb + 1 < auth_end) {
			if (rb[1] != ':') return -1;
			size_t plen = (size_t)(auth_end - (rb + 2));
			if (plen == 0 || plen >= port_cap) return -1;
			memcpy(port, rb + 2, plen);
			port[plen] = '\0';
		} else {
			snprintf(port, port_cap, "%s", *use_tls ? "443" : "80");
		}
	} else {
		const char *colon = memchr(p, ':', auth_len);
		size_t hlen = colon ? (size_t)(colon - p) : auth_len;
		if (hlen == 0 || hlen >= host_cap) return -1;
		memcpy(host, p, hlen);
		host[hlen] = '\0';
		if (colon) {
			size_t plen = (size_t)(auth_end - (colon + 1));
			if (plen == 0 || plen >= port_cap) return -1;
			memcpy(port, colon + 1, plen);
			port[plen] = '\0';
		} else {
			snprintf(port, port_cap, "%s", *use_tls ? "443" : "80");
		}
	}

	if (slash && *slash) {
		if (strlen(slash) >= path_cap) return -1;
		snprintf(path, path_cap, "%s", slash);
	} else {
		snprintf(path, path_cap, "/");
	}
	return 0;
}

static int poll_wait_deadline(int fd, short events, uint64_t deadline_ms) {
	for (;;) {
		uint64_t now = hw_now_ms();
		if (now >= deadline_ms) {
			errno = ETIMEDOUT;
			return -1;
		}
		int rem = (int)HW_MIN(deadline_ms - now, (uint64_t)INT_MAX);
		struct pollfd pfd = {.fd = fd, .events = events, .revents = 0};
		int rc = poll(&pfd, 1, rem);
		if (rc < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (rc == 0) {
			errno = ETIMEDOUT;
			return -1;
		}
		return 1;
	}
}

static int acme_directory_is_loopback(const char *dir_url) {
	int use_tls = 0;
	char host[256], port[16], host_hdr[300], path[512];
	if (parse_http_url(dir_url, &use_tls, host, sizeof(host), port, sizeof(port), host_hdr, sizeof(host_hdr), path,
	                   sizeof(path)) != 0) {
		return 0;
	}
	return strcmp(host, "127.0.0.1") == 0 || strcasecmp(host, "localhost") == 0 || strcmp(host, "::1") == 0;
}

static int dial_tcp_timeout(const char *host, const char *port, uint64_t deadline_ms, int require_public) {
	// Fast path for literal IPv4/IPv6 addresses (skips getaddrinfo).
	{
		unsigned long pval = 0;
		int pok = 1;
		for (const char *pp = port; *pp; pp++) {
			unsigned d = (unsigned)(*pp - '0');
			if (d > 9u || pval > 65535u) {
				pok = 0;
				break;
			}
			pval = pval * 10u + d;
		}
		if (pok && pval > 0 && pval <= 65535u) {
			struct sockaddr_in sa4;
			memset(&sa4, 0, sizeof(sa4));
			if (inet_pton(AF_INET, host, &sa4.sin_addr) == 1) {
				sa4.sin_family = AF_INET;
				sa4.sin_port = htons((uint16_t)pval);
				if (require_public && hw_addr_classify((const struct sockaddr *)&sa4) != HW_ADDR_PUBLIC) return -1;
				int s = hw_sys_socket(AF_INET, SOCK_STREAM, 0, 1);
				if (s < 0) return -1;
				int rc = connect(s, (const struct sockaddr *)&sa4, sizeof(sa4));
				if (rc == 0) return s;
				if (errno == EINPROGRESS && poll_wait_deadline(s, POLLOUT, deadline_ms) > 0) {
					int soerr = 0;
					socklen_t slen = sizeof(soerr);
					if (getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &slen) == 0 && soerr == 0) return s;
				}
				close(s);
				return -1;
			}
			struct sockaddr_in6 sa6;
			memset(&sa6, 0, sizeof(sa6));
			if (inet_pton(AF_INET6, host, &sa6.sin6_addr) == 1) {
				sa6.sin6_family = AF_INET6;
				sa6.sin6_port = htons((uint16_t)pval);
				if (require_public && hw_addr_classify((const struct sockaddr *)&sa6) != HW_ADDR_PUBLIC) return -1;
				int s = hw_sys_socket(AF_INET6, SOCK_STREAM, 0, 1);
				if (s < 0) return -1;
				int rc = connect(s, (const struct sockaddr *)&sa6, sizeof(sa6));
				if (rc == 0) return s;
				if (errno == EINPROGRESS && poll_wait_deadline(s, POLLOUT, deadline_ms) > 0) {
					int soerr = 0;
					socklen_t slen = sizeof(soerr);
					if (getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &slen) == 0 && soerr == 0) return s;
				}
				close(s);
				return -1;
			}
		}
	}

	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	struct addrinfo *res = NULL;
	if (getaddrinfo(host, port, &hints, &res) != 0) return -1;

	int fd = -1;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		if (require_public && hw_addr_classify(ai->ai_addr) != HW_ADDR_PUBLIC) continue;
		int s = hw_sys_socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol, 1);
		if (s < 0) continue;
		int rc = connect(s, ai->ai_addr, ai->ai_addrlen);
		if (rc == 0) {
			fd = s;
			break;
		}
		if (errno == EINPROGRESS && poll_wait_deadline(s, POLLOUT, deadline_ms) > 0) {
			int soerr = 0;
			socklen_t slen = sizeof(soerr);
			if (getsockopt(s, SOL_SOCKET, SO_ERROR, &soerr, &slen) == 0 && soerr == 0) {
				fd = s;
				break;
			}
		}
		close(s);
	}
	freeaddrinfo(res);
	return fd;
}

static int http_io_write(int fd, SSL *ssl, const uint8_t *data, size_t len, uint64_t deadline_ms) {
	size_t off = 0;
	while (off < len) {
		if (ssl) {
			int chunk = (len - off > (size_t)INT_MAX) ? INT_MAX : (int)(len - off);
			ERR_clear_error();
			int n = SSL_write(ssl, data + off, chunk);
			if (n > 0) {
				off += (size_t)n;
				continue;
			}
			int err = SSL_get_error(ssl, n);
			if (err == SSL_ERROR_WANT_READ) {
				if (poll_wait_deadline(fd, POLLIN, deadline_ms) < 0) return -1;
				continue;
			}
			if (err == SSL_ERROR_WANT_WRITE) {
				if (poll_wait_deadline(fd, POLLOUT, deadline_ms) < 0) return -1;
				continue;
			}
			return -1;
		} else {
			ssize_t n = send(fd, data + off, len - off, HW_MSG_NOSIGNAL);
			if (n > 0) {
				off += (size_t)n;
				continue;
			}
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
				if (poll_wait_deadline(fd, POLLOUT, deadline_ms) < 0) return -1;
				continue;
			}
			return -1;
		}
	}
	return 0;
}

// Returns >0 bytes read, 0 on clean EOF, -1 on error/timeout.
static ssize_t http_io_read(int fd, SSL *ssl, uint8_t *buf, size_t cap, uint64_t deadline_ms) {
	for (;;) {
		if (ssl) {
			int ncap = (cap > (size_t)INT_MAX) ? INT_MAX : (int)cap;
			ERR_clear_error();
			int n = SSL_read(ssl, buf, ncap);
			if (n > 0) return (ssize_t)n;
			int err = SSL_get_error(ssl, n);
			if (err == SSL_ERROR_ZERO_RETURN) return 0;
			if (err == SSL_ERROR_WANT_READ) {
				if (poll_wait_deadline(fd, POLLIN, deadline_ms) < 0) return -1;
				continue;
			}
			if (err == SSL_ERROR_WANT_WRITE) {
				if (poll_wait_deadline(fd, POLLOUT, deadline_ms) < 0) return -1;
				continue;
			}
			if (err == SSL_ERROR_SYSCALL && n == 0 && errno == 0) return 0;
			return -1;
		} else {
			ssize_t n = recv(fd, buf, cap, 0);
			if (n >= 0) return n;
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
				if (poll_wait_deadline(fd, POLLIN, deadline_ms) < 0) return -1;
				continue;
			}
			return -1;
		}
	}
}

static int decode_chunked_body(int fd, SSL *ssl, hw_buf *raw, hw_buf *out, uint64_t deadline_ms) {
	for (;;) {
		// Ensure we have a chunk-size line ending in \r\n.
		const uint8_t *crlf = NULL;
		for (;;) {
			const uint8_t *head = hw_buf_head(raw);
			size_t avail = hw_buf_avail(raw);
			crlf = find_crlf_acme(head, avail);
			if (crlf) break;
			if (avail > 4096) return -1;
			uint8_t tmp[4096];
			ssize_t n = http_io_read(fd, ssl, tmp, sizeof(tmp), deadline_ms);
			if (n <= 0) return -1;
			if (hw_buf_append(raw, tmp, (size_t)n) != 0) return -1;
		}

		size_t line_len = (size_t)(crlf - hw_buf_head(raw));
		char line[128];
		if (line_len == 0 || line_len >= sizeof(line)) return -1;
		memcpy(line, hw_buf_head(raw), line_len);
		line[line_len] = '\0';
		char *semi = strchr(line, ';');
		if (semi) *semi = '\0';
		char *end = NULL;
		unsigned long chunk_sz = strtoul(line, &end, 16);
		if (!end || end == line) return -1;
		hw_buf_consume(raw, line_len + 2);

		if (chunk_sz == 0) return 0;
		if (chunk_sz > ACME_HTTP_MAX_BODY || hw_buf_avail(out) + chunk_sz > ACME_HTTP_MAX_BODY) return -1;

		while (hw_buf_avail(raw) < chunk_sz + 2) {
			uint8_t tmp[4096];
			ssize_t n = http_io_read(fd, ssl, tmp, sizeof(tmp), deadline_ms);
			if (n <= 0) return -1;
			if (hw_buf_append(raw, tmp, (size_t)n) != 0) return -1;
		}
		if (hw_buf_append(out, hw_buf_head(raw), chunk_sz) != 0) return -1;
		hw_buf_consume(raw, chunk_sz + 2);
	}
}

static int acme_http_request(hw_acme_client *c, const char *method, const char *url, const char *content_type,
                             const char *accept, const char *req_body, size_t req_len, acme_http_resp *resp) {
	memset(resp, 0, sizeof(*resp));
	hw_buf_init(&resp->body);

	int use_tls = 0;
	char host[256], port[16], host_hdr[300], path[512];
	if (parse_http_url(url, &use_tls, host, sizeof(host), port, sizeof(port), host_hdr, sizeof(host_hdr), path,
	                   sizeof(path)) != 0) {
		return -1;
	}
	// Prevent HTTPS-to-HTTP downgrade when the configured ACME directory uses HTTPS.
	if (strncmp(c->cfg.directory_url, "https://", 8) == 0 && !use_tls) return -1;

	uint64_t timeout_ms = c->cfg.http_timeout_ms ? c->cfg.http_timeout_ms : HW_ACME_DEFAULT_HTTP_TIMEOUT_MS;
	uint64_t deadline_ms = hw_now_ms() + timeout_ms;

	int require_public = !acme_directory_is_loopback(c->cfg.directory_url);
	int fd = dial_tcp_timeout(host, port, deadline_ms, require_public);
	if (fd < 0) return -1;

	SSL *ssl = NULL;
	if (use_tls) {
		ssl = SSL_new(c->http_ssl_ctx);
		if (!ssl || SSL_set_fd(ssl, fd) != 1) {
			SSL_free(ssl);
			close(fd);
			return -1;
		}
		struct in_addr v4;
		struct in6_addr v6;
		int is_ip = (inet_pton(AF_INET, host, &v4) == 1 || inet_pton(AF_INET6, host, &v6) == 1);
		if (!is_ip) (void)SSL_set_tlsext_host_name(ssl, host);
		if (c->cfg.verify_tls) {
			X509_VERIFY_PARAM *vp = SSL_get0_param(ssl);
			if (vp) {
				if (is_ip) {
					(void)X509_VERIFY_PARAM_set1_ip_asc(vp, host);
				} else {
					(void)X509_VERIFY_PARAM_set1_host(vp, host, 0);
				}
			}
		}
		for (;;) {
			ERR_clear_error();
			int rc = SSL_connect(ssl);
			if (rc == 1) break;
			int err = SSL_get_error(ssl, rc);
			if (err == SSL_ERROR_WANT_READ) {
				if (poll_wait_deadline(fd, POLLIN, deadline_ms) < 0) {
					SSL_free(ssl);
					close(fd);
					return -1;
				}
			} else if (err == SSL_ERROR_WANT_WRITE) {
				if (poll_wait_deadline(fd, POLLOUT, deadline_ms) < 0) {
					SSL_free(ssl);
					close(fd);
					return -1;
				}
			} else {
				SSL_free(ssl);
				close(fd);
				return -1;
			}
		}
	}

	hw_buf req;
	hw_buf_init(&req);
	char hdr_buf[2048];
	int hn = snprintf(hdr_buf, sizeof(hdr_buf),
	                  "%s %s HTTP/1.1\r\n"
	                  "Host: %s\r\n"
	                  "User-Agent: holyWisp-ACME/1.0\r\n"
	                  "Connection: close\r\n",
	                  method, path, host_hdr);
	if (hn <= 0 || (size_t)hn >= sizeof(hdr_buf) || hw_buf_append(&req, hdr_buf, (size_t)hn) != 0) goto fail;
	if (accept && *accept) {
		hn = snprintf(hdr_buf, sizeof(hdr_buf), "Accept: %s\r\n", accept);
		if (hn <= 0 || (size_t)hn >= sizeof(hdr_buf) || hw_buf_append(&req, hdr_buf, (size_t)hn) != 0) goto fail;
	}
	if (content_type && *content_type) {
		hn = snprintf(hdr_buf, sizeof(hdr_buf), "Content-Type: %s\r\n", content_type);
		if (hn <= 0 || (size_t)hn >= sizeof(hdr_buf) || hw_buf_append(&req, hdr_buf, (size_t)hn) != 0) goto fail;
	}
	if (req_body || req_len > 0 || strcmp(method, "POST") == 0) {
		hn = snprintf(hdr_buf, sizeof(hdr_buf), "Content-Length: %zu\r\n", req_len);
		if (hn <= 0 || (size_t)hn >= sizeof(hdr_buf) || hw_buf_append(&req, hdr_buf, (size_t)hn) != 0) goto fail;
	}
	if (hw_buf_append(&req, "\r\n", 2) != 0) goto fail;
	if (req_len > 0 && hw_buf_append(&req, req_body, req_len) != 0) goto fail;

	if (http_io_write(fd, ssl, hw_buf_head(&req), hw_buf_avail(&req), deadline_ms) != 0) goto fail;
	hw_buf_free(&req);
	hw_buf_init(&req);

	hw_buf rx;
	hw_buf_init(&rx);
	size_t hdr_end = 0;
	for (;;) {
		const uint8_t *h = hw_buf_head(&rx);
		size_t avail = hw_buf_avail(&rx);
		hdr_end = find_hdr_end_acme(h, avail);
		if (hdr_end > 0) break;
		if (avail >= ACME_HTTP_MAX_HDR) {
			hw_buf_free(&rx);
			goto fail;
		}
		uint8_t tmp[4096];
		ssize_t n = http_io_read(fd, ssl, tmp, sizeof(tmp), deadline_ms);
		if (n <= 0) {
			hw_buf_free(&rx);
			goto fail;
		}
		if (hw_buf_append(&rx, tmp, (size_t)n) != 0) {
			hw_buf_free(&rx);
			goto fail;
		}
	}

	const char *hstr = (const char *)hw_buf_head(&rx);
	const char *first_nl = memchr(hstr, '\n', hdr_end);
	if (!first_nl) {
		hw_buf_free(&rx);
		goto fail;
	}
	const char *sp = memchr(hstr, ' ', (size_t)(first_nl - hstr));
	if (!sp) {
		hw_buf_free(&rx);
		goto fail;
	}
	resp->status = (int)strtol(sp + 1, NULL, 10);

	int is_chunked = 0;
	int has_clen = 0;
	size_t clen = 0;

	const char *line = first_nl + 1;
	const char *hlim = hstr + hdr_end;
	while (line < hlim) {
		const char *nl = memchr(line, '\n', (size_t)(hlim - line));
		if (!nl) break;
		size_t ll = (size_t)(nl - line);
		if (ll > 0 && line[ll - 1] == '\r') ll--;
		if (ll == 0) break;
		const char *colon = memchr(line, ':', ll);
		if (colon) {
			size_t klen = (size_t)(colon - line);
			const char *v = colon + 1;
			size_t vlen = ll - klen - 1;
			while (vlen > 0 && (*v == ' ' || *v == '\t')) {
				v++;
				vlen--;
			}
			while (vlen > 0 && (v[vlen - 1] == ' ' || v[vlen - 1] == '\t')) vlen--;
			if (klen == 12 && ((unsigned char)line[0] | 0x20u) == 'r' && strncasecmp(line, "Replay-Nonce", 12) == 0 &&
			    vlen > 0 && vlen < sizeof(resp->replay_nonce)) {
				memcpy(resp->replay_nonce, v, vlen);
				resp->replay_nonce[vlen] = '\0';
			} else if (klen == 8 && ((unsigned char)line[0] | 0x20u) == 'l' &&
			           strncasecmp(line, "Location", 8) == 0 && vlen > 0 && vlen < sizeof(resp->location)) {
				memcpy(resp->location, v, vlen);
				resp->location[vlen] = '\0';
			} else if (klen == 14 && ((unsigned char)line[0] | 0x20u) == 'c' &&
			           strncasecmp(line, "Content-Length", 14) == 0 && vlen > 0 && vlen < 32) {
				char num[32];
				memcpy(num, v, vlen);
				num[vlen] = '\0';
				char *end = NULL;
				unsigned long long parsed = strtoull(num, &end, 10);
				if (end && *end == '\0' && parsed <= ACME_HTTP_MAX_BODY) {
					has_clen = 1;
					clen = (size_t)parsed;
				}
			} else if (klen == 17 && ((unsigned char)line[0] | 0x20u) == 't' &&
			           strncasecmp(line, "Transfer-Encoding", 17) == 0 && vlen >= 7 &&
			           ((unsigned char)v[0] | 0x20u) == 'c' && strncasecmp(v, "chunked", 7) == 0) {
				is_chunked = 1;
			}
		}
		line = nl + 1;
	}

	hw_buf_consume(&rx, hdr_end);

	if (strcmp(method, "HEAD") != 0) {
		if (is_chunked) {
			if (decode_chunked_body(fd, ssl, &rx, &resp->body, deadline_ms) != 0) {
				hw_buf_free(&rx);
				goto fail;
			}
		} else if (has_clen) {
			while (hw_buf_avail(&rx) < clen) {
				uint8_t tmp[4096];
				ssize_t n = http_io_read(fd, ssl, tmp, sizeof(tmp), deadline_ms);
				if (n <= 0) {
					hw_buf_free(&rx);
					goto fail;
				}
				if (hw_buf_append(&rx, tmp, (size_t)n) != 0) {
					hw_buf_free(&rx);
					goto fail;
				}
			}
			if (clen > 0 && hw_buf_append(&resp->body, hw_buf_head(&rx), clen) != 0) {
				hw_buf_free(&rx);
				goto fail;
			}
		} else {
			if (hw_buf_avail(&rx) > 0 && hw_buf_append(&resp->body, hw_buf_head(&rx), hw_buf_avail(&rx)) != 0) {
				hw_buf_free(&rx);
				goto fail;
			}
			for (;;) {
				uint8_t tmp[4096];
				ssize_t n = http_io_read(fd, ssl, tmp, sizeof(tmp), deadline_ms);
				if (n == 0) break;
				if (n < 0 || hw_buf_avail(&resp->body) + (size_t)n > ACME_HTTP_MAX_BODY) {
					hw_buf_free(&rx);
					goto fail;
				}
				if (hw_buf_append(&resp->body, tmp, (size_t)n) != 0) {
					hw_buf_free(&rx);
					goto fail;
				}
			}
		}
	}
	hw_buf_free(&rx);
	if (hw_buf_append_u8(&resp->body, 0) != 0) goto fail;
	resp->body.len--; // keep NUL terminator without counting it in body length

	if (resp->replay_nonce[0]) acme_copy_str(c->nonce, sizeof(c->nonce), resp->replay_nonce);

	if (ssl) SSL_free(ssl);
	close(fd);
	return 0;

fail:
	hw_buf_free(&req);
	if (ssl) SSL_free(ssl);
	close(fd);
	acme_http_resp_free(resp);
	return -1;
}

// ---- OpenSSL P-256 account/leaf keys, ES256 JWS, CSR -----------------------------------------

static int compute_jwk_and_thumbprint(EVP_PKEY *pkey, char jwk_out[256], char thumb_out[64]) {
	uint8_t x_bin[32];
	uint8_t y_bin[32];
	uint8_t pub[128];
	size_t pub_len = 0;

	if (EVP_PKEY_get_octet_string_param(pkey, OSSL_PKEY_PARAM_PUB_KEY, pub, sizeof(pub), &pub_len) == 1 &&
	    pub_len == 65 && pub[0] == 0x04) {
		memcpy(x_bin, pub + 1, 32);
		memcpy(y_bin, pub + 33, 32);
	} else {
		BIGNUM *bx = NULL;
		BIGNUM *by = NULL;
		if (EVP_PKEY_get_bn_param(pkey, OSSL_PKEY_PARAM_EC_PUB_X, &bx) != 1 ||
		    EVP_PKEY_get_bn_param(pkey, OSSL_PKEY_PARAM_EC_PUB_Y, &by) != 1 ||
		    BN_bn2binpad(bx, x_bin, sizeof(x_bin)) != 32 || BN_bn2binpad(by, y_bin, sizeof(y_bin)) != 32) {
			BN_free(bx);
			BN_free(by);
			return -1;
		}
		BN_free(bx);
		BN_free(by);
	}

	char x_b64[64], y_b64[64];
	if (b64url_encode(x_bin, sizeof(x_bin), x_b64, sizeof(x_b64)) != 0 ||
	    b64url_encode(y_bin, sizeof(y_bin), y_b64, sizeof(y_b64)) != 0) {
		return -1;
	}

	// RFC 7638 canonical JWK ordering (alphabetical keys, no whitespace): crv, kty, x, y.
	int n = snprintf(jwk_out, 256, "{\"crv\":\"P-256\",\"kty\":\"EC\",\"x\":\"%s\",\"y\":\"%s\"}", x_b64, y_b64);
	if (n <= 0 || n >= 256) return -1;

	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(jwk_out, (size_t)n, digest);
	return b64url_encode(digest, sizeof(digest), thumb_out, 64);
}

static int acme_ensure_account_key_locked(hw_acme_client *c) {
	if (c->acct_key) return 0;

	EVP_PKEY *pkey = NULL;
	if (c->cfg.account_key_pem[0]) {
		BIO *bio = BIO_new_mem_buf(c->cfg.account_key_pem, (int)strlen(c->cfg.account_key_pem));
		if (bio) {
			pkey = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
			BIO_free(bio);
		}
	}

	if (!pkey && c->redis && c->cfg.account_key_redis[0]) {
		char *pem = NULL;
		size_t plen = 0;
		if (hw_redis_get(c->redis, c->cfg.account_key_redis, &pem, &plen) == 1 && pem) {
			BIO *bio = BIO_new_mem_buf(pem, (int)plen);
			if (bio) {
				pkey = PEM_read_bio_PrivateKey(bio, NULL, NULL, NULL);
				BIO_free(bio);
			}
			hw_memzero(pem, plen);
			free(pem);
		}
	}

	if (!pkey) {
		pkey = EVP_EC_gen("P-256");
		if (!pkey) return -1;
		if (c->redis && c->cfg.account_key_redis[0]) {
			BIO *bio = BIO_new(BIO_s_mem());
			if (bio) {
				if (PEM_write_bio_PrivateKey(bio, pkey, NULL, NULL, 0, NULL, NULL) == 1) {
					char *pem_data = NULL;
					long pem_len = BIO_get_mem_data(bio, &pem_data);
					if (pem_data && pem_len > 0) {
						(void)hw_redis_set(c->redis, c->cfg.account_key_redis, pem_data, (size_t)pem_len, 0);
						hw_memzero(pem_data, (size_t)pem_len);
					}
				}
				BIO_free(bio);
			}
		}
	}

	if (compute_jwk_and_thumbprint(pkey, c->jwk_json, c->thumbprint) != 0) {
		EVP_PKEY_free(pkey);
		return -1;
	}
	c->acct_key = pkey;
	return 0;
}

static int sign_jws_es256(EVP_PKEY *acct_key, const char *prot_json, const char *payload_raw, size_t payload_len,
                          hw_buf *out_jws) {
	size_t prot_len = strlen(prot_json);
	size_t prot_cap = HW_BASE64_LEN(prot_len) + 4;
	size_t pay_cap = HW_BASE64_LEN(payload_len) + 4;
	char *prot_b64 = malloc(prot_cap);
	char *pay_b64 = malloc(pay_cap);
	if (!prot_b64 || !pay_b64) {
		free(prot_b64);
		free(pay_b64);
		return -1;
	}

	int rc = -1;
	if (b64url_encode((const uint8_t *)prot_json, prot_len, prot_b64, prot_cap) != 0) goto done;
	if (payload_len == 0) {
		pay_b64[0] = '\0';
	} else if (b64url_encode((const uint8_t *)payload_raw, payload_len, pay_b64, pay_cap) != 0) {
		goto done;
	}

	hw_buf signing_input;
	hw_buf_init(&signing_input);
	if (buf_append_str(&signing_input, prot_b64) != 0 || hw_buf_append_u8(&signing_input, '.') != 0 ||
	    buf_append_str(&signing_input, pay_b64) != 0) {
		hw_buf_free(&signing_input);
		goto done;
	}

	EVP_MD_CTX *mctx = EVP_MD_CTX_new();
	uint8_t der_sig[128];
	size_t der_len = sizeof(der_sig);
	int sign_ok = 0;
	if (mctx && EVP_DigestSignInit(mctx, NULL, EVP_sha256(), NULL, acct_key) == 1 &&
	    EVP_DigestSignUpdate(mctx, hw_buf_head(&signing_input), hw_buf_avail(&signing_input)) == 1 &&
	    EVP_DigestSignFinal(mctx, der_sig, &der_len) == 1) {
		sign_ok = 1;
	}
	EVP_MD_CTX_free(mctx);
	hw_buf_free(&signing_input);
	if (!sign_ok) goto done;

	const unsigned char *p = der_sig;
	ECDSA_SIG *esig = d2i_ECDSA_SIG(NULL, &p, (long)der_len);
	if (!esig) goto done;
	const BIGNUM *r = NULL;
	const BIGNUM *s = NULL;
	ECDSA_SIG_get0(esig, &r, &s);
	uint8_t raw_sig[64];
	int bn_ok = (r && s && BN_bn2binpad(r, raw_sig, 32) == 32 && BN_bn2binpad(s, raw_sig + 32, 32) == 32);
	ECDSA_SIG_free(esig);
	if (!bn_ok) goto done;

	char sig_b64[128];
	if (b64url_encode(raw_sig, sizeof(raw_sig), sig_b64, sizeof(sig_b64)) != 0) goto done;

	if (buf_append_str(out_jws, "{\"protected\":\"") != 0 || buf_append_str(out_jws, prot_b64) != 0 ||
	    buf_append_str(out_jws, "\",\"payload\":\"") != 0 || buf_append_str(out_jws, pay_b64) != 0 ||
	    buf_append_str(out_jws, "\",\"signature\":\"") != 0 || buf_append_str(out_jws, sig_b64) != 0 ||
	    buf_append_str(out_jws, "\"}") != 0) {
		goto done;
	}
	rc = 0;

done:
	free(prot_b64);
	free(pay_b64);
	return rc;
}

static int acme_ensure_directory_locked(hw_acme_client *c) {
	if (c->dir_new_nonce[0] && c->dir_new_account[0] && c->dir_new_order[0]) return 0;

	acme_http_resp resp;
	if (acme_http_request(c, "GET", c->cfg.directory_url, NULL, "application/json", NULL, 0, &resp) != 0) return -1;
	int ok = 0;
	if (resp.status >= 200 && resp.status < 300 && resp.body.data) {
		const char *body = (const char *)hw_buf_head(&resp.body);
		size_t blen = hw_buf_avail(&resp.body);
		if (json_copy_top_string(body, blen, "newNonce", c->dir_new_nonce, sizeof(c->dir_new_nonce)) == 0 &&
		    json_copy_top_string(body, blen, "newAccount", c->dir_new_account, sizeof(c->dir_new_account)) == 0 &&
		    json_copy_top_string(body, blen, "newOrder", c->dir_new_order, sizeof(c->dir_new_order)) == 0) {
			ok = 1;
		}
	}
	acme_http_resp_free(&resp);
	return ok ? 0 : -1;
}

static int acme_ensure_nonce_locked(hw_acme_client *c) {
	if (c->nonce[0]) return 0;
	if (acme_ensure_directory_locked(c) != 0) return -1;
	acme_http_resp resp;
	if (acme_http_request(c, "HEAD", c->dir_new_nonce, NULL, NULL, NULL, 0, &resp) != 0) return -1;
	int ok = (c->nonce[0] != '\0');
	acme_http_resp_free(&resp);
	return ok ? 0 : -1;
}

static int acme_post_jws_locked(hw_acme_client *c, const char *url, int use_jwk, const char *payload,
                                size_t payload_len, const char *accept, acme_http_resp *resp) {
	for (int attempt = 0; attempt < 3; attempt++) {
		if (acme_ensure_nonce_locked(c) != 0) return -1;
		char nonce_use[256];
		snprintf(nonce_use, sizeof(nonce_use), "%s", c->nonce);
		c->nonce[0] = '\0';

		hw_buf prot;
		hw_buf_init(&prot);
		if (buf_append_str(&prot, "{\"alg\":\"ES256\",") != 0) {
			hw_buf_free(&prot);
			return -1;
		}
		if (use_jwk) {
			if (buf_append_str(&prot, "\"jwk\":") != 0 || buf_append_str(&prot, c->jwk_json) != 0) {
				hw_buf_free(&prot);
				return -1;
			}
		} else {
			if (buf_append_str(&prot, "\"kid\":") != 0 ||
			    buf_append_json_str(&prot, c->account_url, strlen(c->account_url)) != 0) {
				hw_buf_free(&prot);
				return -1;
			}
		}
		if (buf_append_str(&prot, ",\"nonce\":") != 0 ||
		    buf_append_json_str(&prot, nonce_use, strlen(nonce_use)) != 0 || buf_append_str(&prot, ",\"url\":") != 0 ||
		    buf_append_json_str(&prot, url, strlen(url)) != 0 || hw_buf_append_u8(&prot, '}') != 0 ||
		    hw_buf_append_u8(&prot, 0) != 0) {
			hw_buf_free(&prot);
			return -1;
		}

		hw_buf jws;
		hw_buf_init(&jws);
		int s_rc = sign_jws_es256(c->acct_key, (const char *)hw_buf_head(&prot), payload, payload_len, &jws);
		hw_buf_free(&prot);
		if (s_rc != 0) {
			hw_buf_free(&jws);
			return -1;
		}

		int hrc = acme_http_request(c, "POST", url, "application/jose+json", accept, (const char *)hw_buf_head(&jws),
		                            hw_buf_avail(&jws), resp);
		hw_buf_free(&jws);
		if (hrc != 0) return -1;

		if (resp->status == 400 && resp->body.data &&
		    strstr((const char *)hw_buf_head(&resp->body), "badNonce") != NULL && c->nonce[0] != '\0') {
			acme_http_resp_free(resp);
			continue;
		}
		return 0;
	}
	return -1;
}

static int acme_ensure_account_locked(hw_acme_client *c) {
	if (acme_ensure_account_key_locked(c) != 0) return -1;
	if (acme_ensure_directory_locked(c) != 0) return -1;
	if (c->account_url[0]) return 0;

	hw_buf payload;
	hw_buf_init(&payload);
	if (buf_append_str(&payload, "{\"termsOfServiceAgreed\":true") != 0) {
		hw_buf_free(&payload);
		return -1;
	}
	if (c->cfg.contact_email[0]) {
		char mailto[160];
		snprintf(mailto, sizeof(mailto), "mailto:%s", c->cfg.contact_email);
		if (buf_append_str(&payload, ",\"contact\":[") != 0 ||
		    buf_append_json_str(&payload, mailto, strlen(mailto)) != 0 || buf_append_str(&payload, "]") != 0) {
			hw_buf_free(&payload);
			return -1;
		}
	}
	if (hw_buf_append_u8(&payload, '}') != 0) {
		hw_buf_free(&payload);
		return -1;
	}

	acme_http_resp resp;
	int rc = acme_post_jws_locked(c, c->dir_new_account, 1, (const char *)hw_buf_head(&payload), hw_buf_avail(&payload),
	                              "application/json", &resp);
	hw_buf_free(&payload);
	if (rc != 0) return -1;

	int ok = 0;
	if ((resp.status == 200 || resp.status == 201) && resp.location[0]) {
		acme_copy_str(c->account_url, sizeof(c->account_url), resp.location);
		ok = 1;
	} else {
		const char *ebody = resp.body.data ? (const char *)hw_buf_head(&resp.body) : "";
		size_t elen = resp.body.data ? hw_buf_avail(&resp.body) : 0;
		if (elen > 200) elen = 200;
		HW_WARN(ACME_TAG, "newAccount failed: HTTP %d: %.*s", resp.status, (int)elen, ebody);
	}
	acme_http_resp_free(&resp);
	return ok ? 0 : -1;
}

static int build_p256_csr_der(const char *domain, EVP_PKEY **key_out, uint8_t **der_out, size_t *der_len) {
	*key_out = NULL;
	*der_out = NULL;
	*der_len = 0;

	EVP_PKEY *leaf = EVP_EC_gen("P-256");
	if (!leaf) return -1;

	X509_REQ *req = X509_REQ_new();
	if (!req) {
		EVP_PKEY_free(leaf);
		return -1;
	}

	int ok = 0;
	if (X509_REQ_set_version(req, 0L) == 1 && X509_REQ_set_pubkey(req, leaf) == 1) {
		X509_NAME *subj = X509_NAME_new();
		int subj_ok =
		    (subj &&
		     X509_NAME_add_entry_by_txt(subj, "CN", MBSTRING_ASC, (const unsigned char *)domain, -1, -1, 0) == 1 &&
		     X509_REQ_set_subject_name(req, subj) == 1);
		if (subj) X509_NAME_free(subj);
		if (subj_ok) {
			char san[300];
			snprintf(san, sizeof(san), "DNS:%s", domain);
			X509_EXTENSION *ext = X509V3_EXT_conf_nid(NULL, NULL, NID_subject_alt_name, san);
			STACK_OF(X509_EXTENSION) *exts = sk_X509_EXTENSION_new_null();
			if (ext && exts && sk_X509_EXTENSION_push(exts, ext) > 0 && X509_REQ_add_extensions(req, exts) == 1 &&
			    X509_REQ_sign(req, leaf, EVP_sha256()) > 0) {
				int dlen = i2d_X509_REQ(req, der_out);
				if (dlen > 0) {
					*der_len = (size_t)dlen;
					ok = 1;
				}
			} else if (ext && !exts) {
				X509_EXTENSION_free(ext);
			}
			sk_X509_EXTENSION_pop_free(exts, X509_EXTENSION_free);
		}
	}

	X509_REQ_free(req);
	ERR_clear_error();
	if (!ok) {
		OPENSSL_free(*der_out);
		*der_out = NULL;
		EVP_PKEY_free(leaf);
		return -1;
	}
	*key_out = leaf;
	return 0;
}

// ---- Local challenge store -------------------------------------------------------------------

static void challenge_local_set(hw_acme_client *c, const char *token, const char *key_auth, uint64_t ttl_ms) {
	uint64_t exp = hw_now_ms() + (ttl_ms ? ttl_ms : 300000ULL);
	pthread_mutex_lock(&c->chal_mu);
	for (size_t i = 0; i < c->challenge_count; i++) {
		if (strcmp(c->challenges[i].token, token) == 0) {
			snprintf(c->challenges[i].key_auth, sizeof(c->challenges[i].key_auth), "%s", key_auth);
			c->challenges[i].expires_at_ms = exp;
			pthread_mutex_unlock(&c->chal_mu);
			return;
		}
	}
	size_t slot = c->challenge_count;
	if (slot >= ACME_CHAL_MAX) {
		memmove(&c->challenges[0], &c->challenges[1], (ACME_CHAL_MAX - 1) * sizeof(c->challenges[0]));
		slot = ACME_CHAL_MAX - 1;
	} else {
		c->challenge_count++;
	}
	snprintf(c->challenges[slot].token, sizeof(c->challenges[slot].token), "%s", token);
	snprintf(c->challenges[slot].key_auth, sizeof(c->challenges[slot].key_auth), "%s", key_auth);
	c->challenges[slot].expires_at_ms = exp;
	pthread_mutex_unlock(&c->chal_mu);
}

static void challenge_local_del(hw_acme_client *c, const char *token) {
	pthread_mutex_lock(&c->chal_mu);
	for (size_t i = 0; i < c->challenge_count; i++) {
		if (strcmp(c->challenges[i].token, token) == 0) {
			size_t tail = c->challenge_count - i - 1;
			if (tail > 0) memmove(&c->challenges[i], &c->challenges[i + 1], tail * sizeof(c->challenges[0]));
			c->challenge_count--;
			break;
		}
	}
	pthread_mutex_unlock(&c->chal_mu);
}

int hw_acme_client_challenge_get(hw_acme_client *c, const char *token, char *out, size_t out_cap) {
	if (!c || !token || !*token || !out || out_cap == 0) return -1;
	out[0] = '\0';
	uint64_t now = hw_now_ms();
	pthread_mutex_lock(&c->chal_mu);
	for (size_t i = 0; i < c->challenge_count; i++) {
		if (strcmp(c->challenges[i].token, token) == 0) {
			if (now >= c->challenges[i].expires_at_ms) {
				size_t tail = c->challenge_count - i - 1;
				if (tail > 0) memmove(&c->challenges[i], &c->challenges[i + 1], tail * sizeof(c->challenges[0]));
				c->challenge_count--;
				pthread_mutex_unlock(&c->chal_mu);
				return 0;
			}
			if (strlen(c->challenges[i].key_auth) >= out_cap) {
				pthread_mutex_unlock(&c->chal_mu);
				return -1;
			}
			snprintf(out, out_cap, "%s", c->challenges[i].key_auth);
			pthread_mutex_unlock(&c->chal_mu);
			return 1;
		}
	}
	pthread_mutex_unlock(&c->chal_mu);
	return 0;
}

// ---- Issuance & renewal core -----------------------------------------------------------------

static int format_cert_redis_key(const char *pat, const char *domain, char *out, size_t cap) {
	const char *p = (pat && *pat) ? pat : "auto-ssl:%s:latest";
	const char *pct = strstr(p, "%s");
	size_t dlen = strlen(domain);
	if (pct) {
		size_t pre = (size_t)(pct - p);
		const char *suf = pct + 2;
		size_t suf_len = strlen(suf);
		if (pre + dlen + suf_len + 1 > cap) return -1;
		if (pre > 0) memcpy(out, p, pre);
		if (dlen > 0) memcpy(out + pre, domain, dlen);
		if (suf_len > 0) memcpy(out + pre + dlen, suf, suf_len);
		out[pre + dlen + suf_len] = '\0';
		return 0;
	}
	size_t plen = strlen(p);
	if (plen + dlen + 1 > cap) return -1;
	if (plen > 0) memcpy(out, p, plen);
	if (dlen > 0) memcpy(out + plen, domain, dlen);
	out[plen + dlen] = '\0';
	return 0;
}

// Check Redis for an existing certificate and extract its leaf notAfter timestamp.
// Returns 1 if a valid cert exists (`*not_after_out` set), 0 if missing/unparseable, -1 on Redis I/O error.
static int check_existing_redis_cert(hw_acme_client *c, const char *domain, int64_t *not_after_out) {
	*not_after_out = 0;
	if (!c->redis) return 0;

	char key[384];
	if (format_cert_redis_key(c->cfg.redis_cert_pattern, domain, key, sizeof(key)) != 0) return -1;

	char *blob = NULL;
	size_t blen = 0;
	int rc = hw_redis_get(c->redis, key, &blob, &blen);
	if (rc <= 0) return rc;

	hw_cached_cert *cc = hw_cert_parse_blob(blob, blen);
	hw_memzero(blob, blen);
	free(blob);
	if (!cc) return 0;
	*not_after_out = cc->not_after;
	hw_cached_cert_unref(cc);
	return 1;
}

static int cert_needs_renewal(hw_acme_client *c, int64_t not_after) {
	if (not_after <= 0) return 1;
	int64_t now_s = (int64_t)time(NULL);
	int64_t win = (int64_t)(c->cfg.renew_before_s ? c->cfg.renew_before_s : HW_ACME_RENEW_WINDOW_S);
	return (not_after - now_s) <= win;
}

static int find_http01_challenge(const char *authz_json, size_t len, char *chal_url, size_t url_cap, char *token,
                                 size_t tok_cap) {
	size_t vs = 0, ve = 0;
	if (!json_find_top_value(authz_json, len, "challenges", &vs, &ve)) return -1;
	if (vs >= ve || authz_json[vs] != '[') return -1;

	size_t i = vs + 1;
	while (i < ve) {
		i = json_skip_ws(authz_json, ve, i);
		if (i >= ve || authz_json[i] == ']') break;
		if (authz_json[i] == ',') {
			i++;
			continue;
		}
		size_t ev_start = i;
		size_t ev_end = json_skip_value(authz_json, ve, ev_start);
		if (ev_start < ev_end && authz_json[ev_start] == '{') {
			char ctype[32];
			if (json_copy_top_string(authz_json + ev_start, ev_end - ev_start, "type", ctype, sizeof(ctype)) == 0 &&
			    strcmp(ctype, "http-01") == 0) {
				if (json_copy_top_string(authz_json + ev_start, ev_end - ev_start, "url", chal_url, url_cap) == 0 &&
				    json_copy_top_string(authz_json + ev_start, ev_end - ev_start, "token", token, tok_cap) == 0) {
					return 0;
				}
			}
		}
		i = ev_end;
	}
	return -1;
}

static void sleep_ms(uint32_t ms) {
	struct pollfd none = {.fd = -1, .events = 0, .revents = 0};
	(void)poll(&none, 0, (int)ms);
}

static int complete_http01_authz_locked(hw_acme_client *c, const char *authz_url) {
	acme_http_resp resp;
	if (acme_post_jws_locked(c, authz_url, 0, "", 0, "application/json", &resp) != 0) return -1;
	if (resp.status < 200 || resp.status >= 300 || !resp.body.data) {
		acme_http_resp_free(&resp);
		return -1;
	}

	const char *body = (const char *)hw_buf_head(&resp.body);
	size_t blen = hw_buf_avail(&resp.body);
	char status[32] = {0};
	(void)json_copy_top_string(body, blen, "status", status, sizeof(status));
	if (strcmp(status, "valid") == 0) {
		acme_http_resp_free(&resp);
		return 0;
	}
	if (strcmp(status, "invalid") == 0 || strcmp(status, "revoked") == 0 || strcmp(status, "expired") == 0) {
		acme_http_resp_free(&resp);
		return -1;
	}

	char chal_url[512] = {0};
	char token[128] = {0};
	if (find_http01_challenge(body, blen, chal_url, sizeof(chal_url), token, sizeof(token)) != 0) {
		acme_http_resp_free(&resp);
		return -1;
	}
	acme_http_resp_free(&resp);

	char key_auth[256];
	int kn = snprintf(key_auth, sizeof(key_auth), "%s.%s", token, c->thumbprint);
	if (kn <= 0 || (size_t)kn >= sizeof(key_auth)) return -1;

	challenge_local_set(c, token, key_auth, 300000ULL);
	if (c->cfg.cert_cache && hw_cert_cache_acme_set(c->cfg.cert_cache, token, key_auth, 300000ULL) != 0) {
		HW_WARN(ACME_TAG, "hw_cert_cache_acme_set failed for token %s", token);
	}

	int ok = 0;
	acme_http_resp trig;
	if (acme_post_jws_locked(c, chal_url, 0, "{}", 2, "application/json", &trig) != 0) goto cleanup;
	int trig_ok = (trig.status >= 200 && trig.status < 300);
	acme_http_resp_free(&trig);
	if (!trig_ok) goto cleanup;

	uint32_t poll_ms = c->cfg.poll_interval_ms ? c->cfg.poll_interval_ms : HW_ACME_DEFAULT_POLL_MS;
	uint32_t timeout_ms = c->cfg.poll_timeout_ms ? c->cfg.poll_timeout_ms : HW_ACME_DEFAULT_POLL_TIMEOUT_MS;
	uint64_t deadline = hw_now_ms() + timeout_ms;

	for (;;) {
		acme_http_resp p_resp;
		if (acme_post_jws_locked(c, authz_url, 0, "", 0, "application/json", &p_resp) != 0) break;
		char pst[32] = {0};
		if (p_resp.status >= 200 && p_resp.status < 300 && p_resp.body.data) {
			(void)json_copy_top_string((const char *)hw_buf_head(&p_resp.body), hw_buf_avail(&p_resp.body), "status",
			                           pst, sizeof(pst));
		}
		acme_http_resp_free(&p_resp);
		if (strcmp(pst, "valid") == 0) {
			ok = 1;
			break;
		}
		if (strcmp(pst, "invalid") == 0 || strcmp(pst, "revoked") == 0 || strcmp(pst, "expired") == 0) break;
		if (hw_now_ms() >= deadline) break;
		sleep_ms(poll_ms);
	}

cleanup:
	challenge_local_del(c, token);
	if (c->cfg.cert_cache) (void)hw_cert_cache_acme_del(c->cfg.cert_cache, token);
	return ok ? 0 : -1;
}

static int acme_issue_order_locked(hw_acme_client *c, const char *domain, int64_t *not_after_out) {
	if (acme_ensure_account_locked(c) != 0) return -1;

	hw_buf ord_req;
	hw_buf_init(&ord_req);
	if (buf_append_str(&ord_req, "{\"identifiers\":[{\"type\":\"dns\",\"value\":") != 0 ||
	    buf_append_json_str(&ord_req, domain, strlen(domain)) != 0 || buf_append_str(&ord_req, "}]}") != 0) {
		hw_buf_free(&ord_req);
		return -1;
	}

	acme_http_resp ord_resp;
	int rc = acme_post_jws_locked(c, c->dir_new_order, 0, (const char *)hw_buf_head(&ord_req), hw_buf_avail(&ord_req),
	                              "application/json", &ord_resp);
	hw_buf_free(&ord_req);
	if (rc != 0) return -1;

	if (ord_resp.status < 200 || ord_resp.status >= 300 || !ord_resp.body.data || !ord_resp.location[0]) {
		const char *ebody = ord_resp.body.data ? (const char *)hw_buf_head(&ord_resp.body) : "";
		size_t elen = ord_resp.body.data ? hw_buf_avail(&ord_resp.body) : 0;
		if (elen > 200) elen = 200;
		int st = ord_resp.status;
		HW_WARN(ACME_TAG, "newOrder failed for %s: HTTP %d: %.*s", domain, st, (int)elen, ebody);
		acme_http_resp_free(&ord_resp);
		return st == 429 ? -429 : -1;
	}

	char order_url[512];
	snprintf(order_url, sizeof(order_url), "%s", ord_resp.location);

	const char *obody = (const char *)hw_buf_head(&ord_resp.body);
	size_t olen = hw_buf_avail(&ord_resp.body);
	char finalize_url[512] = {0};
	if (json_copy_top_string(obody, olen, "finalize", finalize_url, sizeof(finalize_url)) != 0) {
		acme_http_resp_free(&ord_resp);
		return -1;
	}

	// Process every authorization in the order.
	size_t avs = 0, ave = 0;
	if (json_find_top_value(obody, olen, "authorizations", &avs, &ave) && avs < ave && obody[avs] == '[') {
		size_t i = avs + 1;
		while (i < ave) {
			i = json_skip_ws(obody, ave, i);
			if (i >= ave || obody[i] == ']') break;
			if (obody[i] == ',') {
				i++;
				continue;
			}
			char *authz_url = json_decode_string_at(obody, ave, i, NULL);
			i = json_skip_value(obody, ave, i);
			if (!authz_url || complete_http01_authz_locked(c, authz_url) != 0) {
				free(authz_url);
				acme_http_resp_free(&ord_resp);
				return -1;
			}
			free(authz_url);
		}
	}
	acme_http_resp_free(&ord_resp);

	EVP_PKEY *leaf_key = NULL;
	uint8_t *csr_der = NULL;
	size_t csr_len = 0;
	if (build_p256_csr_der(domain, &leaf_key, &csr_der, &csr_len) != 0) return -1;

	size_t csr_cap = HW_BASE64_LEN(csr_len) + 4;
	char *csr_b64 = malloc(csr_cap);
	if (!csr_b64 || b64url_encode(csr_der, csr_len, csr_b64, csr_cap) != 0) {
		free(csr_b64);
		OPENSSL_free(csr_der);
		EVP_PKEY_free(leaf_key);
		return -1;
	}
	OPENSSL_free(csr_der);

	hw_buf fin_req;
	hw_buf_init(&fin_req);
	int fin_ok = (buf_append_str(&fin_req, "{\"csr\":") == 0 &&
	              buf_append_json_str(&fin_req, csr_b64, strlen(csr_b64)) == 0 && hw_buf_append_u8(&fin_req, '}') == 0);
	free(csr_b64);
	if (!fin_ok) {
		hw_buf_free(&fin_req);
		EVP_PKEY_free(leaf_key);
		return -1;
	}

	acme_http_resp fin_resp;
	rc = acme_post_jws_locked(c, finalize_url, 0, (const char *)hw_buf_head(&fin_req), hw_buf_avail(&fin_req),
	                          "application/json", &fin_resp);
	hw_buf_free(&fin_req);
	if (rc != 0) {
		EVP_PKEY_free(leaf_key);
		return -1;
	}

	char cert_url[512] = {0};
	char ostatus[32] = {0};
	if (fin_resp.status >= 200 && fin_resp.status < 300 && fin_resp.body.data) {
		const char *fb = (const char *)hw_buf_head(&fin_resp.body);
		size_t fl = hw_buf_avail(&fin_resp.body);
		(void)json_copy_top_string(fb, fl, "status", ostatus, sizeof(ostatus));
		(void)json_copy_top_string(fb, fl, "certificate", cert_url, sizeof(cert_url));
	}
	int fin_bad = (fin_resp.status < 200 || fin_resp.status >= 300 || strcmp(ostatus, "invalid") == 0);
	acme_http_resp_free(&fin_resp);
	if (fin_bad) {
		EVP_PKEY_free(leaf_key);
		return -1;
	}

	uint32_t poll_ms = c->cfg.poll_interval_ms ? c->cfg.poll_interval_ms : HW_ACME_DEFAULT_POLL_MS;
	uint32_t timeout_ms = c->cfg.poll_timeout_ms ? c->cfg.poll_timeout_ms : HW_ACME_DEFAULT_POLL_TIMEOUT_MS;
	uint64_t deadline = hw_now_ms() + timeout_ms;
	while (!cert_url[0]) {
		if (hw_now_ms() >= deadline) {
			EVP_PKEY_free(leaf_key);
			return -1;
		}
		sleep_ms(poll_ms);
		acme_http_resp p_resp;
		if (acme_post_jws_locked(c, order_url, 0, "", 0, "application/json", &p_resp) != 0) {
			EVP_PKEY_free(leaf_key);
			return -1;
		}
		ostatus[0] = '\0';
		if (p_resp.status >= 200 && p_resp.status < 300 && p_resp.body.data) {
			const char *pb = (const char *)hw_buf_head(&p_resp.body);
			size_t pl = hw_buf_avail(&p_resp.body);
			(void)json_copy_top_string(pb, pl, "status", ostatus, sizeof(ostatus));
			(void)json_copy_top_string(pb, pl, "certificate", cert_url, sizeof(cert_url));
		}
		acme_http_resp_free(&p_resp);
		if (strcmp(ostatus, "invalid") == 0) {
			EVP_PKEY_free(leaf_key);
			return -1;
		}
	}

	acme_http_resp cert_resp;
	if (acme_post_jws_locked(c, cert_url, 0, "", 0, "application/pem-certificate-chain", &cert_resp) != 0) {
		EVP_PKEY_free(leaf_key);
		return -1;
	}
	if (cert_resp.status < 200 || cert_resp.status >= 300 || !cert_resp.body.data ||
	    hw_buf_avail(&cert_resp.body) == 0) {
		acme_http_resp_free(&cert_resp);
		EVP_PKEY_free(leaf_key);
		return -1;
	}

	BIO *kbio = BIO_new(BIO_s_mem());
	if (!kbio || PEM_write_bio_PrivateKey(kbio, leaf_key, NULL, NULL, 0, NULL, NULL) != 1) {
		BIO_free(kbio);
		acme_http_resp_free(&cert_resp);
		EVP_PKEY_free(leaf_key);
		return -1;
	}
	EVP_PKEY_free(leaf_key);

	char *key_pem = NULL;
	long key_len_l = BIO_get_mem_data(kbio, &key_pem);
	if (!key_pem || key_len_l <= 0) {
		BIO_free(kbio);
		acme_http_resp_free(&cert_resp);
		return -1;
	}

	hw_buf json_blob;
	hw_buf_init(&json_blob);
	int j_ok = (buf_append_str(&json_blob, "{\"fullchain_pem\":") == 0 &&
	            buf_append_json_str(&json_blob, (const char *)hw_buf_head(&cert_resp.body),
	                                hw_buf_avail(&cert_resp.body)) == 0 &&
	            buf_append_str(&json_blob, ",\"privkey_pem\":") == 0 &&
	            buf_append_json_str(&json_blob, key_pem, (size_t)key_len_l) == 0 &&
	            hw_buf_append_u8(&json_blob, '}') == 0);
	hw_memzero(key_pem, (size_t)key_len_l);
	BIO_free(kbio);
	acme_http_resp_free(&cert_resp);
	if (!j_ok) {
		hw_memzero(json_blob.data, json_blob.cap);
		hw_buf_free(&json_blob);
		return -1;
	}

	hw_cached_cert *parsed = hw_cert_parse_blob((const char *)hw_buf_head(&json_blob), hw_buf_avail(&json_blob));
	if (!parsed) {
		hw_memzero(json_blob.data, json_blob.cap);
		hw_buf_free(&json_blob);
		return -1;
	}
	*not_after_out = parsed->not_after;
	hw_cached_cert_unref(parsed);

	char rkey[384];
	int stored = 0;
	if (c->redis && format_cert_redis_key(c->cfg.redis_cert_pattern, domain, rkey, sizeof(rkey)) == 0) {
		if (hw_redis_set(c->redis, rkey, hw_buf_head(&json_blob), hw_buf_avail(&json_blob), 0) == 0) stored = 1;
	}
	hw_memzero(json_blob.data, json_blob.cap);
	hw_buf_free(&json_blob);
	return stored ? 0 : -1;
}

// ---- Per-domain tracking table & worker queue ------------------------------------------------

static acme_domain_state *find_domain_locked(hw_acme_client *c, const char *norm) {
	char c0 = norm[0];
	for (size_t i = 0; i < c->domain_count; i++) {
		if (c->domains[i].domain[0] == c0 && strcmp(c->domains[i].domain, norm) == 0) return &c->domains[i];
	}
	return NULL;
}

static void remove_domain_locked(hw_acme_client *c, const char *norm) {
	char c0 = norm[0];
	for (size_t i = 0; i < c->domain_count; i++) {
		if (c->domains[i].domain[0] == c0 && strcmp(c->domains[i].domain, norm) == 0) {
			if (i + 1 < c->domain_count) c->domains[i] = c->domains[c->domain_count - 1];
			c->domain_count--;
			return;
		}
	}
}

static int neg_cache_hit_locked(const hw_acme_client *c, const char *norm, uint64_t now) {
	char c0 = norm[0];
	for (size_t i = 0; i < c->neg_count; i++) {
		if (c->neg_cache[i].domain[0] == c0 && strcmp(c->neg_cache[i].domain, norm) == 0) {
			return now < c->neg_cache[i].expires_at_ms ? 1 : 0;
		}
	}
	return 0;
}

static void neg_cache_put_locked(hw_acme_client *c, const char *norm, uint64_t now) {
	char c0 = norm[0];
	size_t free_slot = ACME_NEG_CAP;
	for (size_t i = 0; i < c->neg_count; i++) {
		if (c->neg_cache[i].domain[0] == c0 && strcmp(c->neg_cache[i].domain, norm) == 0) {
			c->neg_cache[i].expires_at_ms = now + ACME_NEG_TTL_MS;
			return;
		}
		if (free_slot == ACME_NEG_CAP && now >= c->neg_cache[i].expires_at_ms) free_slot = i;
	}
	size_t slot = free_slot;
	if (slot == ACME_NEG_CAP) {
		if (c->neg_count < ACME_NEG_CAP) {
			slot = c->neg_count++;
		} else {
			slot = c->neg_cursor;
			c->neg_cursor = (c->neg_cursor + 1) % ACME_NEG_CAP;
		}
	}
	acme_copy_str(c->neg_cache[slot].domain, sizeof(c->neg_cache[slot].domain), norm);
	c->neg_cache[slot].expires_at_ms = now + ACME_NEG_TTL_MS;
}

static void neg_cache_del_locked(hw_acme_client *c, const char *norm) {
	char c0 = norm[0];
	for (size_t i = 0; i < c->neg_count; i++) {
		if (c->neg_cache[i].domain[0] == c0 && strcmp(c->neg_cache[i].domain, norm) == 0) {
			if (i + 1 < c->neg_count) c->neg_cache[i] = c->neg_cache[c->neg_count - 1];
			c->neg_count--;
			return;
		}
	}
}

static int queue_contains_locked(const hw_acme_client *c, const char *norm) {
	char c0 = norm[0];
	for (size_t i = 0; i < c->q_count; i++) {
		size_t idx = (c->q_head + i) % ACME_QUEUE_CAP;
		if (c->queue[idx][0] == c0 && strcmp(c->queue[idx], norm) == 0) return 1;
	}
	return 0;
}

static acme_domain_state *get_or_add_domain_locked(hw_acme_client *c, const char *norm) {
	acme_domain_state *d = find_domain_locked(c, norm);
	if (d) return d;

	if (c->domain_count >= ACME_DOMAINS_MAX) {
		size_t victim = 0;
		uint64_t oldest = UINT64_MAX;
		for (size_t i = 0; i < c->domain_count; i++) {
			if (!c->domains[i].queued && !c->domains[i].in_flight && c->domains[i].last_touch_ms < oldest) {
				oldest = c->domains[i].last_touch_ms;
				victim = i;
			}
		}
		if (oldest == UINT64_MAX) return NULL;
		d = &c->domains[victim];
		memset(d, 0, sizeof(*d));
		snprintf(d->domain, sizeof(d->domain), "%s", norm);
		return d;
	}

	if (c->domain_count == c->domain_cap) {
		size_t ncap = c->domain_cap ? c->domain_cap * 2 : 64;
		if (ncap > ACME_DOMAINS_MAX) ncap = ACME_DOMAINS_MAX;
		acme_domain_state *nd = realloc(c->domains, ncap * sizeof(*nd));
		if (!nd) return NULL;
		c->domains = nd;
		c->domain_cap = ncap;
	}

	d = &c->domains[c->domain_count++];
	memset(d, 0, sizeof(*d));
	snprintf(d->domain, sizeof(d->domain), "%s", norm);
	return d;
}

int hw_acme_dns_preflight(hw_acme_client *c, const char *domain) {
	if (!c || !domain || !*domain) return 0;

	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	struct addrinfo *res = NULL;
	int gai = getaddrinfo(domain, NULL, &hints, &res);
	if (gai != 0) {
		if (gai == EAI_AGAIN) return -1;
		return 0;
	}
	if (!res) return 0;

	int matched = 0;
	if (c->cfg.expected_ip_count > 0) {
		struct in_addr exp_v4[HW_ACME_MAX_SELF_IPS];
		struct in6_addr exp_v6[HW_ACME_MAX_SELF_IPS];
		int n_v4 = 0, n_v6 = 0;
		for (int i = 0; i < c->cfg.expected_ip_count && i < HW_ACME_MAX_SELF_IPS; i++) {
			if (inet_pton(AF_INET, c->cfg.expected_ips[i], &exp_v4[n_v4]) == 1) {
				n_v4++;
			} else if (inet_pton(AF_INET6, c->cfg.expected_ips[i], &exp_v6[n_v6]) == 1) {
				n_v6++;
			}
		}
		for (struct addrinfo *ai = res; ai && !matched; ai = ai->ai_next) {
			if (ai->ai_family == AF_INET && ai->ai_addrlen >= sizeof(struct sockaddr_in)) {
				const struct sockaddr_in *sin = (const struct sockaddr_in *)ai->ai_addr;
				for (int i = 0; i < n_v4; i++) {
					if (memcmp(&sin->sin_addr, &exp_v4[i], sizeof(exp_v4[i])) == 0) {
						matched = 1;
						break;
					}
				}
			} else if (ai->ai_family == AF_INET6 && ai->ai_addrlen >= sizeof(struct sockaddr_in6)) {
				const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)ai->ai_addr;
				for (int i = 0; i < n_v6; i++) {
					if (memcmp(&sin6->sin6_addr, &exp_v6[i], sizeof(exp_v6[i])) == 0) {
						matched = 1;
						break;
					}
				}
			}
		}
	} else {
		for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
			if (hw_addr_classify(ai->ai_addr) == HW_ADDR_PUBLIC) {
				matched = 1;
				break;
			}
		}
	}

	freeaddrinfo(res);
	return matched ? 1 : 0;
}

static void record_domain_outcome_ex(hw_acme_client *c, const char *norm, int outcome, int64_t not_after,
                                     uint32_t bmin_override, uint32_t *failures_out, uint64_t *wait_ms_out) {
	uint64_t now = hw_now_ms();
	uint32_t bmin = bmin_override ? bmin_override
	                              : (c->cfg.backoff_min_ms ? c->cfg.backoff_min_ms : HW_ACME_DEFAULT_BACKOFF_MIN_MS);
	uint32_t bmax = c->cfg.backoff_max_ms ? c->cfg.backoff_max_ms : HW_ACME_DEFAULT_BACKOFF_MAX_MS;
	if (bmax < bmin) bmax = bmin;
	uint32_t renew_iv_ms =
	    (c->cfg.renew_check_interval_s ? c->cfg.renew_check_interval_s : HW_ACME_DEFAULT_RENEW_INTERVAL_S) * 1000U;
	uint32_t failures = 0;
	uint64_t wait_ms = 0;

	pthread_mutex_lock(&c->mu);
	acme_domain_state *d = get_or_add_domain_locked(c, norm);
	if (d) {
		d->in_flight = 0;
		d->last_touch_ms = now;
		if (outcome == 1 || outcome == 0) {
			d->failures = 0;
			d->backoff_until_ms = outcome == 0 ? (now + bmin) : 0;
			if (not_after > 0) d->cert_not_after = not_after;
			d->next_check_ms = now + renew_iv_ms;
		} else {
			d->failures++;
			uint32_t shift = d->failures > 16 ? 16 : (d->failures - 1);
			uint64_t wait = (uint64_t)bmin << shift;
			if (wait > bmax) wait = bmax;
			d->backoff_until_ms = now + wait;
			d->next_check_ms = d->backoff_until_ms;
			failures = d->failures;
			wait_ms = wait;
		}
	}
	pthread_mutex_unlock(&c->mu);

	if (failures_out) *failures_out = failures;
	if (wait_ms_out) *wait_ms_out = wait_ms;
}

static void record_domain_outcome(hw_acme_client *c, const char *norm, int outcome, int64_t not_after,
                                  uint32_t *failures_out, uint64_t *wait_ms_out) {
	record_domain_outcome_ex(c, norm, outcome, not_after, 0, failures_out, wait_ms_out);
}

static void invalidate_all_sni_caches(hw_acme_client *c, const char *norm) {
	if (c->cfg.cert_cache) (void)hw_cert_cache_publish_invalidation(c->cfg.cert_cache, norm);

	pthread_mutex_lock(&c->wire_mu);
	hw_tls_tcp_ctx *tctx = c->tls_ctx;
	hw_acme_invalidate_cb cb = c->on_cert_ready;
	void *ud = c->on_cert_ready_ud;
	pthread_mutex_unlock(&c->wire_mu);

	if (tctx) hw_tls_tcp_ctx_invalidate_sni(tctx, norm);
	if (cb) cb(ud, norm);
}

int hw_acme_client_process_domain(hw_acme_client *c, const char *domain) {
	if (!c || !domain) return -1;
	char norm[256];
	int elig = hw_acme_domain_eligible(c, domain, norm);
	if (elig == 0) {
		if (hw_acme_validate_domain(domain, norm) == 0) {
			pthread_mutex_lock(&c->mu);
			neg_cache_put_locked(c, norm, hw_now_ms());
			remove_domain_locked(c, norm);
			pthread_mutex_unlock(&c->mu);
		}
		return 0;
	}
	if (elig < 0) {
		if (hw_acme_validate_domain(domain, norm) == 0) record_domain_outcome(c, norm, -1, 0, NULL, NULL);
		return -1;
	}

	pthread_mutex_lock(&c->mu);
	neg_cache_del_locked(c, norm);
	pthread_mutex_unlock(&c->mu);

	int64_t existing_exp = 0;
	int ex_rc = check_existing_redis_cert(c, norm, &existing_exp);
	if (ex_rc < 0) {
		record_domain_outcome(c, norm, -1, 0, NULL, NULL);
		return -1;
	}
	if (ex_rc == 1 && !cert_needs_renewal(c, existing_exp)) {
		record_domain_outcome(c, norm, 0, existing_exp, NULL, NULL);
		return 0;
	}

	// Skip HTTP-01 issuance when DNS does not resolve to this edge (NXDOMAIN, Cloudflare proxy,
	// or another host). Bypassed for local loopback mock ACME tests unless expected_ips is set.
	if (!acme_directory_is_loopback(c->cfg.directory_url) || c->cfg.expected_ip_count > 0) {
		int dns_rc = hw_acme_dns_preflight(c, norm);
		if (dns_rc == 0) {
			uint32_t dns_bmin = c->cfg.dns_backoff_min_ms ? c->cfg.dns_backoff_min_ms
			                                              : HW_ACME_DEFAULT_DNS_BACKOFF_MIN_MS;
			uint32_t fails = 0;
			uint64_t wait_ms = 0;
			record_domain_outcome_ex(c, norm, -1, 0, dns_bmin, &fails, &wait_ms);
			if (fails == 1) {
				HW_WARN(ACME_TAG, "skipping ACME for %s: DNS does not resolve to this edge (retry in %llus)", norm,
				        (unsigned long long)(wait_ms / 1000));
			} else {
				HW_DEBUG(ACME_TAG, "skipping ACME for %s: DNS mismatch (attempt %u, retry in %llus)", norm, fails,
				         (unsigned long long)(wait_ms / 1000));
			}
			return 0;
		}
		if (dns_rc < 0) {
			record_domain_outcome(c, norm, -1, 0, NULL, NULL);
			return -1;
		}
	}

	int locked = 0;
	if (c->cfg.cert_cache) {
		int lrc = hw_cert_cache_lock_acquire(c->cfg.cert_cache, norm, c->instance_token, HW_ACME_DEFAULT_LOCK_TTL_MS);
		if (lrc == 0) {
			// Another node holds the renewal lock; back off briefly without erroring.
			record_domain_outcome(c, norm, 0, existing_exp, NULL, NULL);
			return 0;
		}
		if (lrc < 0) {
			record_domain_outcome(c, norm, -1, 0, NULL, NULL);
			return -1;
		}
		locked = 1;
	}

	// Double-check Redis after acquiring the distributed lock.
	int64_t after_lock_exp = 0;
	int al_rc = check_existing_redis_cert(c, norm, &after_lock_exp);
	if (al_rc == 1 && !cert_needs_renewal(c, after_lock_exp)) {
		if (locked) (void)hw_cert_cache_lock_release(c->cfg.cert_cache, norm, c->instance_token);
		invalidate_all_sni_caches(c, norm);
		record_domain_outcome(c, norm, 0, after_lock_exp, NULL, NULL);
		return 0;
	}

	pthread_mutex_lock(&c->work_mu);
	int64_t issued_exp = 0;
	int irc = acme_issue_order_locked(c, norm, &issued_exp);
	pthread_mutex_unlock(&c->work_mu);

	if (locked) (void)hw_cert_cache_lock_release(c->cfg.cert_cache, norm, c->instance_token);

	if (irc != 0) {
		uint32_t fails = 0;
		uint64_t wait_ms = 0;
		if (irc == -429) {
			record_domain_outcome_ex(c, norm, -1, 0, 1800000u, &fails, &wait_ms);
		} else {
			record_domain_outcome(c, norm, -1, 0, &fails, &wait_ms);
		}
		if (fails <= 3 || (fails % 6) == 0) {
			HW_WARN(ACME_TAG, "certificate issuance failed for %s (attempt %u, retry in %llus)", norm, fails,
			        (unsigned long long)(wait_ms / 1000));
		} else {
			HW_DEBUG(ACME_TAG, "certificate issuance failed for %s (attempt %u, retry in %llus)", norm, fails,
			         (unsigned long long)(wait_ms / 1000));
		}
		return -1;
	}

	invalidate_all_sni_caches(c, norm);
	record_domain_outcome(c, norm, 1, issued_exp, NULL, NULL);
	HW_INFO(ACME_TAG, "issued certificate for %s", norm);
	return 1;
}

int hw_acme_client_enqueue(hw_acme_client *c, const char *domain) {
	if (!c || !domain) return -1;
	char norm[256];
	if (hw_acme_validate_domain(domain, norm) != 0) return -1;

	uint64_t now = hw_now_ms();
	pthread_mutex_lock(&c->mu);
	if (c->stop || neg_cache_hit_locked(c, norm, now)) {
		pthread_mutex_unlock(&c->mu);
		return 0;
	}
	acme_domain_state *d = find_domain_locked(c, norm);
	if (d) {
		d->last_touch_ms = now;
		if (d->queued || d->in_flight) {
			pthread_mutex_unlock(&c->mu);
			return 0;
		}
		if (d->backoff_until_ms > 0 && now < d->backoff_until_ms) {
			pthread_mutex_unlock(&c->mu);
			return 0;
		}
		if (d->cert_not_after > 0 && !cert_needs_renewal(c, d->cert_not_after)) {
			pthread_mutex_unlock(&c->mu);
			return 0;
		}
	} else if (queue_contains_locked(c, norm)) {
		pthread_mutex_unlock(&c->mu);
		return 0;
	}
	if (c->q_count >= ACME_QUEUE_CAP) {
		pthread_mutex_unlock(&c->mu);
		return 0;
	}

	acme_copy_str(c->queue[c->q_tail], sizeof(c->queue[c->q_tail]), norm);
	c->q_tail = (c->q_tail + 1) % ACME_QUEUE_CAP;
	c->q_count++;
	if (d) d->queued = 1;
	pthread_cond_signal(&c->cond);
	pthread_mutex_unlock(&c->mu);
	return 0;
}

int hw_acme_client_check_renewals(hw_acme_client *c) {
	if (!c) return -1;

	// Seed exact configured non-wildcard server_name hosts so they are also checked periodically.
	pthread_mutex_lock(&c->wire_mu);
	hw_site_table *st = c->sites;
	if (st) atomic_fetch_add_explicit(&st->refs, 1, memory_order_relaxed);
	pthread_mutex_unlock(&c->wire_mu);

	if (st) {
		for (int i = 0; i < st->count; i++) {
			const hw_site *s = &st->sites[i];
			for (int j = 0; j < s->hosts.count; j++) {
				const char *h = s->hosts.pool + s->hosts.off[j];
				char norm[256];
				if (hw_acme_validate_domain(h, norm) == 0) {
					pthread_mutex_lock(&c->mu);
					(void)get_or_add_domain_locked(c, norm);
					pthread_mutex_unlock(&c->mu);
				}
			}
		}
		hw_site_table_unref(st);
	}

	// Snapshot tracked domains eligible for a renewal check outside the lock.
	size_t cap = 0;
	char(*list)[256] = NULL;
	uint64_t now = hw_now_ms();

	pthread_mutex_lock(&c->mu);
	if (c->domain_count > 0) {
		list = calloc(c->domain_count, sizeof(*list));
		if (list) {
			for (size_t i = 0; i < c->domain_count; i++) {
				const acme_domain_state *d = &c->domains[i];
				if (d->queued || d->in_flight) continue;
				if (d->backoff_until_ms > 0 && now < d->backoff_until_ms) continue;
				if (d->cert_not_after > 0 && !cert_needs_renewal(c, d->cert_not_after)) continue;
				snprintf(list[cap++], 256, "%s", d->domain);
			}
		}
	}
	pthread_mutex_unlock(&c->mu);

	int renewed = 0;
	for (size_t i = 0; i < cap; i++) {
		if (hw_acme_client_process_domain(c, list[i]) == 1) renewed++;
	}
	free(list);
	return renewed;
}

static void *acme_worker_main(void *arg) {
	hw_acme_client *c = (hw_acme_client *)arg;
	void *tstack = hw_sys_thread_begin("hw-acme");
	uint32_t renew_s = c->cfg.renew_check_interval_s ? c->cfg.renew_check_interval_s : HW_ACME_DEFAULT_RENEW_INTERVAL_S;
	uint64_t next_renew_ms = hw_now_ms() + (uint64_t)renew_s * 1000ULL;

	for (;;) {
		char domain[256];
		int have_work = 0;
		int do_renew = 0;

		pthread_mutex_lock(&c->mu);
		for (;;) {
			if (c->stop) break;
			if (c->q_count > 0) {
				acme_copy_str(domain, sizeof(domain), c->queue[c->q_head]);
				c->q_head = (c->q_head + 1) % ACME_QUEUE_CAP;
				c->q_count--;
				acme_domain_state *d = find_domain_locked(c, domain);
				if (d) {
					d->queued = 0;
					d->in_flight = 1;
				}
				have_work = 1;
				break;
			}
			uint64_t now = hw_now_ms();
			if (now >= next_renew_ms) {
				do_renew = 1;
				next_renew_ms = now + (uint64_t)renew_s * 1000ULL;
				break;
			}
			uint64_t wait_ms = next_renew_ms - now;
			if (wait_ms > 1000ULL) wait_ms = 1000ULL;
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec += (time_t)(wait_ms / 1000ULL);
			ts.tv_nsec += (long)((wait_ms % 1000ULL) * 1000000ULL);
			if (ts.tv_nsec >= 1000000000L) {
				ts.tv_sec += 1;
				ts.tv_nsec -= 1000000000L;
			}
			pthread_cond_timedwait(&c->cond, &c->mu, &ts);
		}
		int stopping = c->stop;
		pthread_mutex_unlock(&c->mu);

		if (stopping) break;
		if (have_work) {
			(void)hw_acme_client_process_domain(c, domain);
		} else if (do_renew) {
			(void)hw_acme_client_check_renewals(c);
		}
	}

	hw_sys_thread_end(tstack);
	return NULL;
}

// ---- Public lifecycle API --------------------------------------------------------------------

void hw_acme_config_defaults(hw_acme_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	acme_copy_str(cfg->directory_url, sizeof(cfg->directory_url), HW_ACME_DEFAULT_DIRECTORY);
	memcpy(cfg->redis_cert_pattern, "auto-ssl:%s:latest", 19);
	memcpy(cfg->linkroute_key, "linkroute:v1", 13);
	memcpy(cfg->account_key_redis, "holywisp:acme:account_key", 26);
	cfg->verify_tls = 1;
	cfg->renew_before_s = (uint32_t)HW_ACME_RENEW_WINDOW_S;
	cfg->renew_check_interval_s = HW_ACME_DEFAULT_RENEW_INTERVAL_S;
	cfg->poll_interval_ms = HW_ACME_DEFAULT_POLL_MS;
	cfg->poll_timeout_ms = HW_ACME_DEFAULT_POLL_TIMEOUT_MS;
	cfg->http_timeout_ms = HW_ACME_DEFAULT_HTTP_TIMEOUT_MS;
	cfg->backoff_min_ms = HW_ACME_DEFAULT_BACKOFF_MIN_MS;
	cfg->backoff_max_ms = HW_ACME_DEFAULT_BACKOFF_MAX_MS;
	cfg->dns_backoff_min_ms = HW_ACME_DEFAULT_DNS_BACKOFF_MIN_MS;
}

hw_acme_client *hw_acme_client_new(const hw_acme_config *cfg) {
	if (!cfg) return NULL;
	hw_acme_client *c = calloc(1, sizeof(*c));
	if (!c) return NULL;
	c->cfg = *cfg;
	if (!c->cfg.directory_url[0]) {
		snprintf(c->cfg.directory_url, sizeof(c->cfg.directory_url), "%s", HW_ACME_DEFAULT_DIRECTORY);
	}
	if (!c->cfg.redis_cert_pattern[0]) {
		snprintf(c->cfg.redis_cert_pattern, sizeof(c->cfg.redis_cert_pattern), "auto-ssl:%%s:latest");
	}
	if (!c->cfg.linkroute_key[0]) snprintf(c->cfg.linkroute_key, sizeof(c->cfg.linkroute_key), "linkroute:v1");
	if (!c->cfg.account_key_redis[0]) {
		snprintf(c->cfg.account_key_redis, sizeof(c->cfg.account_key_redis), "holywisp:acme:account_key");
	}
	if (c->cfg.renew_before_s == 0) c->cfg.renew_before_s = (uint32_t)HW_ACME_RENEW_WINDOW_S;
	if (c->cfg.renew_check_interval_s == 0) c->cfg.renew_check_interval_s = HW_ACME_DEFAULT_RENEW_INTERVAL_S;
	if (c->cfg.poll_interval_ms == 0) c->cfg.poll_interval_ms = HW_ACME_DEFAULT_POLL_MS;
	if (c->cfg.poll_timeout_ms == 0) c->cfg.poll_timeout_ms = HW_ACME_DEFAULT_POLL_TIMEOUT_MS;
	if (c->cfg.http_timeout_ms == 0) c->cfg.http_timeout_ms = HW_ACME_DEFAULT_HTTP_TIMEOUT_MS;
	if (c->cfg.backoff_min_ms == 0) c->cfg.backoff_min_ms = HW_ACME_DEFAULT_BACKOFF_MIN_MS;
	if (c->cfg.backoff_max_ms == 0) c->cfg.backoff_max_ms = HW_ACME_DEFAULT_BACKOFF_MAX_MS;
	if (c->cfg.dns_backoff_min_ms == 0) c->cfg.dns_backoff_min_ms = HW_ACME_DEFAULT_DNS_BACKOFF_MIN_MS;

	c->redis = c->cfg.redis ? c->cfg.redis : hw_cert_cache_redis(c->cfg.cert_cache);

	c->http_ssl_ctx = SSL_CTX_new(TLS_client_method());
	if (!c->http_ssl_ctx) {
		hw_memzero(c->cfg.account_key_pem, sizeof(c->cfg.account_key_pem));
		free(c);
		return NULL;
	}
	(void)SSL_CTX_set_min_proto_version(c->http_ssl_ctx, TLS1_2_VERSION);
	if (c->cfg.verify_tls) {
		if (c->cfg.ca_file && c->cfg.ca_file[0]) {
			if (SSL_CTX_load_verify_locations(c->http_ssl_ctx, c->cfg.ca_file, NULL) != 1) {
				SSL_CTX_free(c->http_ssl_ctx);
				hw_memzero(c->cfg.account_key_pem, sizeof(c->cfg.account_key_pem));
				free(c);
				return NULL;
			}
		} else {
			(void)SSL_CTX_set_default_verify_paths(c->http_ssl_ctx);
		}
		SSL_CTX_set_verify(c->http_ssl_ctx, SSL_VERIFY_PEER, NULL);
	} else {
		SSL_CTX_set_verify(c->http_ssl_ctx, SSL_VERIFY_NONE, NULL);
	}

	uint8_t tok_raw[16];
	if (hw_sys_random(tok_raw, sizeof(tok_raw)) != 0) RAND_bytes(tok_raw, (int)sizeof(tok_raw));
	for (size_t i = 0; i < sizeof(tok_raw); i++) {
		c->instance_token[2 * i] = ACME_HEX_LOWER[tok_raw[i] >> 4];
		c->instance_token[2 * i + 1] = ACME_HEX_LOWER[tok_raw[i] & 15];
	}
	c->instance_token[32] = '\0';

	pthread_mutex_init(&c->mu, NULL);
	pthread_cond_init(&c->cond, NULL);
	pthread_mutex_init(&c->wire_mu, NULL);
	pthread_mutex_init(&c->chal_mu, NULL);
	pthread_mutex_init(&c->work_mu, NULL);

	if (c->cfg.sites) {
		atomic_fetch_add_explicit(&c->cfg.sites->refs, 1, memory_order_relaxed);
		c->sites = c->cfg.sites;
	}
	c->tls_ctx = c->cfg.tls_ctx;
	c->on_cert_ready = c->cfg.on_cert_ready;
	c->on_cert_ready_ud = c->cfg.on_cert_ready_ud;

	if (pthread_create(&c->th, NULL, acme_worker_main, c) != 0) {
		hw_acme_client_free(c);
		return NULL;
	}
	c->started = 1;
	return c;
}

void hw_acme_client_free(hw_acme_client *c) {
	if (!c) return;
	if (c->started) {
		pthread_mutex_lock(&c->mu);
		c->stop = 1;
		pthread_cond_broadcast(&c->cond);
		pthread_mutex_unlock(&c->mu);
		pthread_join(c->th, NULL);
		c->started = 0;
	}
	pthread_mutex_lock(&c->wire_mu);
	hw_site_table *st = c->sites;
	c->sites = NULL;
	pthread_mutex_unlock(&c->wire_mu);
	hw_site_table_unref(st);

	EVP_PKEY_free(c->acct_key);
	SSL_CTX_free(c->http_ssl_ctx);
	free(c->domains);
	pthread_mutex_destroy(&c->mu);
	pthread_cond_destroy(&c->cond);
	pthread_mutex_destroy(&c->wire_mu);
	pthread_mutex_destroy(&c->chal_mu);
	pthread_mutex_destroy(&c->work_mu);
	hw_memzero(c->cfg.account_key_pem, sizeof(c->cfg.account_key_pem));
	free(c);
}

void hw_acme_client_set_sites(hw_acme_client *c, hw_site_table *sites) {
	if (!c) return;
	if (sites) atomic_fetch_add_explicit(&sites->refs, 1, memory_order_relaxed);
	pthread_mutex_lock(&c->wire_mu);
	hw_site_table *old = c->sites;
	c->sites = sites;
	pthread_mutex_unlock(&c->wire_mu);
	pthread_mutex_lock(&c->mu);
	c->neg_count = 0;
	c->neg_cursor = 0;
	pthread_mutex_unlock(&c->mu);
	hw_site_table_unref(old);
}

void hw_acme_client_set_tls_ctx(hw_acme_client *c, hw_tls_tcp_ctx *tls_ctx) {
	if (!c) return;
	pthread_mutex_lock(&c->wire_mu);
	c->tls_ctx = tls_ctx;
	pthread_mutex_unlock(&c->wire_mu);
}

void hw_acme_client_set_invalidate_cb(hw_acme_client *c, hw_acme_invalidate_cb cb, void *ud) {
	if (!c) return;
	pthread_mutex_lock(&c->wire_mu);
	c->on_cert_ready = cb;
	c->on_cert_ready_ud = ud;
	pthread_mutex_unlock(&c->wire_mu);
}

#else // !HW_HAVE_OPENSSL

#include <errno.h>
#include <string.h>

void hw_acme_config_defaults(hw_acme_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
}

hw_acme_client *hw_acme_client_new(const hw_acme_config *cfg) {
	(void)cfg;
	errno = ENOSYS;
	return NULL;
}

void hw_acme_client_free(hw_acme_client *c) {
	(void)c;
}

void hw_acme_client_set_sites(hw_acme_client *c, hw_site_table *sites) {
	(void)c;
	(void)sites;
}

void hw_acme_client_set_tls_ctx(hw_acme_client *c, hw_tls_tcp_ctx *tls_ctx) {
	(void)c;
	(void)tls_ctx;
}

void hw_acme_client_set_invalidate_cb(hw_acme_client *c, hw_acme_invalidate_cb cb, void *ud) {
	(void)c;
	(void)cb;
	(void)ud;
}

int hw_acme_validate_domain(const char *domain, char out[256]) {
	(void)domain;
	(void)out;
	return -1;
}

int hw_acme_domain_eligible(hw_acme_client *c, const char *domain, char norm_out[256]) {
	(void)c;
	(void)domain;
	(void)norm_out;
	return 0;
}

int hw_acme_client_enqueue(hw_acme_client *c, const char *domain) {
	(void)c;
	(void)domain;
	return -1;
}

int hw_acme_client_process_domain(hw_acme_client *c, const char *domain) {
	(void)c;
	(void)domain;
	return -1;
}

int hw_acme_client_check_renewals(hw_acme_client *c) {
	(void)c;
	return -1;
}

int hw_acme_client_challenge_get(hw_acme_client *c, const char *token, char *out, size_t out_cap) {
	(void)c;
	(void)token;
	(void)out;
	(void)out_cap;
	return -1;
}

int hw_acme_dns_preflight(hw_acme_client *c, const char *domain) {
	(void)c;
	(void)domain;
	return 0;
}

#endif // HW_HAVE_OPENSSL
