/*
 * src/npm/cf_pages.c - Pure C11 BLAKE3 and zero-wrangler Cloudflare Pages Direct Upload.
 *
 * Replaces the JS deployPages / blake3Hex32 / getCloudflareStatus paths for zero-Node.js
 * deploys (`holywisp cf pages`, `holywisp cf status`, and `holywisp pm-deploy`).
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "holywisp/base64.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

extern int hw_hnpm_http_request(const char *method, const char *url, const char *content_type, const char *accept,
                                const char *bearer, const uint8_t *body, size_t body_len, uint8_t **out_body,
                                size_t *out_len, long *out_status);
extern void hw_hnpm_notify_lil_xan(const char *event, const char *detail);

void hw_blake3_hex32(const uint8_t *data, size_t len, char out_hex[33]);
int hw_hnpm_cf_pages_deploy(const char *dir, const char *project, const char *domain, const char *account_id,
                            const char *branch, int dry_run);
int hw_hnpm_cf_cli(int argc, char **argv);

#define CF_API_BASE         "https://api.cloudflare.com/client/v4"
#define CF_OAUTH_TOKEN_URL  "https://dash.cloudflare.com/oauth2/token"
#define CF_OAUTH_CLIENT_ID  "54d11594-84e4-41aa-b438-e81b8fa78ee7"
#define CF_EDGE_CONFIG      "/etc/holywisp/cloudflare.toml"
#define CF_DEFAULT_EDGE_IP  "91.199.82.174"
#define CF_OAUTH_MARGIN_SEC 300
#define CF_MAX_BATCH_BYTES  (18u * 1024u * 1024u)
#define CF_MAX_FILE_BYTES   (25u * 1024u * 1024u)

static const char CF_HEX_LOWER[] = "0123456789abcdef";
static const char CF_HEX_UPPER[] = "0123456789ABCDEF";

static const uint8_t CF_WS_LUT[256] = {
	[' '] = 1, ['\t'] = 1, ['\r'] = 1, ['\n'] = 1,
};

static const uint8_t CF_URL_UNRESERVED_LUT[256] = {
	['-'] = 1, ['.'] = 1, ['_'] = 1, ['~'] = 1,
	['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1,
	['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
	['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1,
	['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
	['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1,
	['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
	['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
	['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1,
	['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1,
	['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1,
	['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1,
	['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

static const int8_t CF_HEX_VAL_LUT[256] = {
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

static uint64_t cf_hash32_key(const char hex[33]) {
	uint64_t v = 0;
	for (int i = 0; i < 16; i++) {
		int8_t d = CF_HEX_VAL_LUT[(unsigned char)hex[i]];
		v = (v << 4) | (uint64_t)(d >= 0 ? d : 0);
	}
	return v ? v : 1u;
}

typedef struct {
	char (*keys)[33];
	uint64_t *tags;
	size_t cap;
	size_t count;
} cf_hash_set;

static void cf_hset_free(cf_hash_set *hs) {
	free(hs->keys);
	free(hs->tags);
	hs->keys = NULL;
	hs->tags = NULL;
	hs->cap = 0;
	hs->count = 0;
}

static int cf_hset_grow(cf_hash_set *hs, size_t new_cap) {
	char (*nkeys)[33] = calloc(new_cap, sizeof(*nkeys));
	uint64_t *ntags = calloc(new_cap, sizeof(*ntags));
	if (!nkeys || !ntags) {
		free(nkeys);
		free(ntags);
		return -1;
	}
	size_t mask = new_cap - 1;
	for (size_t i = 0; i < hs->cap; i++) {
		if (!hs->tags[i]) continue;
		size_t slot = (size_t)(hs->tags[i] & mask);
		while (ntags[slot]) slot = (slot + 1) & mask;
		ntags[slot] = hs->tags[i];
		memcpy(nkeys[slot], hs->keys[i], 33);
	}
	free(hs->keys);
	free(hs->tags);
	hs->keys = nkeys;
	hs->tags = ntags;
	hs->cap = new_cap;
	return 0;
}

static int cf_hset_contains(const cf_hash_set *hs, const char hex[33]) {
	if (!hs || hs->cap == 0) return 0;
	uint64_t tag = cf_hash32_key(hex);
	size_t mask = hs->cap - 1;
	size_t slot = (size_t)(tag & mask);
	while (hs->tags[slot]) {
		if (hs->tags[slot] == tag && memcmp(hs->keys[slot], hex, 32) == 0) return 1;
		slot = (slot + 1) & mask;
	}
	return 0;
}

// Returns 1 if newly inserted, 0 if already present, -1 on OOM.
static int cf_hset_insert(cf_hash_set *hs, const char hex[33]) {
	if (hs->cap == 0) {
		if (cf_hset_grow(hs, 256) != 0) return -1;
	} else if (hs->count * 2 >= hs->cap) {
		if (cf_hset_grow(hs, hs->cap * 2) != 0) return -1;
	}
	uint64_t tag = cf_hash32_key(hex);
	size_t mask = hs->cap - 1;
	size_t slot = (size_t)(tag & mask);
	while (hs->tags[slot]) {
		if (hs->tags[slot] == tag && memcmp(hs->keys[slot], hex, 32) == 0) return 0;
		slot = (slot + 1) & mask;
	}
	hs->tags[slot] = tag;
	memcpy(hs->keys[slot], hex, 32);
	hs->keys[slot][32] = '\0';
	hs->count++;
	return 1;
}

/* ---- Pure C11 BLAKE3 (32-hex-char / 128-bit output for Cloudflare Pages) ---- */
static const uint32_t B3_IV[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
};

#define B3_CHUNK_START 1u
#define B3_CHUNK_END   2u
#define B3_PARENT      4u
#define B3_ROOT        8u

static inline uint32_t b3_rotr(uint32_t x, unsigned int n) {
	return (x >> n) | (x << (32u - n));
}

static inline void b3_g(uint32_t s[16], int a, int b, int c, int d, uint32_t mx, uint32_t my) {
	s[a] = s[a] + s[b] + mx;
	s[d] = b3_rotr(s[d] ^ s[a], 16);
	s[c] = s[c] + s[d];
	s[b] = b3_rotr(s[b] ^ s[c], 12);
	s[a] = s[a] + s[b] + my;
	s[d] = b3_rotr(s[d] ^ s[a], 8);
	s[c] = s[c] + s[d];
	s[b] = b3_rotr(s[b] ^ s[c], 7);
}

static void b3_compress(const uint32_t cv[8], const uint32_t block_words[16], uint32_t block_len, uint64_t counter,
                        uint32_t flags, uint32_t out[16]) {
	uint32_t m[16];
	memcpy(m, block_words, sizeof(m));
	uint32_t s[16] = {
	    cv[0],
	    cv[1],
	    cv[2],
	    cv[3],
	    cv[4],
	    cv[5],
	    cv[6],
	    cv[7],
	    B3_IV[0],
	    B3_IV[1],
	    B3_IV[2],
	    B3_IV[3],
	    (uint32_t)(counter & 0xffffffffu),
	    (uint32_t)(counter >> 32),
	    block_len,
	    flags,
	};
	for (int r = 0; r < 7; r++) {
		b3_g(s, 0, 4, 8, 12, m[0], m[1]);
		b3_g(s, 1, 5, 9, 13, m[2], m[3]);
		b3_g(s, 2, 6, 10, 14, m[4], m[5]);
		b3_g(s, 3, 7, 11, 15, m[6], m[7]);
		b3_g(s, 0, 5, 10, 15, m[8], m[9]);
		b3_g(s, 1, 6, 11, 12, m[10], m[11]);
		b3_g(s, 2, 7, 8, 13, m[12], m[13]);
		b3_g(s, 3, 4, 9, 14, m[14], m[15]);
		if (r < 6) {
			uint32_t m0 = m[2], m1 = m[6], m2 = m[3], m3 = m[10];
			uint32_t m4 = m[7], m5 = m[0], m6 = m[4], m7 = m[13];
			uint32_t m8 = m[1], m9 = m[11], m10 = m[12], m11 = m[5];
			uint32_t m12 = m[9], m13 = m[14], m14 = m[15], m15 = m[8];
			m[0] = m0; m[1] = m1; m[2] = m2; m[3] = m3;
			m[4] = m4; m[5] = m5; m[6] = m6; m[7] = m7;
			m[8] = m8; m[9] = m9; m[10] = m10; m[11] = m11;
			m[12] = m12; m[13] = m13; m[14] = m14; m[15] = m15;
		}
	}
	for (int i = 0; i < 8; i++) {
		s[i] ^= s[i + 8];
		s[i + 8] ^= cv[i];
	}
	memcpy(out, s, sizeof(s));
}

static void b3_words_from_bytes(const uint8_t *bytes, size_t len, uint32_t w[16]) {
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
	if (len == 64) {
		memcpy(w, bytes, 64);
		return;
	}
	memset(w, 0, 16 * sizeof(uint32_t));
	if (len > 0) memcpy(w, bytes, len);
#else
	memset(w, 0, 16 * sizeof(uint32_t));
	for (size_t i = 0; i < len; i++) {
		w[i >> 2] |= (uint32_t)bytes[i] << ((i & 3u) * 8u);
	}
#endif
}

static void b3_push_cv(uint32_t stack[54][8], size_t *stack_len, uint32_t cv[8], uint64_t total_chunks) {
	while ((total_chunks & 1u) == 0 && *stack_len > 0) {
		uint32_t parent_block[16];
		memcpy(parent_block, stack[--(*stack_len)], 8 * sizeof(uint32_t));
		memcpy(parent_block + 8, cv, 8 * sizeof(uint32_t));
		uint32_t out[16];
		b3_compress(B3_IV, parent_block, 64, 0, B3_PARENT, out);
		memcpy(cv, out, 8 * sizeof(uint32_t));
		total_chunks >>= 1;
	}
	if (*stack_len < 54) memcpy(stack[(*stack_len)++], cv, 8 * sizeof(uint32_t));
}

void hw_blake3_hex32(const uint8_t *data, size_t len, char out_hex[33]) {
	uint32_t stack[54][8];
	size_t stack_len = 0;
	uint32_t output_cv[8];
	uint32_t output_block[16];
	uint32_t output_block_len = 0;
	uint64_t output_counter = 0;
	uint32_t output_flags = B3_ROOT;

	memcpy(output_cv, B3_IV, sizeof(output_cv));
	memset(output_block, 0, sizeof(output_block));

	if (len == 0) {
		output_flags = B3_CHUNK_START | B3_CHUNK_END | B3_ROOT;
	} else {
		size_t offset = 0;
		uint64_t chunk_index = 0;
		while (offset < len) {
			size_t chunk_len = len - offset;
			if (chunk_len > 1024u) chunk_len = 1024u;
			int is_last_chunk = (offset + chunk_len >= len);
			uint32_t cv[8];
			memcpy(cv, B3_IV, sizeof(cv));
			size_t coff = 0;
			while (coff < chunk_len) {
				size_t blen = chunk_len - coff;
				if (blen > 64u) blen = 64u;
				uint32_t words[16];
				b3_words_from_bytes(data + offset + coff, blen, words);
				uint32_t flags = 0;
				if (coff == 0) flags |= B3_CHUNK_START;
				int is_last_block = (coff + blen >= chunk_len);
				if (is_last_block) flags |= B3_CHUNK_END;

				if (is_last_chunk && is_last_block) {
					if (stack_len == 0) {
						memcpy(output_cv, cv, sizeof(output_cv));
						memcpy(output_block, words, sizeof(output_block));
						output_block_len = (uint32_t)blen;
						output_counter = chunk_index;
						output_flags = flags | B3_ROOT;
					} else {
						uint32_t tmp[16];
						b3_compress(cv, words, (uint32_t)blen, chunk_index, flags, tmp);
						uint32_t cur[8];
						memcpy(cur, tmp, sizeof(cur));
						while (stack_len > 0) {
							uint32_t parent_block[16];
							memcpy(parent_block, stack[--stack_len], 8 * sizeof(uint32_t));
							memcpy(parent_block + 8, cur, 8 * sizeof(uint32_t));
							if (stack_len == 0) {
								memcpy(output_cv, B3_IV, sizeof(output_cv));
								memcpy(output_block, parent_block, sizeof(output_block));
								output_block_len = 64;
								output_counter = 0;
								output_flags = B3_PARENT | B3_ROOT;
							} else {
								b3_compress(B3_IV, parent_block, 64, 0, B3_PARENT, tmp);
								memcpy(cur, tmp, sizeof(cur));
							}
						}
					}
					break;
				}
				uint32_t tmp[16];
				b3_compress(cv, words, (uint32_t)blen, chunk_index, flags, tmp);
				memcpy(cv, tmp, sizeof(cv));
				coff += blen;
			}
			if (!is_last_chunk) {
				chunk_index++;
				b3_push_cv(stack, &stack_len, cv, chunk_index);
			}
			offset += chunk_len;
		}
	}

	uint32_t final_state[16];
	b3_compress(output_cv, output_block, output_block_len, output_counter, output_flags, final_state);
	for (int i = 0; i < 4; i++) {
		uint32_t w = final_state[i];
		for (int b = 0; b < 4; b++) {
			uint8_t byte = (uint8_t)((w >> (b * 8)) & 0xffu);
			out_hex[i * 8 + b * 2] = CF_HEX_LOWER[byte >> 4];
			out_hex[i * 8 + b * 2 + 1] = CF_HEX_LOWER[byte & 0x0fu];
		}
	}
	out_hex[32] = '\0';
}

/* ---- Dynamic buffer & JSON helpers ---- */
typedef struct {
	char *data;
	size_t len;
	size_t cap;
} cf_sb;

