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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

extern int hw_hnpm_http_request(const char *method, const char *url, const char *content_type, const char *accept,
                                const char *bearer, const uint8_t *body, size_t body_len, uint8_t **out_body,
                                size_t *out_len, long *out_status);

void hw_blake3_hex32(const uint8_t *data, size_t len, char out_hex[33]);
int hw_hnpm_cf_pages_deploy(const char *dir, const char *project, const char *domain, const char *account_id,
                            const char *branch, int dry_run);
int hw_hnpm_cf_cli(int argc, char **argv);

#define CF_API_BASE         "https://api.cloudflare.com/client/v4"
#define CF_OAUTH_TOKEN_URL  "https://dash.cloudflare.com/oauth2/token"
#define CF_OAUTH_CLIENT_ID  "54d11594-84e4-41aa-b438-e81b8fa78ee7"
#define CF_EDGE_CONFIG      "/etc/holywisp/cloudflare.toml"
#define CF_OAUTH_MARGIN_SEC 300
#define CF_MAX_BATCH_BYTES  (18u * 1024u * 1024u)
#define CF_MAX_FILE_BYTES   (25u * 1024u * 1024u)

/* ---- Pure C11 BLAKE3 (32-hex-char / 128-bit output for Cloudflare Pages) ---- */
static const uint32_t B3_IV[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
};
static const uint8_t B3_MSG_PERM[16] = {2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8};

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
			uint32_t next[16];
			for (int i = 0; i < 16; i++) next[i] = m[B3_MSG_PERM[i]];
			memcpy(m, next, sizeof(m));
		}
	}
	for (int i = 0; i < 8; i++) {
		s[i] ^= s[i + 8];
		s[i + 8] ^= cv[i];
	}
	memcpy(out, s, sizeof(s));
}