static void cf_sb_init(cf_sb *b) {
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

static void cf_sb_free(cf_sb *b) {
	free(b->data);
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

static int cf_sb_reserve(cf_sb *b, size_t add) {
	size_t need = b->len + add + 1;
	if (need <= b->cap) return 0;
	size_t ncap = b->cap ? b->cap : 1024;
	while (ncap < need) ncap *= 2;
	char *p = realloc(b->data, ncap);
	if (!p) return -1;
	b->data = p;
	b->cap = ncap;
	return 0;
}

static void cf_sb_append_n(cf_sb *b, const char *s, size_t n) {
	if (!s || n == 0) return;
	if (cf_sb_reserve(b, n) != 0) return;
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
}

static void cf_sb_puts(cf_sb *b, const char *s) {
	if (s) cf_sb_append_n(b, s, strlen(s));
}

static void cf_sb_json_esc(cf_sb *b, const char *s) {
	if (!s) return;
	const char *p = s;
	while (*p) {
		const char *run = p;
		while (*p && *p != '"' && *p != '\\' && *p != '\n' && *p != '\r' && *p != '\t') p++;
		if (p > run) cf_sb_append_n(b, run, (size_t)(p - run));
		if (!*p) break;
		char c = *p++;
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', c};
			cf_sb_append_n(b, esc, 2);
		} else if (c == '\n') {
			cf_sb_append_n(b, "\\n", 2);
		} else if (c == '\r') {
			cf_sb_append_n(b, "\\r", 2);
		} else if (c == '\t') {
			cf_sb_append_n(b, "\\t", 2);
		}
	}
}

static int cf_json_get_str(const char *json, const char *key, char *out, size_t cap) {
	if (!json || !key || !out || cap == 0) return -1;
	out[0] = '\0';
	char needle[128];
	size_t klen = strlen(key);
	if (klen + 3 > sizeof(needle)) return -1;
	needle[0] = '"';
	memcpy(needle + 1, key, klen);
	needle[1 + klen] = '"';
	needle[2 + klen] = '\0';
	const char *p = strstr(json, needle);
	if (!p) return -1;
	p += klen + 2;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p != ':') return -1;
	p++;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p != '"') return -1;
	p++;
	size_t o = 0;
	while (*p && *p != '"' && o + 1 < cap) {
		if (*p == '\\' && p[1]) p++;
		out[o++] = *p++;
	}
	out[o] = '\0';
	return 0;
}

/* ---- Lightweight JSON cursor helpers for Cloudflare API objects/arrays ---- */
static const char *cf_jws(const char *p) {
	if (!p) return NULL;
	while (CF_WS_LUT[(unsigned char)*p]) p++;
	return p;
}

static const char *cf_jskp(const char *p) {
	p = cf_jws(p);
	if (!p || !*p) return p;
	if (*p == '"') {
		p++;
		while (*p) {
			if (*p == '\\' && p[1]) {
				p += 2;
				continue;
			}
			if (*p == '"') return p + 1;
			p++;
		}
		return p;
	}
	if (*p == '{' || *p == '[') {
		char open = *p, close = (*p == '{') ? '}' : ']';
		int depth = 0;
		while (*p) {
			if (*p == '"') {
				p = cf_jskp(p);
				continue;
			}
			if (*p == open)
				depth++;
			else if (*p == close) {
				depth--;
				if (depth == 0) return p + 1;
			}
			p++;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
	return p;
}

static const char *cf_jfind(const char *obj, const char *key) {
	const char *p = cf_jws(obj);
	if (!p || *p != '{') return NULL;
	p++;
	size_t klen = strlen(key);
	while (*p) {
		p = cf_jws(p);
		if (*p == '}' || !*p) return NULL;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') return NULL;
		const char *ks = p + 1;
		const char *ke = cf_jskp(p);
		if (!ke || ke <= ks || *(ke - 1) != '"') return NULL;
		size_t slen = (size_t)((ke - 1) - ks);
		p = cf_jws(ke);
		if (*p != ':') return NULL;
		const char *val = cf_jws(p + 1);
		if (slen == klen && memcmp(ks, key, klen) == 0) return val;
		p = cf_jskp(val);
	}
	return NULL;
}

static int cf_jstr(const char *obj, const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	out[0] = '\0';
	const char *v = cf_jfind(obj, key);
	if (!v || *v != '"') return -1;
	v++;
	size_t o = 0;
	while (*v && *v != '"' && o + 1 < cap) {
		if (*v == '\\' && v[1]) {
			v++;
			if (*v == 'n')
				out[o++] = '\n';
			else if (*v == 'r')
				out[o++] = '\r';
			else if (*v == 't')
				out[o++] = '\t';
			else
				out[o++] = *v;
			v++;
		} else {
			out[o++] = *v++;
		}
	}
	out[o] = '\0';
	return 0;
}

static int cf_jbool(const char *obj, const char *key, int def) {
	const char *v = cf_jfind(obj, key);
	if (!v) return def;
	if (strncmp(v, "true", 4) == 0) return 1;
	if (strncmp(v, "false", 5) == 0) return 0;
	return def;
}

static int cf_jiter(const char *arr, const char **cursor, const char **out_elem) {
	const char *p = *cursor ? *cursor : cf_jws(arr);
	if (!p) return 0;
	if (*cursor == NULL) {
		if (*p != '[') return 0;
		p++;
	}
	p = cf_jws(p);
	while (*p == ',') p = cf_jws(p + 1);
	if (!*p || *p == ']') return 0;
	*out_elem = p;
	*cursor = cf_jskp(p);
	return 1;
}

static void cf_sb_json_str(cf_sb *b, const char *s) {
	cf_sb_puts(b, "\"");
	cf_sb_json_esc(b, s ? s : "");
	cf_sb_puts(b, "\"");
}

static void cf_sb_json_raw(cf_sb *b, const char *val, const char *fallback) {
	if (!val) {
		cf_sb_puts(b, fallback);
		return;
	}
	val = cf_jws(val);
	const char *end = cf_jskp(val);
	if (!end || end <= val) {
		cf_sb_puts(b, fallback);
		return;
	}
	cf_sb_append_n(b, val, (size_t)(end - val));
}

static void cf_json_error(const char *resp, char *out, size_t cap) {
	if (!out || cap == 0) return;
	out[0] = '\0';
	if (!resp) return;
	const char *errs = cf_jfind(resp, "errors");
	if (errs && *errs == '[') {
		const char *cur = NULL, *elem = NULL;
		if (cf_jiter(errs, &cur, &elem) && cf_jstr(elem, "message", out, cap) == 0 && out[0]) return;
	}
	size_t n = strlen(resp);
	if (n > 200) n = 200;
	if (n >= cap) n = cap - 1;
	memcpy(out, resp, n);
	out[n] = '\0';
}

static int cf_ends_with_ci(const char *s, const char *suffix) {
	if (!s || !suffix) return 0;
	size_t sl = strlen(s), xl = strlen(suffix);
	if (sl < xl) return 0;
	return strcasecmp(s + sl - xl, suffix) == 0;
}

static void cf_normalize_host(const char *in, char *out, size_t cap) {
	size_t o = 0;
	for (const char *p = in ? in : ""; *p && o + 1 < cap; p++) {
		out[o++] = (char)tolower((unsigned char)*p);
	}
	out[o] = '\0';
	while (o > 0 && out[o - 1] == '.') out[--o] = '\0';
}

static uint8_t *cf_read_file(const char *path, size_t max_bytes, size_t *out_len) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > max_bytes) {
		close(fd);
		return NULL;
	}
	size_t sz = (size_t)st.st_size;
	uint8_t *buf = malloc(sz + 1);
	if (!buf) {
		close(fd);
		return NULL;
	}
	size_t off = 0;
	while (off < sz) {
		ssize_t r = read(fd, buf + off, sz - off);
		if (r <= 0) {
			if (r < 0 && errno == EINTR) continue;
			break;
		}
		off += (size_t)r;
	}
	close(fd);
	buf[off] = '\0';
	if (out_len) *out_len = off;
	return buf;
}

/* ---- Cloudflare credentials + OAuth auto-refresh ---- */
typedef struct {
	char token[1024];
	char refresh_token[1024];
	char expiration_time[64];
	char account_id[128];
	char auth_type[16];
	char source[PATH_MAX];
	int refreshed;
} cf_creds;

static void trim_ws(char *s) {
	char *p = s;
	while (*p && isspace((unsigned char)*p)) p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
	size_t l = strlen(s);
	while (l > 0 && isspace((unsigned char)s[l - 1])) s[--l] = '\0';
}

static void unquote_val(char *s) {
	trim_ws(s);
	size_t l = strlen(s);
	if (l >= 2 && ((s[0] == '"' && s[l - 1] == '"') || (s[0] == '\'' && s[l - 1] == '\''))) {
		s[l - 1] = '\0';
		memmove(s, s + 1, l - 1);
	}
}

static int parse_toml_creds(const char *path, cf_creds *out) {
	size_t len = 0;
	uint8_t *raw = cf_read_file(path, 256u * 1024u, &len);
	if (!raw) return -1;
	memset(out, 0, sizeof(*out));
	char api_tok[1024] = "";
	char oauth_tok[1024] = "";

	char *line = (char *)raw;
	while (line && *line) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		char *hash = NULL;
		int in_d = 0, in_s = 0;
		for (char *c = line; *c; c++) {
			if (*c == '"' && !in_s)
				in_d = !in_d;
			else if (*c == '\'' && !in_d)
				in_s = !in_s;
			else if (*c == '#' && !in_d && !in_s) {
				hash = c;
				break;
			}
		}
		if (hash) *hash = '\0';
		trim_ws(line);
		if (line[0] && line[0] != '[') {
			char *eq = strchr(line, '=');
			if (eq) {
				*eq = '\0';
				char *k = line;
				char *v = eq + 1;
				trim_ws(k);
				unquote_val(v);
				if (strcmp(k, "api_token") == 0)
					snprintf(api_tok, sizeof(api_tok), "%s", v);
				else if (strcmp(k, "oauth_token") == 0)
					snprintf(oauth_tok, sizeof(oauth_tok), "%s", v);
				else if (strcmp(k, "refresh_token") == 0)
					snprintf(out->refresh_token, sizeof(out->refresh_token), "%s", v);
				else if (strcmp(k, "expiration_time") == 0)
					snprintf(out->expiration_time, sizeof(out->expiration_time), "%s", v);
				else if (strcmp(k, "account_id") == 0)
					snprintf(out->account_id, sizeof(out->account_id), "%s", v);
			}
		}
		line = nl ? nl + 1 : NULL;
	}
	free(raw);

	if (api_tok[0]) {
		snprintf(out->token, sizeof(out->token), "%s", api_tok);
		snprintf(out->auth_type, sizeof(out->auth_type), "api_token");
		snprintf(out->source, sizeof(out->source), "%s", path);
		return 0;
	}
	if (oauth_tok[0]) {
		snprintf(out->token, sizeof(out->token), "%s", oauth_tok);
		snprintf(out->auth_type, sizeof(out->auth_type), "oauth");
		snprintf(out->source, sizeof(out->source), "%s", path);
		return 0;
	}
	return -1;
}

static int parse_iso_utc(const char *s, time_t *out) {
	int Y = 0, M = 0, D = 0, h = 0, m = 0, sec = 0;
	if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6) return -1;
	struct tm tm;
	memset(&tm, 0, sizeof(tm));
	tm.tm_year = Y - 1900;
	tm.tm_mon = M - 1;
	tm.tm_mday = D;
	tm.tm_hour = h;
	tm.tm_min = m;
	tm.tm_sec = sec;
	*out = timegm(&tm);
	return 0;
}

static int url_encode_form(const char *src, char *out, size_t cap) {
	size_t o = 0;
	for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
		unsigned char c = *p;
		if (CF_URL_UNRESERVED_LUT[c]) {
			if (o + 1 >= cap) return -1;
			out[o++] = (char)c;
		} else {
			if (o + 3 >= cap) return -1;
			out[o++] = '%';
			out[o++] = CF_HEX_UPPER[c >> 4];
			out[o++] = CF_HEX_UPPER[c & 0x0fu];
		}
	}
	out[o] = '\0';
	return 0;
}

static int cf_refresh_oauth(cf_creds *c) {
	if (!c->refresh_token[0]) return -1;
	char enc_rt[2048];
	if (url_encode_form(c->refresh_token, enc_rt, sizeof(enc_rt)) != 0) return -1;
	char body[2304];
	int blen = snprintf(body, sizeof(body), "grant_type=refresh_token&refresh_token=%s&client_id=%s", enc_rt,
	                    CF_OAUTH_CLIENT_ID);
	if (blen <= 0 || (size_t)blen >= sizeof(body)) return -1;

	uint8_t *resp = NULL;
	size_t rlen = 0;
	long status = 0;
	if (hw_hnpm_http_request("POST", CF_OAUTH_TOKEN_URL, "application/x-www-form-urlencoded", "application/json", NULL,
	                         (const uint8_t *)body, (size_t)blen, &resp, &rlen, &status) != 0 ||
	    status < 200 || status >= 300) {
		free(resp);
		return -1;
	}
	char new_tok[1024] = "", new_rt[1024] = "";
	if (cf_json_get_str((const char *)resp, "access_token", new_tok, sizeof(new_tok)) != 0 || !new_tok[0]) {
		free(resp);
		return -1;
	}
	if (cf_json_get_str((const char *)resp, "refresh_token", new_rt, sizeof(new_rt)) == 0 && new_rt[0]) {
		snprintf(c->refresh_token, sizeof(c->refresh_token), "%s", new_rt);
	}
	long exp_in = 3600;
	const char *ep = strstr((const char *)resp, "\"expires_in\"");
	if (ep) {
		const char *col = strchr(ep, ':');
		if (col) {
			long v = strtol(col + 1, NULL, 10);
			if (v > 60) exp_in = v;
		}
	}
	free(resp);

	snprintf(c->token, sizeof(c->token), "%s", new_tok);
	time_t exp_t = time(NULL) + exp_in;
	struct tm gmt;
	gmtime_r(&exp_t, &gmt);
	strftime(c->expiration_time, sizeof(c->expiration_time), "%Y-%m-%dT%H:%M:%SZ", &gmt);
	c->refreshed = 1;

	/* Persist refreshed OAuth config atomically when writable (non-fatal if read-only). */
	if (c->source[0] == '/') {
		char tmp[PATH_MAX + 32];
		snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", c->source, (long)getpid());
		int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		if (fd >= 0) {
			char out_toml[3072];
			int n = snprintf(out_toml, sizeof(out_toml),
			                 "oauth_token = \"%s\"\nrefresh_token = \"%s\"\nexpiration_time = \"%s\"\n", c->token,
			                 c->refresh_token, c->expiration_time);
			if (c->account_id[0] && n > 0 && (size_t)n < sizeof(out_toml)) {
				n += snprintf(out_toml + n, sizeof(out_toml) - (size_t)n, "account_id = \"%s\"\n", c->account_id);
			}
			if (n > 0 && write(fd, out_toml, (size_t)n) == n) {
				close(fd);
				rename(tmp, c->source);
			} else {
				close(fd);
				unlink(tmp);
			}
		}
	}
	return 0;
}

static int cf_resolve_creds(cf_creds *out) {
	memset(out, 0, sizeof(*out));
	const char *env_tok = getenv("CLOUDFLARE_API_TOKEN");
	if (env_tok && env_tok[0]) {
		snprintf(out->token, sizeof(out->token), "%s", env_tok);
		snprintf(out->auth_type, sizeof(out->auth_type), "api_token");
		snprintf(out->source, sizeof(out->source), "env:CLOUDFLARE_API_TOKEN");
		const char *env_acct = getenv("CLOUDFLARE_ACCOUNT_ID");
		if (env_acct && env_acct[0]) snprintf(out->account_id, sizeof(out->account_id), "%s", env_acct);
		return 0;
	}

	char hw_user_path[PATH_MAX] = "";
	char wrangler_path[PATH_MAX] = "";
	const char *home = getenv("HOME");
	if (home && home[0]) {
		snprintf(hw_user_path, sizeof(hw_user_path), "%s/.config/holywisp/cloudflare.toml", home);
		snprintf(wrangler_path, sizeof(wrangler_path), "%s/.config/.wrangler/config/default.toml", home);
	}
	const char *paths[3] = {CF_EDGE_CONFIG, hw_user_path, wrangler_path};
	for (int i = 0; i < 3; i++) {
		if (!paths[i][0]) continue;
		if (parse_toml_creds(paths[i], out) == 0) {
			if (!out->account_id[0]) {
				const char *env_acct = getenv("CLOUDFLARE_ACCOUNT_ID");
				if (env_acct && env_acct[0]) snprintf(out->account_id, sizeof(out->account_id), "%s", env_acct);
			}
			if (strcmp(out->auth_type, "oauth") == 0 && out->refresh_token[0]) {
				time_t exp_t = 0;
				if (parse_iso_utc(out->expiration_time, &exp_t) != 0 || exp_t - time(NULL) <= CF_OAUTH_MARGIN_SEC) {
					cf_refresh_oauth(out);
				}
			}
			return 0;
		}
	}
	fprintf(stderr, "holywisp cf: no Cloudflare credentials found (checked env, %s, %s, %s)\n", CF_EDGE_CONFIG,
	        hw_user_path[0] ? hw_user_path : "~/.config/holywisp/cloudflare.toml",
	        wrangler_path[0] ? wrangler_path : "~/.config/.wrangler/config/default.toml");
	return -1;
}

static int cf_api(const char *method, const char *api_path, const char *bearer, const char *content_type,
                  const char *body, size_t body_len, uint8_t **out_body, size_t *out_len, long *out_status) {
	char url[1536];
	snprintf(url, sizeof(url), "%s%s", CF_API_BASE, api_path);
	return hw_hnpm_http_request(method, url, content_type, "application/json", bearer, (const uint8_t *)body, body_len,
	                            out_body, out_len, out_status);
}

static int cf_json_success(const char *resp, long status) {
	if (status < 200 || status >= 300) return 0;
	if (!resp) return 1;
	if (strstr(resp, "\"success\":false") != NULL || strstr(resp, "\"success\": false") != NULL) return 0;
	return 1;
}

static int cf_resolve_account(const cf_creds *c, const char *override_id, char *out_id, size_t cap) {
	if (override_id && override_id[0]) {
		snprintf(out_id, cap, "%s", override_id);
		return 0;
	}
	if (c->account_id[0]) {
		snprintf(out_id, cap, "%s", c->account_id);
		return 0;
	}
	uint8_t *resp = NULL;
	size_t rlen = 0;
	long st = 0;
	if (cf_api("GET", "/accounts?per_page=10", c->token, NULL, NULL, 0, &resp, &rlen, &st) != 0 ||
	    !cf_json_success((const char *)resp, st)) {
		fprintf(stderr, "holywisp cf: failed to resolve account_id (HTTP %ld)\n", st);
		free(resp);
		return -1;
	}
	const char *res = strstr((const char *)resp, "\"result\"");
	int ok = (res && cf_json_get_str(res, "id", out_id, cap) == 0 && out_id[0]);
	free(resp);
	return ok ? 0 : -1;
}

/* ---- Asset collector & Cloudflare Pages Direct Upload ---- */
typedef struct {
	char rel[512];
	char hash[33];
	const char *ctype;
	char *b64;
	size_t b64_len;
	int is_unique;
} cf_asset;

typedef struct {
	cf_asset *items;
	size_t count;
	size_t cap;
} cf_asset_list;

static const char *cf_guess_ctype(const char *rel) {
	const char *dot = strrchr(rel, '.');
	if (!dot || dot[1] == '\0') return "text/plain; charset=utf-8";
	switch ((unsigned char)dot[1] | 0x20u) {
	case 'c':
		if (strcasecmp(dot, ".css") == 0) return "text/css; charset=utf-8";
		break;
	case 'g':
		if (strcasecmp(dot, ".gz") == 0) return "application/gzip";
		break;
	case 'h':
		if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0) return "text/html; charset=utf-8";
		break;
	case 'j':
		if (strcasecmp(dot, ".json") == 0) return "application/json; charset=utf-8";
		if (strcasecmp(dot, ".js") == 0) return "application/javascript; charset=utf-8";
		if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) return "image/jpeg";
		break;
	case 'm':
		if (strcasecmp(dot, ".mjs") == 0) return "application/javascript; charset=utf-8";
		break;
	case 'p':
		if (strcasecmp(dot, ".png") == 0) return "image/png";
		break;
	case 's':
		if (strcasecmp(dot, ".svg") == 0) return "image/svg+xml";
		break;
	case 't':
		if (strcasecmp(dot, ".tgz") == 0) return "application/gzip";
		if (strcasecmp(dot, ".txt") == 0) return "text/plain; charset=utf-8";
		break;
	case 'w':
		if (strcasecmp(dot, ".webp") == 0) return "image/webp";
		if (strcasecmp(dot, ".wasm") == 0) return "application/wasm";
		if (strcasecmp(dot, ".webmanifest") == 0) return "application/manifest+json; charset=utf-8";
		break;
	case 'x':
		if (strcasecmp(dot, ".xml") == 0) return "application/xml; charset=utf-8";
		break;
	default:
		break;
	}
	return "application/octet-stream";
}

static int cf_is_pages_meta_name(const char *n) {
	return n && (strcmp(n, "_headers") == 0 || strcmp(n, "_redirects") == 0);
}

static void cf_walk_dir(const char *root, size_t root_len, const char *rel, size_t rel_len, cf_asset_list *list,
                        cf_hash_set *seen) {
	char dir_path[PATH_MAX];
	if (rel_len > 0) {
		if (root_len + 1 + rel_len >= sizeof(dir_path)) return;
		memcpy(dir_path, root, root_len);
		dir_path[root_len] = '/';
		memcpy(dir_path + root_len + 1, rel, rel_len + 1);
	} else {
		if (root_len >= sizeof(dir_path)) return;
		memcpy(dir_path, root, root_len + 1);
	}
	DIR *d = opendir(dir_path);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		const char *n = ent->d_name;
		if (n[0] == '.' && (n[1] == '\0' || (n[1] == '.' && n[2] == '\0'))) continue;
		// Cloudflare Pages compiles top-level _headers and _redirects from multipart form fields,
		// so exclude them from the asset manifest and hash upload.
		if (rel_len == 0 && cf_is_pages_meta_name(n)) continue;
		size_t nlen = strlen(n);
		char nrel[512];
		size_t nrel_len;
		if (rel_len > 0) {
			if (rel_len + 1 + nlen >= sizeof(nrel)) continue;
			memcpy(nrel, rel, rel_len);
			nrel[rel_len] = '/';
			memcpy(nrel + rel_len + 1, n, nlen + 1);
			nrel_len = rel_len + 1 + nlen;
		} else {
			if (nlen >= sizeof(nrel)) continue;
			memcpy(nrel, n, nlen + 1);
			nrel_len = nlen;
		}
		char full[PATH_MAX];
		if (root_len + 1 + nrel_len >= sizeof(full)) continue;
		memcpy(full, root, root_len);
		full[root_len] = '/';
		memcpy(full + root_len + 1, nrel, nrel_len + 1);

		int is_dir = 0, is_reg = 0;
		if (ent->d_type == DT_DIR) {
			is_dir = 1;
		} else if (ent->d_type == DT_REG) {
			is_reg = 1;
		} else if (ent->d_type == DT_UNKNOWN) {
			struct stat st;
			if (lstat(full, &st) != 0) continue;
			is_dir = S_ISDIR(st.st_mode);
			is_reg = S_ISREG(st.st_mode);
		}
		if (is_dir) {
			cf_walk_dir(root, root_len, nrel, nrel_len, list, seen);
		} else if (is_reg) {
			size_t raw_len = 0;
			uint8_t *raw = cf_read_file(full, CF_MAX_FILE_BYTES, &raw_len);
			if (!raw) continue;
			size_t b64_cap = HW_BASE64_LEN(raw_len);
			char *b64 = malloc(b64_cap);
			if (!b64) {
				free(raw);
				continue;
			}
			size_t b64_len = hw_base64_encode(raw, raw_len, b64, b64_cap);
			free(raw);
			const char *base = strrchr(nrel, '/');
			base = base ? base + 1 : nrel;
			const char *dot = strrchr(base, '.');
			const char *ext = (dot && dot != base) ? dot + 1 : "";
			size_t ext_len = strlen(ext);
			uint8_t *hbuf = malloc(b64_len + ext_len + 1);
			if (!hbuf) {
				free(b64);
				continue;
			}
			memcpy(hbuf, b64, b64_len);
			if (ext_len > 0) memcpy(hbuf + b64_len, ext, ext_len);
			char hash[33];
			hw_blake3_hex32(hbuf, b64_len + ext_len, hash);
			free(hbuf);

			if (list->count == list->cap) {
				size_t ncap = list->cap ? list->cap * 2 : 128;
				cf_asset *ni = realloc(list->items, ncap * sizeof(cf_asset));
				if (!ni) {
					free(b64);
					continue;
				}
				list->items = ni;
				list->cap = ncap;
			}
			int ins = cf_hset_insert(seen, hash);
			int dup = (ins == 0);
			cf_asset *a = &list->items[list->count++];
			memcpy(a->rel, nrel, nrel_len + 1);
			memcpy(a->hash, hash, 33);
			a->ctype = cf_guess_ctype(nrel);
			if (dup) {
				free(b64);
				a->b64 = NULL;
				a->b64_len = 0;
				a->is_unique = 0;
			} else {
				a->b64 = b64;
				a->b64_len = b64_len;
				a->is_unique = 1;
			}
		}
	}
	closedir(d);
}

static int cf_asset_rel_cmp(const void *a, const void *b) {
	return strcmp(((const cf_asset *)a)->rel, ((const cf_asset *)b)->rel);
}

/* ---- Deploy state: last deployed manifest per project, and the notify debounce stamp ---- */
#define CF_NOTIFY_DEBOUNCE_SEC 600