static void b3_words_from_bytes(const uint8_t *bytes, size_t len, uint32_t w[16]) {
	memset(w, 0, 16 * sizeof(uint32_t));
	for (size_t i = 0; i < len; i++) {
		w[i >> 2] |= (uint32_t)bytes[i] << ((i & 3u) * 8u);
	}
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
	static const char HEX[] = "0123456789abcdef";
	for (int i = 0; i < 4; i++) {
		uint32_t w = final_state[i];
		for (int b = 0; b < 4; b++) {
			uint8_t byte = (uint8_t)((w >> (b * 8)) & 0xffu);
			out_hex[i * 8 + b * 2] = HEX[byte >> 4];
			out_hex[i * 8 + b * 2 + 1] = HEX[byte & 0x0fu];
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
	for (const char *p = s; p && *p; p++) {
		if (*p == '"' || *p == '\\') {
			char esc[2] = {'\\', *p};
			cf_sb_append_n(b, esc, 2);
		} else if (*p == '\n') {
			cf_sb_append_n(b, "\\n", 2);
		} else if (*p == '\r') {
			cf_sb_append_n(b, "\\r", 2);
		} else if (*p == '\t') {
			cf_sb_append_n(b, "\\t", 2);
		} else {
			cf_sb_append_n(b, p, 1);
		}
	}
}

static int cf_json_get_str(const char *json, const char *key, char *out, size_t cap) {
	if (!json || !key || !out || cap == 0) return -1;
	out[0] = '\0';
	char needle[128];
	snprintf(needle, sizeof(needle), "\"%s\"", key);
	const char *p = strstr(json, needle);
	if (!p) return -1;
	p += strlen(needle);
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
	static const char HEX[] = "0123456789ABCDEF";
	size_t o = 0;
	for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
		unsigned char c = *p;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			if (o + 1 >= cap) return -1;
			out[o++] = (char)c;
		} else {
			if (o + 3 >= cap) return -1;
			out[o++] = '%';
			out[o++] = HEX[c >> 4];
			out[o++] = HEX[c & 0x0fu];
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

	char wrangler_path[PATH_MAX] = "";
	const char *home = getenv("HOME");
	if (home && home[0]) {
		snprintf(wrangler_path, sizeof(wrangler_path), "%s/.config/.wrangler/config/default.toml", home);
	}
	const char *paths[2] = {CF_EDGE_CONFIG, wrangler_path};
	for (int i = 0; i < 2; i++) {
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
	fprintf(stderr, "holywisp cf: no Cloudflare credentials found (checked env, %s, %s)\n", CF_EDGE_CONFIG,
	        wrangler_path[0] ? wrangler_path : "~/.config/.wrangler/config/default.toml");
	return -1;
}

static int cf_api(const char *method, const char *api_path, const char *bearer, const char *content_type,
                  const char *body, size_t body_len, uint8_t **out_body, size_t *out_len, long *out_status) {
	char url[1024];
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
	if (!dot) return "text/plain; charset=utf-8";
	if (strcasecmp(dot, ".tgz") == 0 || strcasecmp(dot, ".gz") == 0) return "application/gzip";
	if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0) return "text/html; charset=utf-8";
	if (strcasecmp(dot, ".json") == 0) return "application/json; charset=utf-8";
	if (strcasecmp(dot, ".js") == 0 || strcasecmp(dot, ".mjs") == 0) return "application/javascript; charset=utf-8";
	if (strcasecmp(dot, ".css") == 0) return "text/css; charset=utf-8";
	if (strcasecmp(dot, ".svg") == 0) return "image/svg+xml";
	if (strcasecmp(dot, ".png") == 0) return "image/png";
	if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) return "image/jpeg";
	if (strcasecmp(dot, ".webp") == 0) return "image/webp";
	if (strcasecmp(dot, ".txt") == 0) return "text/plain; charset=utf-8";
	return "application/octet-stream";
}

static void cf_walk_dir(const char *root, const char *rel, cf_asset_list *list) {
	char dir_path[PATH_MAX];
	if (rel[0])
		snprintf(dir_path, sizeof(dir_path), "%s/%s", root, rel);
	else
		snprintf(dir_path, sizeof(dir_path), "%s", root);
	DIR *d = opendir(dir_path);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		const char *n = ent->d_name;
		if (strcmp(n, ".") == 0 || strcmp(n, "..") == 0) continue;
		char nrel[512];
		int rn = rel[0] ? snprintf(nrel, sizeof(nrel), "%s/%s", rel, n) : snprintf(nrel, sizeof(nrel), "%s", n);
		if (rn <= 0 || (size_t)rn >= sizeof(nrel)) continue;
		char full[PATH_MAX];
		snprintf(full, sizeof(full), "%s/%s", root, nrel);
		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			cf_walk_dir(root, nrel, list);
		} else if (S_ISREG(st.st_mode)) {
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
			int dup = 0;
			for (size_t i = 0; i < list->count; i++) {
				if (strcmp(list->items[i].hash, hash) == 0) {
					dup = 1;
					break;
				}
			}
			cf_asset *a = &list->items[list->count++];
			snprintf(a->rel, sizeof(a->rel), "%s", nrel);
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
	cf_walk_dir(dir, "", &list);
	if (list.count == 0) {
		fprintf(stderr, "holywisp cf pages: no files found in %s\n", dir);
		cf_assets_free(&list);
		return 1;
	}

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
		cf_assets_free(&list);
		return 0;
	}

	cf_creds creds;
	if (cf_resolve_creds(&creds) != 0) {
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
		cf_assets_free(&list);
		return 1;
	}
	char acct[128] = "";
	if (cf_resolve_account(&creds, account_id, acct, sizeof(acct)) != 0) {
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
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
		cf_assets_free(&list);
		return 1;
	}
	char jwt[2048] = "";
	if (cf_json_get_str((const char *)resp, "jwt", jwt, sizeof(jwt)) != 0 || !jwt[0]) {
		fprintf(stderr, "holywisp cf pages: missing jwt in upload-token response\n");
		free(resp);
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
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
		cf_assets_free(&list);
		return 1;
	}

	/* 4. Upload missing assets in <= 18 MiB base64 JSON batches. */
	cf_sb batch;
	cf_sb_init(&batch);
	size_t batch_count = 0, uploaded = 0;
	int up_err = 0;
	for (size_t i = 0; i < list.count; i++) {
		cf_asset *a = &list.items[i];
		if (!a->is_unique) continue;
		if (!resp || strstr((const char *)resp, a->hash) == NULL) continue;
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
	if (!up_err && batch_count > 0 && cf_flush_batch(jwt, &batch, batch_count, &uploaded) != 0) up_err = 1;
	cf_sb_free(&batch);
	if (up_err) {
		cf_sb_free(&manifest);
		cf_sb_free(&hashes_json);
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
		cf_assets_free(&list);
		return 1;
	}
	char dep_id[128] = "", dep_url[512] = "";
	const char *res_obj = strstr((const char *)resp, "\"result\"");
	if (res_obj) {
		cf_json_get_str(res_obj, "id", dep_id, sizeof(dep_id));
		cf_json_get_str(res_obj, "url", dep_url, sizeof(dep_url));
	}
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
	       "  \"deploymentId\": \"%s\",\n"
	       "  \"deploymentUrl\": \"%s\",\n"
	       "  \"liveAt\": \"%s\"\n"
	       "}\n",
	       project, acct, list.count, uploaded, dep_id, dep_url,
	       (domain && domain[0]) ? domain : (dep_url[0] ? dep_url : project));
	cf_assets_free(&list);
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

	/* Fall through to cli.mjs for remaining cf subcommands (deploy, dns, cutover, sync-creds). */
	return -1;
}