static int cf_state_path(const char *project, const char *suffix, char *out, size_t cap) {
	const char *dir = getenv("HW_PAGES_STATE_DIR");
	char buf[PATH_MAX];
	if (!dir || !dir[0]) {
		const char *home = getenv("HOME");
		if (!home || !home[0]) return -1;
		snprintf(buf, sizeof(buf), "%s/.cache/holywisp/pages", home);
		dir = buf;
	}
	char cmd[PATH_MAX];
	snprintf(cmd, sizeof(cmd), "%s", dir);
	for (char *q = cmd + 1; *q; q++) {
		if (*q != '/') continue;
		*q = '\0';
		(void)mkdir(cmd, 0755);
		*q = '/';
	}
	(void)mkdir(cmd, 0755);
	int n = snprintf(out, cap, "%s/%s.%s", dir, project, suffix);
	return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

typedef struct {
	const char *name;
	uint8_t *data;
	size_t len;
	char hash[33];
} cf_meta_file;

static void cf_meta_load(const char *dir, cf_meta_file meta[2]) {
	static const char *const names[2] = {"_headers", "_redirects"};
	for (size_t i = 0; i < 2; i++) {
		meta[i].name = names[i];
		meta[i].data = NULL;
		meta[i].len = 0;
		meta[i].hash[0] = '\0';
		char mp[PATH_MAX];
		int n = snprintf(mp, sizeof(mp), "%s/%s", dir, names[i]);
		if (n <= 0 || (size_t)n >= sizeof(mp)) continue;
		size_t mlen = 0;
		uint8_t *data = cf_read_file(mp, CF_MAX_FILE_BYTES, &mlen);
		if (!data) continue;
		meta[i].data = data;
		meta[i].len = mlen;
		hw_blake3_hex32(data, mlen, meta[i].hash);
	}
}

static void cf_meta_free(cf_meta_file meta[2]) {
	for (size_t i = 0; i < 2; i++) {
		free(meta[i].data);
		meta[i].data = NULL;
		meta[i].len = 0;
	}
}

/* Manifest line format: "<rel>\t<hash>\n", sorted by rel (the list is sorted before this is called). */
static void cf_manifest_text(const cf_asset_list *list, const cf_meta_file meta[2], cf_sb *out) {
	for (size_t i = 0; i < list->count; i++) {
		cf_sb_puts(out, list->items[i].rel);
		cf_sb_puts(out, "\t");
		cf_sb_puts(out, list->items[i].hash);
		cf_sb_puts(out, "\n");
	}
	for (size_t i = 0; i < 2; i++) {
		if (!meta[i].data) continue;
		cf_sb_puts(out, meta[i].name);
		cf_sb_puts(out, "\t");
		cf_sb_puts(out, meta[i].hash);
		cf_sb_puts(out, "\n");
	}
}

typedef struct {
	const char *rel;
	size_t rel_len;
	const char *hash;
} cf_prev_entry;

static int cf_prev_entry_cmp(const void *a, const void *b) {
	const cf_prev_entry *pa = (const cf_prev_entry *)a;
	const cf_prev_entry *pb = (const cf_prev_entry *)b;
	size_t min_len = pa->rel_len < pb->rel_len ? pa->rel_len : pb->rel_len;
	int c = min_len ? memcmp(pa->rel, pb->rel, min_len) : 0;
	if (c != 0) return c;
	return (pa->rel_len < pb->rel_len) ? -1 : (pa->rel_len > pb->rel_len ? 1 : 0);
}

static void cf_manifest_lookup_sorted(const cf_prev_entry *prev, size_t nprev, const char *rel, const char *hash,
                                      size_t *matched, size_t *added, size_t *changed) {
	cf_prev_entry key = {rel, strlen(rel), NULL};
	const cf_prev_entry *hit = nprev ? bsearch(&key, prev, nprev, sizeof(*prev), cf_prev_entry_cmp) : NULL;
	if (!hit) {
		(*added)++;
		return;
	}
	(*matched)++;
	if (memcmp(hit->hash, hash, 32) != 0) (*changed)++;
}

/* Diff the list (plus _headers/_redirects hashes) against the previous deployment's manifest.
 * Returns 0 and fills the counts, or -1 when there is no previous manifest (a first deploy: everything is added). */
static int cf_manifest_diff(const char *project, const cf_asset_list *list, const cf_meta_file meta[2], size_t *changed,
                            size_t *added, size_t *removed) {
	*changed = 0;
	*added = list->count;
	for (size_t i = 0; i < 2; i++) {
		if (meta[i].data) (*added)++;
	}
	*removed = 0;
	char sp[PATH_MAX];
	if (cf_state_path(project, "manifest", sp, sizeof(sp)) != 0) return -1;
	size_t plen = 0;
	uint8_t *prev = cf_read_file(sp, 64u * 1024u * 1024u, &plen);
	if (!prev) return -1;

	size_t nprev = 0, cap = 0;
	cf_prev_entry *entries = NULL;
	const char *p = (const char *)prev;
	const char *end = p + plen;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *lend = nl ? nl : end;
		const char *tab = memchr(p, '\t', (size_t)(lend - p));
		if (tab && (size_t)(lend - (tab + 1)) >= 32) {
			if (nprev == cap) {
				size_t ncap = cap ? cap * 2 : 128;
				cf_prev_entry *ne = realloc(entries, ncap * sizeof(*ne));
				if (!ne) break;
				entries = ne;
				cap = ncap;
			}
			entries[nprev].rel = p;
			entries[nprev].rel_len = (size_t)(tab - p);
			entries[nprev].hash = tab + 1;
			nprev++;
		}
		p = nl ? nl + 1 : end;
	}
	if (nprev > 1) qsort(entries, nprev, sizeof(*entries), cf_prev_entry_cmp);

	size_t matched = 0;
	*added = 0;
	for (size_t i = 0; i < list->count; i++) {
		cf_manifest_lookup_sorted(entries, nprev, list->items[i].rel, list->items[i].hash, &matched, added, changed);
	}
	for (size_t i = 0; i < 2; i++) {
		if (!meta[i].data) continue;
		cf_manifest_lookup_sorted(entries, nprev, meta[i].name, meta[i].hash, &matched, added, changed);
	}
	*removed = nprev > matched ? nprev - matched : 0;
	free(entries);
	free(prev);
	return 0;
}

static void cf_manifest_save(const char *project, const cf_asset_list *list, const cf_meta_file meta[2]) {
	char sp[PATH_MAX];
	if (cf_state_path(project, "manifest", sp, sizeof(sp)) != 0) return;
	cf_sb t;
	cf_sb_init(&t);
	cf_manifest_text(list, meta, &t);
	FILE *f = fopen(sp, "wb");
	if (f) {
		fwrite(t.data, 1, t.len, f);
		fclose(f);
	}
	cf_sb_free(&t);
}

/* Fire the event at most once per deploy id, and at most once per debounce window per project. Returns 1 if sent. */
static int cf_notify_once(const char *project, const char *dep_id, const char *event, const char *detail) {
	char sp[PATH_MAX];
	if (cf_state_path(project, "notified", sp, sizeof(sp)) != 0) return 0;
	time_t now = time(NULL);
	FILE *f = fopen(sp, "rb");
	if (f) {
		char last_id[128] = "";
		long long last_t = 0;
		if (fscanf(f, "%lld %127s", &last_t, last_id) >= 1) {
			if (dep_id[0] && strcmp(last_id, dep_id) == 0) {
				fclose(f);
				return 0;
			}
			if (last_t > 0 && (long long)now - last_t < CF_NOTIFY_DEBOUNCE_SEC && (long long)now >= last_t) {
				fclose(f);
				return 0;
			}
		}
		fclose(f);
	}
	f = fopen(sp, "wb");
	if (f) {
		fprintf(f, "%lld %s\n", (long long)now, dep_id[0] ? dep_id : "-");
		fclose(f);
	}
	hw_hnpm_notify_lil_xan(event, detail);
	return 1;
}

static void cf_assets_free(cf_asset_list *list) {
	for (size_t i = 0; i < list->count; i++) free(list->items[i].b64);
	free(list->items);
	list->items = NULL;
	list->count = 0;
	list->cap = 0;
}

static int cf_flush_batch(const char *jwt, cf_sb *batch, size_t count, size_t *uploaded) {
	if (count == 0) return 0;
	cf_sb_append_n(batch, "]", 1);
	uint8_t *resp = NULL;
	size_t rlen = 0;
	long st = 0;
	int rc = cf_api("POST", "/pages/assets/upload", jwt, "application/json", batch->data, batch->len, &resp, &rlen,
	                &st);
	int ok = (rc == 0 && cf_json_success((const char *)resp, st));
	if (!ok) {
		fprintf(stderr, "holywisp cf pages: assets/upload failed (HTTP %ld): %.200s\n", st, resp ? (char *)resp : "");
	} else {
		*uploaded += count;
	}
	free(resp);
	return ok ? 0 : -1;
}

int hw_hnpm_cf_pages_deploy(const char *dir, const char *project, const char *domain, const char *account_id,
                            const char *branch, int dry_run) {
	if (!dir || !project) return -1;
	const char *br = (branch && branch[0]) ? branch : "main";

	cf_asset_list list = {NULL, 0, 0};
	cf_hash_set seen_hashes = {NULL, NULL, 0, 0};
	cf_walk_dir(dir, strlen(dir), "", 0, &list, &seen_hashes);
	cf_hset_free(&seen_hashes);
	if (list.count == 0) {
		fprintf(stderr, "holywisp cf pages: no files found in %s\n", dir);
		cf_assets_free(&list);
		return 1;
	}
	cf_meta_file meta[2];
	cf_meta_load(dir, meta);

	qsort(list.items, list.count, sizeof(cf_asset), cf_asset_rel_cmp);
	size_t d_changed = 0, d_added = 0, d_removed = 0;
	int have_prev = (cf_manifest_diff(project, &list, meta, &d_changed, &d_added, &d_removed) == 0);
	size_t unique_count = 0;
	cf_sb manifest, hashes_json;
	cf_sb_init(&manifest);
	cf_sb_init(&hashes_json);
	cf_sb_puts(&manifest, "{");
	cf_sb_puts(&hashes_json, "{\"hashes\":[");
	for (size_t i = 0; i < list.count; i++) {
		if (i > 0) cf_sb_puts(&manifest, ",");
		cf_sb_puts(&manifest, "\"/");
		cf_sb_json_esc(&manifest, list.items[i].rel);
		cf_sb_puts(&manifest, "\":\"");
		cf_sb_puts(&manifest, list.items[i].hash);
		cf_sb_puts(&manifest, "\"");
		if (list.items[i].is_unique) {
			if (unique_count > 0) cf_sb_puts(&hashes_json, ",");
			cf_sb_puts(&hashes_json, "\"");
			cf_sb_puts(&hashes_json, list.items[i].hash);
			cf_sb_puts(&hashes_json, "\"");
			unique_count++;
		}
	}
	cf_sb_puts(&manifest, "}");
	cf_sb_puts(&hashes_json, "]}");

	if (dry_run) {
		printf(
		    "{\"ok\":true,\"dryRun\":true,\"projectName\":\"%s\",\"fileCount\":%zu,\"uniqueAssets\":%zu,\"liveAt\":\"https://%s/\"}\n",
		    project, list.count, unique_count, (domain && domain[0]) ? domain : project);
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 0;
	}

	/* A no-op deploy: every path and hash equals the last deployed manifest. Upload nothing, create nothing, notify
	 * nothing. HW_PAGES_FORCE=1 deploys anyway. */
	const char *force = getenv("HW_PAGES_FORCE");
	if (have_prev && d_changed == 0 && d_added == 0 && d_removed == 0 && !(force && force[0] == '1')) {
		printf("{\n"
		       "  \"ok\": true,\n"
		       "  \"dryRun\": false,\n"
		       "  \"engine\": \"c11\",\n"
		       "  \"projectName\": \"%s\",\n"
		       "  \"fileCount\": %zu,\n"
		       "  \"uploadedAssets\": 0,\n"
		       "  \"changedFiles\": 0,\n"
		       "  \"addedFiles\": 0,\n"
		       "  \"removedFiles\": 0,\n"
		       "  \"uploadMode\": \"content-addressed-delta\",\n"
		       "  \"skipped\": true,\n"
		       "  \"deploymentId\": null,\n"
		       "  \"notified\": false\n"
		       "}\n",
		       project, list.count);
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 0;
	}

	cf_creds creds;
	if (cf_resolve_creds(&creds) != 0) {
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 1;
	}
	char acct[128] = "";
	if (cf_resolve_account(&creds, account_id, acct, sizeof(acct)) != 0) {
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 1;
	}

	/* 1. Ensure Pages project exists. */
	char path[512], body[512];
	snprintf(path, sizeof(path), "/accounts/%s/pages/projects", acct);
	snprintf(body, sizeof(body), "{\"name\":\"%s\",\"production_branch\":\"%s\"}", project, br);
	uint8_t *resp = NULL;
	size_t rlen = 0;
	long st = 0;
	cf_api("POST", path, creds.token, "application/json", body, strlen(body), &resp, &rlen, &st);
	int proj_ok = (cf_json_success((const char *)resp, st) || st == 409 ||
	               (resp && strstr((const char *)resp, "8000002") != NULL));
	if (!proj_ok) {
		fprintf(stderr, "holywisp cf pages: create project failed (HTTP %ld): %.200s\n", st, resp ? (char *)resp : "");
		free(resp);
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 1;
	}
	free(resp);

	/* 2. Fetch upload JWT. */
	snprintf(path, sizeof(path), "/accounts/%s/pages/projects/%s/upload-token", acct, project);
	resp = NULL;
	rlen = 0;
	st = 0;
	if (cf_api("GET", path, creds.token, NULL, NULL, 0, &resp, &rlen, &st) != 0 ||
	    !cf_json_success((const char *)resp, st)) {
		fprintf(stderr, "holywisp cf pages: upload-token failed (HTTP %ld)\n", st);
		free(resp);
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 1;
	}
	char jwt[2048] = "";
	if (cf_json_get_str((const char *)resp, "jwt", jwt, sizeof(jwt)) != 0 || !jwt[0]) {
		fprintf(stderr, "holywisp cf pages: missing jwt in upload-token response\n");
		free(resp);
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 1;
	}
	free(resp);

	/* 3. Check missing hashes. */
	resp = NULL;
	rlen = 0;
	st = 0;
	if (cf_api("POST", "/pages/assets/check-missing", jwt, "application/json", hashes_json.data, hashes_json.len, &resp,
	           &rlen, &st) != 0 ||
	    !cf_json_success((const char *)resp, st)) {
		fprintf(stderr, "holywisp cf pages: check-missing failed (HTTP %ld)\n", st);
		free(resp);
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 1;
	}

	/* 4. Upload missing assets in <= 18 MiB base64 JSON batches. */
	cf_hash_set missing_set = {NULL, NULL, 0, 0};
	int use_missing_set = 0;
	if (resp) {
		const char *mres = cf_jfind((const char *)resp, "result");
		if (mres && *mres == '[') {
			use_missing_set = 1;
			const char *mcur = NULL, *melem = NULL;
			while (cf_jiter(mres, &mcur, &melem)) {
				if (*melem == '"' && strlen(melem + 1) >= 32) {
					char mh[33];
					memcpy(mh, melem + 1, 32);
					mh[32] = '\0';
					(void)cf_hset_insert(&missing_set, mh);
				}
			}
		}
	}
	cf_sb batch;
	cf_sb_init(&batch);
	size_t batch_count = 0, uploaded = 0;
	int up_err = 0;
	for (size_t i = 0; i < list.count; i++) {
		cf_asset *a = &list.items[i];
		if (!a->is_unique) continue;
		if (use_missing_set) {
			if (!cf_hset_contains(&missing_set, a->hash)) continue;
		} else if (!resp || strstr((const char *)resp, a->hash) == NULL) {
			continue;
		}
		size_t entry_est = a->b64_len + 256;
		if (batch_count > 0 && batch.len + entry_est > CF_MAX_BATCH_BYTES) {
			if (cf_flush_batch(jwt, &batch, batch_count, &uploaded) != 0) {
				up_err = 1;
				break;
			}
			cf_sb_free(&batch);
			cf_sb_init(&batch);
			batch_count = 0;
		}
		if (batch_count == 0)
			cf_sb_puts(&batch, "[");
		else
			cf_sb_puts(&batch, ",");
		cf_sb_puts(&batch, "{\"key\":\"");
		cf_sb_puts(&batch, a->hash);
		cf_sb_puts(&batch, "\",\"value\":\"");
		cf_sb_append_n(&batch, a->b64, a->b64_len);
		cf_sb_puts(&batch, "\",\"metadata\":{\"contentType\":\"");
		cf_sb_puts(&batch, a->ctype);
		cf_sb_puts(&batch, "\"},\"base64\":true}");
		batch_count++;
	}
	free(resp);
	cf_hset_free(&missing_set);
	if (!up_err && batch_count > 0 && cf_flush_batch(jwt, &batch, batch_count, &uploaded) != 0) up_err = 1;
	cf_sb_free(&batch);
	if (up_err) {
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 1;
	}

	/* 5. Upsert hashes. */
	resp = NULL;
	rlen = 0;
	st = 0;
	if (cf_api("POST", "/pages/assets/upsert-hashes", jwt, "application/json", hashes_json.data, hashes_json.len, &resp,
	           &rlen, &st) != 0 ||
	    !cf_json_success((const char *)resp, st)) {
		fprintf(stderr, "holywisp cf pages: upsert-hashes failed (HTTP %ld)\n", st);
		free(resp);
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 1;
	}
	free(resp);
	cf_sb_free(&hashes_json);

	/* 6. Create deployment via multipart/form-data. */
	static const char *BNDRY = "----hwpagesboundary7f3a9c2e";
	cf_sb form;
	cf_sb_init(&form);
	cf_sb_puts(&form, "--");
	cf_sb_puts(&form, BNDRY);
	cf_sb_puts(&form, "\r\nContent-Disposition: form-data; name=\"manifest\"\r\n\r\n");
	cf_sb_append_n(&form, manifest.data, manifest.len);
	cf_sb_puts(&form, "\r\n--");
	cf_sb_puts(&form, BNDRY);
	cf_sb_puts(&form, "\r\nContent-Disposition: form-data; name=\"branch\"\r\n\r\n");
	cf_sb_puts(&form, br);
	for (size_t i = 0; i < 2; i++) {
		if (!meta[i].data) continue;
		cf_sb_puts(&form, "\r\n--");
		cf_sb_puts(&form, BNDRY);
		cf_sb_puts(&form, "\r\nContent-Disposition: form-data; name=\"");
		cf_sb_puts(&form, meta[i].name);
		cf_sb_puts(&form, "\"; filename=\"");
		cf_sb_puts(&form, meta[i].name);
		cf_sb_puts(&form, "\"\r\nContent-Type: text/plain\r\n\r\n");
		cf_sb_append_n(&form, (const char *)meta[i].data, meta[i].len);
	}
	cf_sb_puts(&form, "\r\n--");
	cf_sb_puts(&form, BNDRY);
	cf_sb_puts(&form, "--\r\n");
	cf_sb_free(&manifest);

	char ctype[128];
	snprintf(ctype, sizeof(ctype), "multipart/form-data; boundary=%s", BNDRY);
	snprintf(path, sizeof(path), "/accounts/%s/pages/projects/%s/deployments", acct, project);
	resp = NULL;
	rlen = 0;
	st = 0;
	int dep_rc = cf_api("POST", path, creds.token, ctype, form.data, form.len, &resp, &rlen, &st);
	cf_sb_free(&form);
	if (dep_rc != 0 || !cf_json_success((const char *)resp, st)) {
		fprintf(stderr, "holywisp cf pages: deployment failed (HTTP %ld): %.300s\n", st, resp ? (char *)resp : "");
		free(resp);
		cf_meta_free(meta);
		cf_assets_free(&list);
		return 1;
	}
	char dep_id[128] = "", dep_url[512] = "";
	const char *res_obj = strstr((const char *)resp, "\"result\"");
	if (res_obj) {
		cf_json_get_str(res_obj, "id", dep_id, sizeof(dep_id));
		cf_json_get_str(res_obj, "url", dep_url, sizeof(dep_url));
	}
	char dep_status[64] = "";
	if (res_obj) {
		const char *stage = strstr(res_obj, "\"latest_stage\"");
		if (stage) cf_json_get_str(stage, "status", dep_status, sizeof(dep_status));
	}
	if (!dep_status[0]) snprintf(dep_status, sizeof(dep_status), "created");
	free(resp);

	/* 7. Attach optional custom domain. */
	if (domain && domain[0]) {
		snprintf(path, sizeof(path), "/accounts/%s/pages/projects/%s/domains", acct, project);
		snprintf(body, sizeof(body), "{\"name\":\"%s\"}", domain);
		resp = NULL;
		rlen = 0;
		st = 0;
		cf_api("POST", path, creds.token, "application/json", body, strlen(body), &resp, &rlen, &st);
		free(resp);
	}

	printf("{\n"
	       "  \"ok\": true,\n"
	       "  \"dryRun\": false,\n"
	       "  \"engine\": \"c11\",\n"
	       "  \"projectName\": \"%s\",\n"
	       "  \"accountId\": \"%s\",\n"
	       "  \"fileCount\": %zu,\n"
	       "  \"uploadedAssets\": %zu,\n"
	       "  \"changedFiles\": %zu,\n"
	       "  \"addedFiles\": %zu,\n"
	       "  \"removedFiles\": %zu,\n"
	       "  \"deploymentStatus\": \"%s\",\n"
	       "  \"uploadMode\": \"content-addressed-delta\",\n"
	       "  \"deploymentId\": \"%s\",\n"
	       "  \"deploymentUrl\": \"%s\",\n"
	       "  \"liveAt\": \"%s\"\n"
	       "}\n",
	       project, acct, list.count, uploaded, d_changed, d_added, d_removed, dep_status, dep_id, dep_url,
	       (domain && domain[0]) ? domain : (dep_url[0] ? dep_url : project));
	cf_manifest_save(project, &list, meta);
	char ev[448];
	snprintf(ev, sizeof(ev),
	         "project=%s status=%s files=%zu changed_files=%zu added=%zu removed=%zu uploaded_delta=%zu "
	         "mode=content-addressed-delta id=%s",
	         project, dep_status, list.count, d_changed, d_added, d_removed, uploaded, dep_id);
	if (d_changed + d_added + d_removed > 0) (void)cf_notify_once(project, dep_id, "cf-pages", ev);
	cf_meta_free(meta);
	cf_assets_free(&list);
	return 0;
}

/* ---- Cloudflare DNS, tunnel cutover, and credential sync ---- */
static int cf_fetch_zones(const cf_creds *creds, uint8_t **out_resp, long *out_st, char *err, size_t err_cap) {
	size_t rlen = 0;
	long st = 0;
	uint8_t *resp = NULL;
	int rc = cf_api("GET", "/zones?per_page=50", creds->token, NULL, NULL, 0, &resp, &rlen, &st);
	if (out_st) *out_st = st;
	if (rc != 0 || !cf_json_success((const char *)resp, st)) {
		if (err && err_cap > 0) cf_json_error((const char *)resp, err, err_cap);
		free(resp);
		return -1;
	}
	*out_resp = resp;
	return 0;
}

static int cf_find_zone_for_host(const cf_creds *creds, const char *hostname, char *out_id, size_t id_cap,
                                 char *out_name, size_t name_cap, char *err, size_t err_cap) {
	char host[512];
	cf_normalize_host(hostname, host, sizeof(host));
	uint8_t *resp = NULL;
	long st = 0;
	if (cf_fetch_zones(creds, &resp, &st, err, err_cap) != 0) return -1;
	const char *res = cf_jfind((const char *)resp, "result");
	const char *cur = NULL, *elem = NULL;
	size_t best_len = 0;
	char best_id[128] = "", best_name[256] = "";
	while (res && cf_jiter(res, &cur, &elem)) {
		char zid[128] = "", zraw[256] = "", znorm[256] = "";
		if (cf_jstr(elem, "id", zid, sizeof(zid)) != 0 || cf_jstr(elem, "name", zraw, sizeof(zraw)) != 0) continue;
		cf_normalize_host(zraw, znorm, sizeof(znorm));
		size_t zl = strlen(znorm);
		int match = 0;
		if (strcmp(host, znorm) == 0) {
			match = 1;
		} else if (strlen(host) > zl + 1 && cf_ends_with_ci(host, znorm) && host[strlen(host) - zl - 1] == '.') {
			match = 1;
		}
		if (match && zl > best_len) {
			best_len = zl;
			snprintf(best_id, sizeof(best_id), "%s", zid);
			snprintf(best_name, sizeof(best_name), "%s", zraw);
		}
	}
	free(resp);
	if (!best_id[0]) {
		if (err && err_cap > 0) snprintf(err, err_cap, "No Cloudflare zone found matching hostname '%s'", hostname);
		return -1;
	}
	snprintf(out_id, id_cap, "%s", best_id);
	if (out_name && name_cap > 0) snprintf(out_name, name_cap, "%s", best_name);
	return 0;
}

static int cf_fetch_dns_records(const cf_creds *creds, const char *zone_id, const char *type, const char *name,
                                uint8_t **out_resp, long *out_st, char *err, size_t err_cap) {
	char path[1024];
	int n = snprintf(path, sizeof(path), "/zones/%s/dns_records?per_page=100", zone_id);
	if (n <= 0 || (size_t)n >= sizeof(path)) return -1;
	if (type && type[0]) {
		char enc[128];
		if (url_encode_form(type, enc, sizeof(enc)) != 0) return -1;
		n += snprintf(path + n, sizeof(path) - (size_t)n, "&type=%s", enc);
	}
	if (name && name[0] && (size_t)n < sizeof(path)) {
		char enc[512];
		if (url_encode_form(name, enc, sizeof(enc)) != 0) return -1;
		n += snprintf(path + n, sizeof(path) - (size_t)n, "&name=%s", enc);
	}
	size_t rlen = 0;
	long st = 0;
	uint8_t *resp = NULL;
	int rc = cf_api("GET", path, creds->token, NULL, NULL, 0, &resp, &rlen, &st);
	if (out_st) *out_st = st;
	if (rc != 0 || !cf_json_success((const char *)resp, st)) {
		if (err && err_cap > 0) cf_json_error((const char *)resp, err, err_cap);
		free(resp);
		return -1;
	}
	*out_resp = resp;
	return 0;
}

static int cf_dns_zones_cmd(const cf_creds *creds) {
	uint8_t *resp = NULL;
	long st = 0;
	char err[256] = "";
	if (cf_fetch_zones(creds, &resp, &st, err, sizeof(err)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		char num[32];
		snprintf(num, sizeof(num), "%ld", st);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"status\":");
		cf_sb_puts(&out, num);
		cf_sb_puts(&out, ",\"error\":");
		cf_sb_json_str(&out, err);
		cf_sb_puts(&out, ",\"zones\":[]}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		return 1;
	}
	const char *res = cf_jfind((const char *)resp, "result");
	cf_sb out;
	cf_sb_init(&out);
	cf_sb_puts(&out, "{\"ok\":true,\"engine\":\"c11\",\"zones\":");
	cf_sb_json_raw(&out, res, "[]");
	cf_sb_puts(&out, "}\n");
	fputs(out.data, stdout);
	cf_sb_free(&out);
	free(resp);
	return 0;
}

static int cf_dns_list_cmd(const cf_creds *creds, const char *zone_in, const char *name, const char *type) {
	if ((!zone_in || !zone_in[0]) && (!name || !name[0])) {
		return cf_dns_zones_cmd(creds);
	}
	char zone_id[128] = "";
	char err[256] = "";
	if (zone_in && zone_in[0]) {
		snprintf(zone_id, sizeof(zone_id), "%s", zone_in);
	} else if (cf_find_zone_for_host(creds, name, zone_id, sizeof(zone_id), NULL, 0, err, sizeof(err)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"error\":");
		cf_sb_json_str(&out, err);
		cf_sb_puts(&out, ",\"records\":[]}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		return 1;
	}
	uint8_t *resp = NULL;
	long st = 0;
	if (cf_fetch_dns_records(creds, zone_id, type, name, &resp, &st, err, sizeof(err)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		char num[32];
		snprintf(num, sizeof(num), "%ld", st);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"status\":");
		cf_sb_puts(&out, num);
		cf_sb_puts(&out, ",\"error\":");
		cf_sb_json_str(&out, err);
		cf_sb_puts(&out, ",\"records\":[]}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		return 1;
	}
	const char *res = cf_jfind((const char *)resp, "result");
	cf_sb out;
	cf_sb_init(&out);
	cf_sb_puts(&out, "{\"ok\":true,\"engine\":\"c11\",\"records\":");
	cf_sb_json_raw(&out, res, "[]");
	cf_sb_puts(&out, "}\n");
	fputs(out.data, stdout);
	cf_sb_free(&out);
	free(resp);
	return 0;
}

static int cf_dns_tunnels_cmd(const cf_creds *creds) {
	uint8_t *zresp = NULL;
	long st = 0;
	char err[256] = "";
	if (cf_fetch_zones(creds, &zresp, &st, err, sizeof(err)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"error\":");
		cf_sb_json_str(&out, err);
		cf_sb_puts(&out, ",\"records\":[]}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		return 1;
	}
	cf_sb out;
	cf_sb_init(&out);
	cf_sb_puts(&out, "{\"ok\":true,\"engine\":\"c11\",\"records\":[");
	size_t count = 0;
	const char *zres = cf_jfind((const char *)zresp, "result");
	const char *zcur = NULL, *zelem = NULL;
	while (zres && cf_jiter(zres, &zcur, &zelem)) {
		char zid[128] = "", zname[256] = "";
		if (cf_jstr(zelem, "id", zid, sizeof(zid)) != 0) continue;
		cf_jstr(zelem, "name", zname, sizeof(zname));
		uint8_t *rresp = NULL;
		long rst = 0;
		if (cf_fetch_dns_records(creds, zid, "CNAME", NULL, &rresp, &rst, NULL, 0) != 0) continue;
		const char *rres = cf_jfind((const char *)rresp, "result");
		const char *rcur = NULL, *relem = NULL;
		while (rres && cf_jiter(rres, &rcur, &relem)) {
			char content[512] = "";
			if (cf_jstr(relem, "content", content, sizeof(content)) != 0) continue;
			if (!cf_ends_with_ci(content, ".cfargotunnel.com")) continue;
			char rid[128] = "", rname[512] = "", rtype[32] = "";
			cf_jstr(relem, "id", rid, sizeof(rid));
			cf_jstr(relem, "name", rname, sizeof(rname));
			cf_jstr(relem, "type", rtype, sizeof(rtype));
			int proxied = cf_jbool(relem, "proxied", 0);
			if (count++ > 0) cf_sb_puts(&out, ",");
			cf_sb_puts(&out, "{\"zoneId\":");
			cf_sb_json_str(&out, zid);
			cf_sb_puts(&out, ",\"zoneName\":");
			cf_sb_json_str(&out, zname);
			cf_sb_puts(&out, ",\"id\":");
			cf_sb_json_str(&out, rid);
			cf_sb_puts(&out, ",\"name\":");
			cf_sb_json_str(&out, rname);
			cf_sb_puts(&out, ",\"type\":");
			cf_sb_json_str(&out, rtype);
			cf_sb_puts(&out, ",\"content\":");
			cf_sb_json_str(&out, content);
			cf_sb_puts(&out, proxied ? ",\"proxied\":true}" : ",\"proxied\":false}");
		}
		free(rresp);
	}
	free(zresp);
	cf_sb_puts(&out, "]}\n");
	fputs(out.data, stdout);
	cf_sb_free(&out);
	return 0;
}

static int cf_upsert_dns_record(const cf_creds *creds, const char *zone_id, const char *type_in, const char *name_in,
                                const char *content, int proxied, long ttl, char *out_action, size_t act_cap,
                                uint8_t **out_resp, long *out_st, char *err, size_t err_cap) {
	char type[32] = "";
	size_t ti = 0;
	const char *ts = (type_in && type_in[0]) ? type_in : "A";
	while (ts[ti] && ti + 1 < sizeof(type)) {
		type[ti] = (char)toupper((unsigned char)ts[ti]);
		ti++;
	}
	type[ti] = '\0';

	char name[512];
	cf_normalize_host(name_in, name, sizeof(name));

	uint8_t *existing = NULL;
	long est = 0;
	if (cf_fetch_dns_records(creds, zone_id, type, name, &existing, &est, err, err_cap) != 0) {
		if (out_st) *out_st = est;
		return -1;
	}
	char match_id[128] = "";
	const char *res = cf_jfind((const char *)existing, "result");
	const char *cur = NULL, *elem = NULL;
	while (res && cf_jiter(res, &cur, &elem)) {
		char rn[512] = "", rt[32] = "";
		cf_jstr(elem, "name", rn, sizeof(rn));
		cf_jstr(elem, "type", rt, sizeof(rt));
		if (strcasecmp(rn, name) == 0 && strcmp(rt, type) == 0) {
			cf_jstr(elem, "id", match_id, sizeof(match_id));
			break;
		}
	}
	free(existing);

	cf_sb body;
	cf_sb_init(&body);
	char ttl_buf[32];
	snprintf(ttl_buf, sizeof(ttl_buf), "%ld", ttl > 0 ? ttl : 1L);
	cf_sb_puts(&body, "{\"type\":");
	cf_sb_json_str(&body, type);
	cf_sb_puts(&body, ",\"name\":");
	cf_sb_json_str(&body, name);
	cf_sb_puts(&body, ",\"content\":");
	cf_sb_json_str(&body, content);
	cf_sb_puts(&body, proxied ? ",\"proxied\":true,\"ttl\":" : ",\"proxied\":false,\"ttl\":");
	cf_sb_puts(&body, ttl_buf);
	cf_sb_puts(&body, "}");

	char path[512];
	const char *method;
	if (match_id[0]) {
		method = "PATCH";
		snprintf(path, sizeof(path), "/zones/%s/dns_records/%s", zone_id, match_id);
		if (out_action && act_cap > 0) snprintf(out_action, act_cap, "updated");
	} else {
		method = "POST";
		snprintf(path, sizeof(path), "/zones/%s/dns_records", zone_id);
		if (out_action && act_cap > 0) snprintf(out_action, act_cap, "created");
	}

	uint8_t *resp = NULL;
	size_t rlen = 0;
	long st = 0;
	int rc = cf_api(method, path, creds->token, "application/json", body.data, body.len, &resp, &rlen, &st);
	cf_sb_free(&body);
	if (out_st) *out_st = st;
	if (rc != 0 || !cf_json_success((const char *)resp, st)) {
		if (err && err_cap > 0) cf_json_error((const char *)resp, err, err_cap);
		free(resp);
		return -1;
	}
	*out_resp = resp;
	return 0;
}

static int cf_dns_upsert_cmd(const cf_creds *creds, const char *zone_in, const char *type, const char *name,
                             const char *content, int proxied, long ttl) {
	char zone_id[128] = "";
	char err[256] = "";
	if (zone_in && zone_in[0]) {
		snprintf(zone_id, sizeof(zone_id), "%s", zone_in);
	} else if (cf_find_zone_for_host(creds, name, zone_id, sizeof(zone_id), NULL, 0, err, sizeof(err)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"error\":");
		cf_sb_json_str(&out, err);
		cf_sb_puts(&out, "}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		return 1;
	}
	char action[32] = "";
	uint8_t *resp = NULL;
	long st = 0;
	if (cf_upsert_dns_record(creds, zone_id, type, name, content, proxied, ttl, action, sizeof(action), &resp, &st, err,
	                         sizeof(err)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		char num[32];
		snprintf(num, sizeof(num), "%ld", st);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"status\":");
		cf_sb_puts(&out, num);
		cf_sb_puts(&out, ",\"error\":");
		cf_sb_json_str(&out, err);
		cf_sb_puts(&out, "}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		return 1;
	}
	const char *res = cf_jfind((const char *)resp, "result");
	cf_sb out;
	cf_sb_init(&out);
	cf_sb_puts(&out, "{\"ok\":true,\"engine\":\"c11\",\"action\":");
	cf_sb_json_str(&out, action);
	cf_sb_puts(&out, ",\"record\":");
	cf_sb_json_raw(&out, res, "{}");
	cf_sb_puts(&out, "}\n");
	fputs(out.data, stdout);
	cf_sb_free(&out);
	free(resp);
	{
		char ev[384];
		snprintf(ev, sizeof(ev), "%s %s %s -> %s", action, type, name, content);
		hw_hnpm_notify_lil_xan("cf-dns-upsert", ev);
	}
	return 0;
}

typedef struct {
	char id[128];
	char name[512];
	char content[512];
} cf_cname_item;

static int cf_cutover_cmd(const cf_creds *creds, const char *hostname, const char *edge_ip, int proxied, int dry_run) {
	char clean_host[512];
	cf_normalize_host(hostname, clean_host, sizeof(clean_host));
	char zone_id[128] = "", zone_name[256] = "", err[256] = "";
	if (cf_find_zone_for_host(creds, clean_host, zone_id, sizeof(zone_id), zone_name, sizeof(zone_name), err,
	                          sizeof(err)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"error\":");
		cf_sb_json_str(&out, err);
		cf_sb_puts(&out, "}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		return 1;
	}
	uint8_t *rresp = NULL;
	long rst = 0;
	if (cf_fetch_dns_records(creds, zone_id, NULL, clean_host, &rresp, &rst, err, sizeof(err)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"error\":");
		cf_sb_json_str(&out, err);
		cf_sb_puts(&out, "}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		return 1;
	}

	cf_cname_item *cnames = NULL;
	size_t cname_count = 0, cname_cap = 0;
	const char *rres = cf_jfind((const char *)rresp, "result");
	const char *cur = NULL, *elem = NULL;
	while (rres && cf_jiter(rres, &cur, &elem)) {
		char rtype[32] = "", rname[512] = "", rcontent[512] = "", rid[128] = "";
		cf_jstr(elem, "type", rtype, sizeof(rtype));
		cf_jstr(elem, "name", rname, sizeof(rname));
		cf_jstr(elem, "content", rcontent, sizeof(rcontent));
		cf_jstr(elem, "id", rid, sizeof(rid));
		if (strcmp(rtype, "CNAME") == 0 && strcasecmp(rname, clean_host) == 0 &&
		    cf_ends_with_ci(rcontent, ".cfargotunnel.com") && rid[0]) {
			if (cname_count == cname_cap) {
				size_t ncap = cname_cap ? cname_cap * 2 : 8;
				cf_cname_item *ni = realloc(cnames, ncap * sizeof(*ni));
				if (!ni) break;
				cnames = ni;
				cname_cap = ncap;
			}
			snprintf(cnames[cname_count].id, sizeof(cnames[cname_count].id), "%s", rid);
			snprintf(cnames[cname_count].name, sizeof(cnames[cname_count].name), "%s", rname);
			snprintf(cnames[cname_count].content, sizeof(cnames[cname_count].content), "%s", rcontent);
			cname_count++;
		}
	}
	free(rresp);

	if (dry_run) {
		cf_sb out;
		cf_sb_init(&out);
		cf_sb_puts(&out, "{\"ok\":true,\"engine\":\"c11\",\"dryRun\":true,\"hostname\":");
		cf_sb_json_str(&out, clean_host);
		cf_sb_puts(&out, ",\"zoneId\":");
		cf_sb_json_str(&out, zone_id);
		cf_sb_puts(&out, ",\"zoneName\":");
		cf_sb_json_str(&out, zone_name);
		cf_sb_puts(&out, ",\"edgeIp\":");
		cf_sb_json_str(&out, edge_ip);
		cf_sb_puts(&out, proxied ? ",\"proxied\":true" : ",\"proxied\":false");
		cf_sb_puts(&out, ",\"tunnelCnamesToDelete\":[");
		for (size_t i = 0; i < cname_count; i++) {
			if (i > 0) cf_sb_puts(&out, ",");
			cf_sb_puts(&out, "{\"id\":");
			cf_sb_json_str(&out, cnames[i].id);
			cf_sb_puts(&out, ",\"name\":");
			cf_sb_json_str(&out, cnames[i].name);
			cf_sb_puts(&out, ",\"content\":");
			cf_sb_json_str(&out, cnames[i].content);
			cf_sb_puts(&out, "}");
		}
		cf_sb_puts(&out, "],\"plannedAction\":\"upsert A record -> delete tunnel CNAME(s)\"}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		free(cnames);
		return 0;
	}

	/* Create/update the direct A record FIRST so the hostname never disappears. */
	char action[32] = "";
	uint8_t *uresp = NULL;
	long ust = 0;
	if (cf_upsert_dns_record(creds, zone_id, "A", clean_host, edge_ip, proxied, 1, action, sizeof(action), &uresp, &ust,
	                         err, sizeof(err)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"stage\":\"upsert-a-record\",\"hostname\":");
		cf_sb_json_str(&out, clean_host);
		cf_sb_puts(&out, ",\"error\":");
		cf_sb_json_str(&out, err);
		cf_sb_puts(&out, "}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		free(cnames);
		return 1;
	}

	const char *arec = cf_jfind((const char *)uresp, "result");
	cf_sb del_arr;
	cf_sb_init(&del_arr);
	cf_sb_puts(&del_arr, "[");
	int all_ok = 1;
	for (size_t i = 0; i < cname_count; i++) {
		char dpath[512];
		snprintf(dpath, sizeof(dpath), "/zones/%s/dns_records/%s", zone_id, cnames[i].id);
		uint8_t *dresp = NULL;
		size_t drlen = 0;
		long dst = 0;
		int drc = cf_api("DELETE", dpath, creds->token, NULL, NULL, 0, &dresp, &drlen, &dst);
		int dok = (drc == 0 && cf_json_success((const char *)dresp, dst));
		if (!dok) all_ok = 0;
		if (i > 0) cf_sb_puts(&del_arr, ",");
		char num[32];
		snprintf(num, sizeof(num), "%ld", dst);
		cf_sb_puts(&del_arr, "{\"id\":");
		cf_sb_json_str(&del_arr, cnames[i].id);
		cf_sb_puts(&del_arr, ",\"content\":");
		cf_sb_json_str(&del_arr, cnames[i].content);
		cf_sb_puts(&del_arr, dok ? ",\"ok\":true,\"status\":" : ",\"ok\":false,\"status\":");
		cf_sb_puts(&del_arr, num);
		if (!dok) {
			char derr[256] = "";
			cf_json_error((const char *)dresp, derr, sizeof(derr));
			cf_sb_puts(&del_arr, ",\"error\":");
			cf_sb_json_str(&del_arr, derr);
		}
		cf_sb_puts(&del_arr, "}");
		free(dresp);
	}
	cf_sb_puts(&del_arr, "]");

	cf_sb out;
	cf_sb_init(&out);
	cf_sb_puts(&out, all_ok ? "{\"ok\":true" : "{\"ok\":false");
	cf_sb_puts(&out, ",\"engine\":\"c11\",\"dryRun\":false,\"hostname\":");
	cf_sb_json_str(&out, clean_host);
	cf_sb_puts(&out, ",\"zoneId\":");
	cf_sb_json_str(&out, zone_id);
	cf_sb_puts(&out, ",\"zoneName\":");
	cf_sb_json_str(&out, zone_name);
	cf_sb_puts(&out, ",\"edgeIp\":");
	cf_sb_json_str(&out, edge_ip);
	cf_sb_puts(&out, proxied ? ",\"proxied\":true" : ",\"proxied\":false");
	cf_sb_puts(&out, ",\"aRecord\":");
	cf_sb_json_raw(&out, arec, "{}");
	cf_sb_puts(&out, ",\"aRecordAction\":");
	cf_sb_json_str(&out, action);
	cf_sb_puts(&out, ",\"deletedCnames\":");
	cf_sb_append_n(&out, del_arr.data, del_arr.len);
	cf_sb_puts(&out, "}\n");
	fputs(out.data, stdout);
	cf_sb_free(&out);
	cf_sb_free(&del_arr);
	free(uresp);
	free(cnames);
	if (all_ok) {
		char ev[640];
		snprintf(ev, sizeof(ev), "%s -> %s (%s)", clean_host, edge_ip, action);
		hw_hnpm_notify_lil_xan("cf-cutover", ev);
	}
	return all_ok ? 0 : 1;
}

static int cf_sync_creds_cmd(const cf_creds *creds, const char *host, int dry_run) {
	cf_sb toml;
	cf_sb_init(&toml);
	if (strcmp(creds->auth_type, "api_token") == 0) {
		cf_sb_puts(&toml, "api_token = \"");
		cf_sb_json_esc(&toml, creds->token);
		cf_sb_puts(&toml, "\"\n");
	} else {
		cf_sb_puts(&toml, "oauth_token = \"");
		cf_sb_json_esc(&toml, creds->token);
		cf_sb_puts(&toml, "\"\n");
		if (creds->refresh_token[0]) {
			cf_sb_puts(&toml, "refresh_token = \"");
			cf_sb_json_esc(&toml, creds->refresh_token);
			cf_sb_puts(&toml, "\"\n");
		}
		if (creds->expiration_time[0]) {
			cf_sb_puts(&toml, "expiration_time = \"");
			cf_sb_json_esc(&toml, creds->expiration_time);
			cf_sb_puts(&toml, "\"\n");
		}
	}
	if (creds->account_id[0]) {
		cf_sb_puts(&toml, "account_id = \"");
		cf_sb_json_esc(&toml, creds->account_id);
		cf_sb_puts(&toml, "\"\n");
	}

	if (dry_run) {
		cf_sb out;
		cf_sb_init(&out);
		char bnum[32];
		snprintf(bnum, sizeof(bnum), "%zu", toml.len);
		cf_sb_puts(&out, "{\"ok\":true,\"engine\":\"c11\",\"dryRun\":true,\"host\":");
		cf_sb_json_str(&out, host);
		cf_sb_puts(&out, ",\"remotePath\":\"" CF_EDGE_CONFIG "\",\"authType\":");
		cf_sb_json_str(&out, creds->auth_type);
		cf_sb_puts(&out, ",\"source\":");
		cf_sb_json_str(&out, creds->source);
		cf_sb_puts(&out, creds->refreshed ? ",\"refreshed\":true,\"bytes\":" : ",\"refreshed\":false,\"bytes\":");
		cf_sb_puts(&out, bnum);
		cf_sb_puts(&out, "}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		cf_sb_free(&toml);
		return 0;
	}

	static const char *REMOTE_CMD = "umask 077 && cat > '/etc/holywisp/cloudflare.toml.tmp' && "
	                                "chown root:abulxt-wisp '/etc/holywisp/cloudflare.toml.tmp' && "
	                                "chmod 0640 '/etc/holywisp/cloudflare.toml.tmp' && "
	                                "mv '/etc/holywisp/cloudflare.toml.tmp' '/etc/holywisp/cloudflare.toml'";
	int pfd[2];
	if (pipe(pfd) != 0) {
		cf_sb_free(&toml);
		fprintf(stderr, "holywisp cf sync-creds: pipe failed: %s\n", strerror(errno));
		return 1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		cf_sb_free(&toml);
		fprintf(stderr, "holywisp cf sync-creds: fork failed: %s\n", strerror(errno));
		return 1;
	}
	if (pid == 0) {
		close(pfd[1]);
		if (dup2(pfd[0], STDIN_FILENO) < 0) _exit(127);
		close(pfd[0]);
		char s_ssh[] = "ssh";
		char s_o1[] = "-o";
		char s_bm[] = "BatchMode=yes";
		char s_o2[] = "-o";
		char s_ct[] = "ConnectTimeout=5";
		char ssh_host[256];
		snprintf(ssh_host, sizeof(ssh_host), "%s", host);
		char s_cmd[512];
		snprintf(s_cmd, sizeof(s_cmd), "%s", REMOTE_CMD);
		char *const ssh_argv[] = {s_ssh, s_o1, s_bm, s_o2, s_ct, ssh_host, s_cmd, NULL};
		execvp("ssh", ssh_argv);
		_exit(127);
	}
	close(pfd[0]);

	struct sigaction sa_ign, sa_old;
	memset(&sa_ign, 0, sizeof(sa_ign));
	sa_ign.sa_handler = SIG_IGN;
	sigaction(SIGPIPE, &sa_ign, &sa_old);

	size_t off = 0;
	while (off < toml.len) {
		ssize_t w = write(pfd[1], toml.data + off, toml.len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			break;
		}
		off += (size_t)w;
	}
	close(pfd[1]);
	sigaction(SIGPIPE, &sa_old, NULL);

	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	int ok = (off == toml.len && exit_code == 0);

	cf_sb out;
	cf_sb_init(&out);
	char bnum[32], ecnum[32];
	snprintf(bnum, sizeof(bnum), "%zu", toml.len);
	snprintf(ecnum, sizeof(ecnum), "%d", exit_code);
	cf_sb_puts(&out, ok ? "{\"ok\":true" : "{\"ok\":false");
	cf_sb_puts(&out, ",\"engine\":\"c11\",\"dryRun\":false,\"host\":");
	cf_sb_json_str(&out, host);
	cf_sb_puts(&out, ",\"remotePath\":\"" CF_EDGE_CONFIG "\",\"authType\":");
	cf_sb_json_str(&out, creds->auth_type);
	cf_sb_puts(&out, ",\"source\":");
	cf_sb_json_str(&out, creds->source);
	cf_sb_puts(&out, creds->refreshed ? ",\"refreshed\":true,\"bytes\":" : ",\"refreshed\":false,\"bytes\":");
	cf_sb_puts(&out, bnum);
	if (!ok) {
		cf_sb_puts(&out, ",\"exitCode\":");
		cf_sb_puts(&out, ecnum);
		cf_sb_puts(&out, ",\"error\":\"ssh credential sync failed\"");
	}
	cf_sb_puts(&out, "}\n");
	fputs(out.data, stdout);
	cf_sb_free(&out);
	cf_sb_free(&toml);
	if (ok) {
		char ev[256];
		snprintf(ev, sizeof(ev), "synced %s creds to %s", creds->auth_type, host);
		hw_hnpm_notify_lil_xan("cf-sync-creds", ev);
	}
	return ok ? 0 : 1;
}

static int cf_pages_list_cmd(const cf_creds *creds, const char *account_id) {
	char acct[128] = "";
	if (cf_resolve_account(creds, account_id, acct, sizeof(acct)) != 0) {
		fputs(
		    "{\"ok\":false,\"engine\":\"c11\",\"error\":\"failed to resolve Cloudflare accountId\",\"projects\":[]}\n",
		    stdout);
		return 1;
	}
	char path[512];
	snprintf(path, sizeof(path), "/accounts/%s/pages/projects", acct);
	uint8_t *resp = NULL;
	size_t rlen = 0;
	long st = 0;
	int rc = cf_api("GET", path, creds->token, NULL, NULL, 0, &resp, &rlen, &st);
	if (rc != 0 || !cf_json_success((const char *)resp, st)) {
		char err[256] = "";
		cf_json_error((const char *)resp, err, sizeof(err));
		cf_sb out;
		cf_sb_init(&out);
		char num[32];
		snprintf(num, sizeof(num), "%ld", st);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"accountId\":");
		cf_sb_json_str(&out, acct);
		cf_sb_puts(&out, ",\"status\":");
		cf_sb_puts(&out, num);
		cf_sb_puts(&out, ",\"error\":");
		cf_sb_json_str(&out, err[0] ? err : "Cloudflare Pages project list request failed");
		cf_sb_puts(&out, ",\"projects\":[]}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		free(resp);
		return 1;
	}
	const char *res = cf_jfind((const char *)resp, "result");
	size_t count = 0;
	const char *cur = NULL, *elem = NULL;
	while (res && cf_jiter(res, &cur, &elem)) count++;
	cf_sb out;
	cf_sb_init(&out);
	char cnum[32];
	snprintf(cnum, sizeof(cnum), "%zu", count);
	cf_sb_puts(&out, "{\"ok\":true,\"engine\":\"c11\",\"accountId\":");
	cf_sb_json_str(&out, acct);
	cf_sb_puts(&out, ",\"count\":");
	cf_sb_puts(&out, cnum);
	cf_sb_puts(&out, ",\"projects\":");
	cf_sb_json_raw(&out, res, "[]");
	cf_sb_puts(&out, "}\n");
	fputs(out.data, stdout);
	cf_sb_free(&out);
	free(resp);
	return 0;
}

static int cf_pages_deployments_cmd(const cf_creds *creds, const char *project, const char *account_id, long limit) {
	if (limit < 1) limit = 10;
	if (limit > 25) limit = 25;
	char acct[128] = "";
	if (cf_resolve_account(creds, account_id, acct, sizeof(acct)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"project\":");
		cf_sb_json_str(&out, project);
		cf_sb_puts(&out, ",\"error\":\"failed to resolve Cloudflare accountId\",\"deployments\":[]}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		return 1;
	}
	char path[512];
	snprintf(path, sizeof(path), "/accounts/%s/pages/projects/%s/deployments?per_page=%ld", acct, project, limit);
	uint8_t *resp = NULL;
	size_t rlen = 0;
	long st = 0;
	int rc = cf_api("GET", path, creds->token, NULL, NULL, 0, &resp, &rlen, &st);
	if (rc != 0 || !cf_json_success((const char *)resp, st)) {
		char err[256] = "";
		cf_json_error((const char *)resp, err, sizeof(err));
		cf_sb out;
		cf_sb_init(&out);
		char num[32];
		snprintf(num, sizeof(num), "%ld", st);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"accountId\":");
		cf_sb_json_str(&out, acct);
		cf_sb_puts(&out, ",\"project\":");
		cf_sb_json_str(&out, project);
		cf_sb_puts(&out, ",\"status\":");
		cf_sb_puts(&out, num);
		cf_sb_puts(&out, ",\"error\":");
		cf_sb_json_str(&out, err[0] ? err : "Cloudflare Pages deployments request failed");
		cf_sb_puts(&out, ",\"deployments\":[]}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		free(resp);
		return 1;
	}
	const char *res = cf_jfind((const char *)resp, "result");
	size_t count = 0;
	const char *cur = NULL, *elem = NULL;
	while (res && cf_jiter(res, &cur, &elem)) count++;
	cf_sb out;
	cf_sb_init(&out);
	char cnum[32];
	snprintf(cnum, sizeof(cnum), "%zu", count);
	cf_sb_puts(&out, "{\"ok\":true,\"engine\":\"c11\",\"accountId\":");
	cf_sb_json_str(&out, acct);
	cf_sb_puts(&out, ",\"project\":");
	cf_sb_json_str(&out, project);
	cf_sb_puts(&out, ",\"count\":");
	cf_sb_puts(&out, cnum);
	cf_sb_puts(&out, ",\"deployments\":");
	cf_sb_json_raw(&out, res, "[]");
	cf_sb_puts(&out, "}\n");
	fputs(out.data, stdout);
	cf_sb_free(&out);
	free(resp);
	return 0;
}

static int cf_pages_deployment_status_cmd(const cf_creds *creds, const char *project, const char *deployment_id,
                                          const char *account_id) {
	char acct[128] = "";
	if (cf_resolve_account(creds, account_id, acct, sizeof(acct)) != 0) {
		cf_sb out;
		cf_sb_init(&out);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"project\":");
		cf_sb_json_str(&out, project);
		cf_sb_puts(&out, ",\"error\":\"failed to resolve Cloudflare accountId\"}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		return 1;
	}
	char path[768];
	int by_id = (deployment_id && deployment_id[0]);
	if (by_id) {
		snprintf(path, sizeof(path), "/accounts/%s/pages/projects/%s/deployments/%s", acct, project, deployment_id);
	} else {
		snprintf(path, sizeof(path), "/accounts/%s/pages/projects/%s/deployments?per_page=1", acct, project);
	}
	uint8_t *resp = NULL;
	size_t rlen = 0;
	long st = 0;
	int rc = cf_api("GET", path, creds->token, NULL, NULL, 0, &resp, &rlen, &st);
	if (rc != 0 || !cf_json_success((const char *)resp, st)) {
		char err[256] = "";
		cf_json_error((const char *)resp, err, sizeof(err));
		cf_sb out;
		cf_sb_init(&out);
		char num[32];
		snprintf(num, sizeof(num), "%ld", st);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"accountId\":");
		cf_sb_json_str(&out, acct);
		cf_sb_puts(&out, ",\"project\":");
		cf_sb_json_str(&out, project);
		if (by_id) {
			cf_sb_puts(&out, ",\"deploymentId\":");
			cf_sb_json_str(&out, deployment_id);
		}
		cf_sb_puts(&out, ",\"status\":");
		cf_sb_puts(&out, num);
		cf_sb_puts(&out, ",\"error\":");
		cf_sb_json_str(&out, err[0] ? err : "Cloudflare Pages deployment status request failed");
		cf_sb_puts(&out, "}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		free(resp);
		return 1;
	}
	const char *res = cf_jfind((const char *)resp, "result");
	const char *dep_obj = NULL;
	if (by_id) {
		dep_obj = res;
	} else if (res) {
		const char *cur = NULL;
		(void)cf_jiter(res, &cur, &dep_obj);
	}
	if (!dep_obj || *dep_obj != '{') {
		cf_sb out;
		cf_sb_init(&out);
		cf_sb_puts(&out, "{\"ok\":false,\"engine\":\"c11\",\"accountId\":");
		cf_sb_json_str(&out, acct);
		cf_sb_puts(&out, ",\"project\":");
		cf_sb_json_str(&out, project);
		cf_sb_puts(&out, ",\"status\":404,\"error\":\"no deployments found for project\"}\n");
		fputs(out.data, stdout);
		cf_sb_free(&out);
		free(resp);
		return 1;
	}

	char dep_id[128] = "", dep_url[512] = "", dep_env[64] = "", created_on[64] = "";
	char stage_name[64] = "", stage_status[64] = "";
	(void)cf_jstr(dep_obj, "id", dep_id, sizeof(dep_id));
	(void)cf_jstr(dep_obj, "url", dep_url, sizeof(dep_url));
	(void)cf_jstr(dep_obj, "environment", dep_env, sizeof(dep_env));
	(void)cf_jstr(dep_obj, "created_on", created_on, sizeof(created_on));
	const char *latest_stage = cf_jfind(dep_obj, "latest_stage");
	if (latest_stage && *latest_stage == '{') {
		(void)cf_jstr(latest_stage, "name", stage_name, sizeof(stage_name));
		(void)cf_jstr(latest_stage, "status", stage_status, sizeof(stage_status));
	}

	cf_sb out;
	cf_sb_init(&out);
	cf_sb_puts(&out, "{\"ok\":true,\"engine\":\"c11\",\"accountId\":");
	cf_sb_json_str(&out, acct);
	cf_sb_puts(&out, ",\"project\":");
	cf_sb_json_str(&out, project);
	cf_sb_puts(&out, ",\"deploymentId\":");
	cf_sb_json_str(&out, dep_id[0] ? dep_id : (by_id ? deployment_id : ""));
	cf_sb_puts(&out, ",\"url\":");
	cf_sb_json_str(&out, dep_url);
	cf_sb_puts(&out, ",\"environment\":");
	cf_sb_json_str(&out, dep_env);
	cf_sb_puts(&out, ",\"stage\":");
	cf_sb_json_str(&out, stage_name);
	cf_sb_puts(&out, ",\"status\":");
	cf_sb_json_str(&out, stage_status);
	cf_sb_puts(&out, ",\"createdOn\":");
	cf_sb_json_str(&out, created_on);
	cf_sb_puts(&out, ",\"deployment\":");
	cf_sb_json_raw(&out, dep_obj, "{}");
	cf_sb_puts(&out, "}\n");
	fputs(out.data, stdout);
	cf_sb_free(&out);
	free(resp);
	return 0;
}

int hw_hnpm_cf_cli(int argc, char **argv) {
	if (argc < 2) return -1;
	const char *op = argv[1];

	if (strcmp(op, "status") == 0) {
		cf_creds creds;
		if (cf_resolve_creds(&creds) != 0) return 1;
		uint8_t *resp = NULL;
		size_t rlen = 0;
		long st = 0;
		int rc = cf_api("GET", "/zones?per_page=50", creds.token, NULL, NULL, 0, &resp, &rlen, &st);
		int ok = (rc == 0 && cf_json_success((const char *)resp, st));
		printf("{\"ok\":%s,\"engine\":\"c11\",\"authType\":\"%s\",\"source\":\"%s\",\"refreshed\":%s,\"http\":%ld}\n",
		       ok ? "true" : "false", creds.auth_type, creds.source, creds.refreshed ? "true" : "false", st);
		free(resp);
		return ok ? 0 : 1;
	}

	if (strcmp(op, "pages") == 0) {
		const char *dir = NULL, *project = NULL, *domain = NULL, *account = NULL, *branch = "main";
		int dry_run = 0;
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--project") == 0 && i + 1 < argc)
				project = argv[++i];
			else if (strcmp(argv[i], "--domain") == 0 && i + 1 < argc)
				domain = argv[++i];
			else if (strcmp(argv[i], "--account") == 0 && i + 1 < argc)
				account = argv[++i];
			else if (strcmp(argv[i], "--branch") == 0 && i + 1 < argc)
				branch = argv[++i];
			else if (strcmp(argv[i], "--dir") == 0 && i + 1 < argc)
				dir = argv[++i];
			else if (strcmp(argv[i], "--dry-run") == 0)
				dry_run = 1;
			else if (strcmp(argv[i], "--json") == 0) {
				/* Output is always JSON. */
			} else if (argv[i][0] != '-' && !dir) {
				dir = argv[i];
			}
		}
		if (!dir || !project) {
			fprintf(
			    stderr,
			    "Usage: holywisp cf pages <dir> --project NAME [--domain HOST] [--account ID] [--branch main] [--dry-run]\n");
			return 1;
		}
		return hw_hnpm_cf_pages_deploy(dir, project, domain, account, branch, dry_run);
	}

	if (strcmp(op, "pages-list") == 0) {
		const char *account = NULL;
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--account") == 0 && i + 1 < argc)
				account = argv[++i];
			else if (strcmp(argv[i], "--json") == 0) {
				/* Output is always JSON. */
			}
		}
		cf_creds creds;
		if (cf_resolve_creds(&creds) != 0) return 1;
		return cf_pages_list_cmd(&creds, account);
	}

	if (strcmp(op, "deployments") == 0) {
		const char *project = NULL, *account = NULL;
		long limit = 10;
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--project") == 0 && i + 1 < argc)
				project = argv[++i];
			else if (strcmp(argv[i], "--account") == 0 && i + 1 < argc)
				account = argv[++i];
			else if (strcmp(argv[i], "--limit") == 0 && i + 1 < argc)
				limit = strtol(argv[++i], NULL, 10);
			else if (strcmp(argv[i], "--json") == 0) {
				/* Output is always JSON. */
			} else if (argv[i][0] != '-' && !project) {
				project = argv[i];
			}
		}
		if (!project || !project[0]) {
			fprintf(stderr, "Usage: holywisp cf deployments --project NAME [--account ID] [--limit 10]\n");
			return 1;
		}
		cf_creds creds;
		if (cf_resolve_creds(&creds) != 0) return 1;
		return cf_pages_deployments_cmd(&creds, project, account, limit);
	}

	if (strcmp(op, "deployment-status") == 0) {
		const char *project = NULL, *dep_id = NULL, *account = NULL;
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--project") == 0 && i + 1 < argc)
				project = argv[++i];
			else if (strcmp(argv[i], "--id") == 0 && i + 1 < argc)
				dep_id = argv[++i];
			else if (strcmp(argv[i], "--account") == 0 && i + 1 < argc)
				account = argv[++i];
			else if (strcmp(argv[i], "--json") == 0) {
				/* Output is always JSON. */
			} else if (argv[i][0] != '-' && !project) {
				project = argv[i];
			}
		}
		if (!project || !project[0]) {
			fprintf(stderr,
			        "Usage: holywisp cf deployment-status --project NAME [--id DEPLOYMENT_ID] [--account ID]\n");
			return 1;
		}
		cf_creds creds;
		if (cf_resolve_creds(&creds) != 0) return 1;
		return cf_pages_deployment_status_cmd(&creds, project, dep_id, account);
	}

	if (strcmp(op, "dns") == 0) {
		const char *sub = (argc >= 3 && argv[2][0] != '-') ? argv[2] : "list";
		int start = (argc >= 3 && argv[2][0] != '-') ? 3 : 2;
		const char *zone = NULL, *name = NULL, *type = NULL, *content = NULL;
		int proxied = 1;
		long ttl = 1;
		for (int i = start; i < argc; i++) {
			if (strcmp(argv[i], "--zone") == 0 && i + 1 < argc)
				zone = argv[++i];
			else if (strcmp(argv[i], "--name") == 0 && i + 1 < argc)
				name = argv[++i];
			else if (strcmp(argv[i], "--type") == 0 && i + 1 < argc)
				type = argv[++i];
			else if (strcmp(argv[i], "--content") == 0 && i + 1 < argc)
				content = argv[++i];
			else if (strcmp(argv[i], "--ttl") == 0 && i + 1 < argc)
				ttl = strtol(argv[++i], NULL, 10);
			else if (strcmp(argv[i], "--no-proxy") == 0)
				proxied = 0;
			else if (strcmp(argv[i], "--json") == 0) {
				/* Output is always JSON. */
			}
		}
		cf_creds creds;
		if (cf_resolve_creds(&creds) != 0) return 1;
		if (strcmp(sub, "zones") == 0) return cf_dns_zones_cmd(&creds);
		if (strcmp(sub, "tunnels") == 0) return cf_dns_tunnels_cmd(&creds);
		if (strcmp(sub, "upsert") == 0) {
			if (!name || !content) {
				fprintf(
				    stderr,
				    "Usage: holywisp cf dns upsert --name HOST --content VAL [--type A] [--no-proxy] [--ttl 1] [--zone ID]\n");
				return 1;
			}
			return cf_dns_upsert_cmd(&creds, zone, type ? type : "A", name, content, proxied, ttl);
		}
		if (strcmp(sub, "list") == 0) return cf_dns_list_cmd(&creds, zone, name, type);
		fprintf(stderr, "Usage: holywisp cf dns <zones|list|tunnels|upsert> [options]\n");
		return 1;
	}

	if (strcmp(op, "cutover") == 0) {
		const char *hostname = NULL, *edge_ip = CF_DEFAULT_EDGE_IP;
		int proxied = 1, dry_run = 0;
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--edge-ip") == 0 && i + 1 < argc)
				edge_ip = argv[++i];
			else if (strcmp(argv[i], "--no-proxy") == 0)
				proxied = 0;
			else if (strcmp(argv[i], "--dry-run") == 0)
				dry_run = 1;
			else if (strcmp(argv[i], "--json") == 0) {
				/* Output is always JSON. */
			} else if (argv[i][0] != '-' && !hostname) {
				hostname = argv[i];
			}
		}
		if (!hostname) {
			fprintf(stderr, "Usage: holywisp cf cutover <hostname> [--edge-ip %s] [--no-proxy] [--dry-run]\n",
			        CF_DEFAULT_EDGE_IP);
			return 1;
		}
		cf_creds creds;
		if (cf_resolve_creds(&creds) != 0) return 1;
		return cf_cutover_cmd(&creds, hostname, edge_ip, proxied, dry_run);
	}

	if (strcmp(op, "sync-creds") == 0) {
		const char *host = "frvr";
		int dry_run = 0;
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--host") == 0 && i + 1 < argc)
				host = argv[++i];
			else if (strcmp(argv[i], "--dry-run") == 0)
				dry_run = 1;
			else if (strcmp(argv[i], "--json") == 0) {
				/* Output is always JSON. */
			}
		}
		cf_creds creds;
		if (cf_resolve_creds(&creds) != 0) return 1;
		return cf_sync_creds_cmd(&creds, host, dry_run);
	}

	/* Fall through to cli.mjs for remaining cf subcommand (deploy). */
	return -1;
}
