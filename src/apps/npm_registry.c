/*
 * apps/npm_registry.c - Native C11 npm registry for https://pm.eli.gift/.
 *
 * Storage layout under <storage_dir> (default /var/lib/holywisp/npm):
 *   meta/<safe_pkg>.json              Packument metadata (atomic temp+rename)
 *   cas/sha512/<aa>/<bb>/<hex>.tgz    Content-addressed tarballs
 *   cas/sha512/<aa>/<bb>/<hex>.pub    Public visibility marker
 *   cas/sha512/<aa>/<bb>/<hex>.pkg    Owning package list (for private scope check)
 *   acl.conf                          Per-owner, per-device SHA-256 Bearer token ACL
 *   audit.jsonl                       Append-only JSONL audit log
 */
#include "holywisp/aead.h"
#include "holywisp/app.h"
#include "holywisp/base64.h"
#include "holywisp/npm_core.h"
#include "holywisp/sha1.h"
#include "holywisp/sha256.h"
#include "holywisp/sha512.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define NPM_DEFAULT_STORAGE "/var/lib/holywisp/npm"
#define NPM_DEFAULT_ORIGIN  "https://pm.eli.gift"
#define NPM_MAX_ACL         256
#define NPM_MAX_PKG_LEN     214
#define NPM_GRACE_TTL_SEC   3600
#define NPM_MAX_VERSIONS    1024
#define NPM_MAX_TAGS        64
#define NPM_MAX_META_SIZE   (16u * 1024u * 1024u)
#define NPM_MAX_KEEP_BLOBS  65536

// ---- ACL & State ------------------------------------------------------------------------------

typedef struct npm_acl_entry {
	uint8_t sha256[HW_SHA256_LEN];
	char user[64];
	char device[64];
	char key_id[64];
	char scopes[512];
	int revoked;
} npm_acl_entry;

typedef struct npm_identity {
	int authenticated;
	int is_admin;
	char user[64];
	char device[64];
	char key_id[64];
	char scopes[512];
} npm_identity;

typedef struct npm_pubkey_entry {
	char key_id[64];
	uint8_t pub[32];
} npm_pubkey_entry;

#define NPM_MAX_PUBKEYS 32

typedef struct npm_state {
	char storage_dir[PATH_MAX];
	char meta_dir[PATH_MAX + 32];
	char cas_dir[PATH_MAX + 32];
	char acl_path[PATH_MAX + 32];
	char audit_path[PATH_MAX + 32];
	pthread_mutex_t mu;
	npm_acl_entry acl[NPM_MAX_ACL];
	size_t acl_count;
	npm_pubkey_entry pubkeys[NPM_MAX_PUBKEYS];
	size_t pubkey_count;
	time_t acl_mtime;
	off_t acl_size;
	int acl_loaded;
	uint64_t tmp_seq;
} npm_state;

// ---- Dynamic string buffer --------------------------------------------------------------------

typedef struct npm_buf {
	char *data;
	size_t len;
	size_t cap;
} npm_buf;

static void nb_init(npm_buf *b) {
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

static void nb_free(npm_buf *b) {
	free(b->data);
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

static int nb_reserve(npm_buf *b, size_t add) {
	if (add > SIZE_MAX - b->len - 1) return -1;
	size_t need = b->len + add + 1;
	if (need <= b->cap) return 0;
	size_t ncap = b->cap ? b->cap : 256;
	while (ncap < need) {
		if (ncap > SIZE_MAX / 2) {
			ncap = need;
			break;
		}
		ncap *= 2;
	}
	char *nd = realloc(b->data, ncap);
	if (!nd) return -1;
	b->data = nd;
	b->cap = ncap;
	return 0;
}

static int nb_append(npm_buf *b, const void *src, size_t n) {
	if (nb_reserve(b, n) != 0) return -1;
	if (n > 0) memcpy(b->data + b->len, src, n);
	b->len += n;
	b->data[b->len] = '\0';
	return 0;
}

static int nb_puts(npm_buf *b, const char *s) {
	return s ? nb_append(b, s, strlen(s)) : 0;
}

static int nb_putc(npm_buf *b, char c) {
	return nb_append(b, &c, 1);
}

static int nb_json_str(npm_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (nb_putc(b, '"') != 0) return -1;
	if (s) {
		const unsigned char *run = (const unsigned char *)s;
		const unsigned char *p = run;
		for (; *p; p++) {
			unsigned char c = *p;
			if (c >= 0x20 && c != '"' && c != '\\') continue;
			if (p > run && nb_append(b, run, (size_t)(p - run)) != 0) return -1;
			switch (c) {
			case '"':
				if (nb_append(b, "\\\"", 2) != 0) return -1;
				break;
			case '\\':
				if (nb_append(b, "\\\\", 2) != 0) return -1;
				break;
			case '\n':
				if (nb_append(b, "\\n", 2) != 0) return -1;
				break;
			case '\r':
				if (nb_append(b, "\\r", 2) != 0) return -1;
				break;
			case '\t':
				if (nb_append(b, "\\t", 2) != 0) return -1;
				break;
			default: {
				char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0xf], HEX[c & 0xf]};
				if (nb_append(b, esc, 6) != 0) return -1;
				break;
			}
			}
			run = p + 1;
		}
		if (p > run && nb_append(b, run, (size_t)(p - run)) != 0) return -1;
	}
	return nb_putc(b, '"');
}

static int nb_html_esc(npm_buf *b, const char *s) {
	if (!s) return 0;
	const char *run = s;
	const char *p = s;
	for (; *p; p++) {
		const char *rep = NULL;
		size_t rlen = 0;
		switch (*p) {
		case '&':
			rep = "&amp;";
			rlen = 5;
			break;
		case '<':
			rep = "&lt;";
			rlen = 4;
			break;
		case '>':
			rep = "&gt;";
			rlen = 4;
			break;
		case '"':
			rep = "&quot;";
			rlen = 6;
			break;
		default:
			continue;
		}
		if (p > run && nb_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (nb_append(b, rep, rlen) != 0) return -1;
		run = p + 1;
	}
	if (p > run && nb_append(b, run, (size_t)(p - run)) != 0) return -1;
	return 0;
}

// ---- Small helpers ----------------------------------------------------------------------------

static void copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strlen(src);
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static const char *get_header(const hw_app_http_req *req, const char *name) {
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

static void resp_add_header(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	copy_str(resp->extra_headers[resp->extra_header_count], HW_APP_MAX_HDR_LINE, line);
	resp->extra_header_count++;
}

static int resp_set_bytes(hw_app_http_resp *resp, int status, const char *ctype, const void *data, size_t len) {
	resp->status = status;
	copy_str(resp->content_type, sizeof(resp->content_type), ctype);
	return hw_app_http_resp_set_body(resp, data, len);
}

static int resp_set_json_buf(hw_app_http_resp *resp, int status, const char *ctype, const npm_buf *b) {
	return resp_set_bytes(resp, status, ctype ? ctype : "application/json; charset=utf-8", b->data ? b->data : "{}",
	                      b->data ? b->len : 2);
}

static int resp_err(hw_app_http_resp *resp, int status, const char *msg) {
	npm_buf b;
	nb_init(&b);
	nb_puts(&b, "{\"error\":");
	nb_json_str(&b, msg ? msg : "error");
	nb_putc(&b, '}');
	int r = resp_set_json_buf(resp, status, "application/json; charset=utf-8", &b);
	nb_free(&b);
	return r == 0 ? 1 : -1;
}

static const int8_t NPM_HEX_VAL[256] = {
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

static inline int hex_val(char c) {
	return (int)NPM_HEX_VAL[(unsigned char)c];
}

static void bytes_to_hex(const uint8_t *in, size_t n, char *out) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < n; i++) {
		out[i * 2] = hex[(in[i] >> 4) & 0xf];
		out[i * 2 + 1] = hex[in[i] & 0xf];
	}
	out[n * 2] = '\0';
}

static int hex_to_bytes(const char *hex, uint8_t *out, size_t out_len) {
	if (!hex || strlen(hex) != out_len * 2) return -1;
	for (size_t i = 0; i < out_len; i++) {
		int hi = hex_val(hex[i * 2]);
		int lo = hex_val(hex[i * 2 + 1]);
		if ((hi | lo) < 0) return -1;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return 0;
}

static int is_lower_hex_str(const char *s, size_t expected_len) {
	static const uint8_t LH[256] = {
	    ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
	    ['8'] = 1, ['9'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1,
	};
	if (!s) return 0;
	for (size_t i = 0; i < expected_len; i++) {
		if (!LH[(unsigned char)s[i]]) return 0;
	}
	return s[expected_len] == '\0';
}

static int mkdir_p(const char *path) {
	if (!path || !path[0]) return -1;
	char tmp[PATH_MAX];
	size_t len = strlen(path);
	if (len >= sizeof(tmp)) return -1;
	memcpy(tmp, path, len + 1);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0750) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, 0750) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int atomic_write_file(npm_state *st, const char *path, const void *data, size_t len) {
	char tmp[PATH_MAX];
	uint64_t seq;
	seq = __sync_add_and_fetch(&st->tmp_seq, 1);
	int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld.%llu", path, (long)getpid(), (unsigned long long)seq);
	if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;

	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0640);
	if (fd < 0) return -1;
	const uint8_t *p = (const uint8_t *)data;
	size_t left = len;
	while (left > 0) {
		ssize_t w = write(fd, p, left);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			unlink(tmp);
			return -1;
		}
		p += (size_t)w;
		left -= (size_t)w;
	}
	if (close(fd) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static uint8_t *read_whole_file(const char *path, size_t max_bytes, size_t *out_len) {
	int fd = open(path, O_RDONLY);
	if (fd < 0) return NULL;
	struct stat sb;
	if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0 || (uint64_t)sb.st_size > max_bytes) {
		close(fd);
		return NULL;
	}
	size_t sz = (size_t)sb.st_size;
	uint8_t *buf = malloc(sz + 1);
	if (!buf) {
		close(fd);
		return NULL;
	}
	size_t off = 0;
	while (off < sz) {
		ssize_t r = read(fd, buf + off, sz - off);
		if (r < 0) {
			if (errno == EINTR) continue;
			free(buf);
			close(fd);
			return NULL;
		}
		if (r == 0) break;
		off += (size_t)r;
	}
	close(fd);
	buf[off] = '\0';
	if (out_len) *out_len = off;
	return buf;
}

// ---- Base64 decode ----------------------------------------------------------------------------

static int b64_val(unsigned char c) {
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

static uint8_t *base64_decode_alloc(const char *in, size_t len, size_t *out_len) {
	size_t cap = (len / 4 + 1) * 3 + 1;
	uint8_t *out = malloc(cap);
	if (!out) return NULL;
	size_t n = 0;
	int buf = 0;
	int bits = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)in[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
		if (c == '=') break;
		int v = b64_val(c);
		if (v < 0) {
			free(out);
			return NULL;
		}
		buf = (buf << 6) | v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			out[n++] = (uint8_t)((buf >> bits) & 0xff);
		}
	}
	if (out_len) *out_len = n;
	return out;
}

// ---- Package canonicalization & validation ----------------------------------------------------

static inline int is_valid_pkg_char(char c) {
	static const uint8_t LUT[256] = {
	    ['-'] = 1, ['.'] = 1, ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
	    ['8'] = 1, ['9'] = 1, ['_'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1,
	    ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1,
	    ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
	};
	return LUT[(unsigned char)c];
}

// Decode %2f/%2F and reject traversal, double-slash, control chars, or invalid characters.
static int canonicalize_pkg_name(const char *raw, size_t raw_len, char *out, size_t out_cap) {
	if (!raw || raw_len == 0 || out_cap < 4) return -1;
	size_t o = 0;
	for (size_t i = 0; i < raw_len; i++) {
		unsigned char c = (unsigned char)raw[i];
		if (c < 0x20 || c == 0x7f || c == '\\') return -1;
		if (c == '%') {
			if (i + 2 >= raw_len) return -1;
			int hi = hex_val(raw[i + 1]);
			int lo = hex_val(raw[i + 2]);
			if (hi < 0 || lo < 0) return -1;
			unsigned char dec = (unsigned char)((hi << 4) | lo);
			if (dec == '/') {
				c = '/';
				i += 2;
			} else if (dec == '.') {
				// Reject encoded dots to prevent %2e%2e traversal smuggling.
				return -1;
			} else {
				return -1;
			}
		}
		if (o + 1 >= out_cap) return -1;
		out[o++] = (char)c;
	}
	out[o] = '\0';
	if (o == 0 || o > NPM_MAX_PKG_LEN) return -1;
	if (out[0] == '/' || out[o - 1] == '/') return -1;
	if (strstr(out, "//") != NULL) return -1;
	if (strstr(out, "..") != NULL) return -1;

	if (out[0] == '@') {
		const char *slash = strchr(out, '/');
		if (!slash || slash == out + 1 || slash[1] == '\0') return -1;
		if (strchr(slash + 1, '/') != NULL) return -1;
		for (const char *p = out + 1; p < slash; p++) {
			if (!is_valid_pkg_char(*p)) return -1;
		}
		for (const char *p = slash + 1; *p; p++) {
			if (!is_valid_pkg_char(*p)) return -1;
		}
		if (strcmp(out + 1, ".") == 0 || strcmp(slash + 1, ".") == 0) return -1;
		if (slash[-1] == '.' || out[o - 1] == '.') return -1;
	} else {
		if (strchr(out, '/') != NULL) return -1;
		if (strcmp(out, ".") == 0 || out[o - 1] == '.') return -1;
		for (const char *p = out; *p; p++) {
			if (!is_valid_pkg_char(*p)) return -1;
		}
	}
	return 0;
}

static int safe_pkg_filename(const char *pkg, char *out, size_t cap) {
	size_t o = 0;
	for (const char *p = pkg; *p; p++) {
		if (*p == '/') {
			if (o + 3 >= cap) return -1;
			out[o++] = '%';
			out[o++] = '2';
			out[o++] = 'f';
		} else {
			if (o + 1 >= cap) return -1;
			out[o++] = *p;
		}
	}
	out[o] = '\0';
	return 0;
}

static int meta_path_for(const npm_state *st, const char *pkg, char *out, size_t cap) {
	char safe[NPM_MAX_PKG_LEN * 3 + 1];
	if (safe_pkg_filename(pkg, safe, sizeof(safe)) != 0) return -1;
	size_t dlen = strlen(st->meta_dir);
	size_t slen = strlen(safe);
	if (dlen + 1 + slen + 5 >= cap) return -1;
	memcpy(out, st->meta_dir, dlen);
	out[dlen] = '/';
	memcpy(out + dlen + 1, safe, slen);
	memcpy(out + dlen + 1 + slen, ".json", 6);
	return 0;
}

static int cas_path_for(const npm_state *st, const char *hex128, const char *ext, char *out, size_t cap) {
	if (!is_lower_hex_str(hex128, 128)) return -1;
	const char *e = ext ? ext : ".tgz";
	size_t dlen = strlen(st->cas_dir);
	size_t elen = strlen(e);
	if (dlen + 7 + 128 + elen >= cap) return -1;
	char *p = out;
	memcpy(p, st->cas_dir, dlen);
	p += dlen;
	*p++ = '/';
	*p++ = hex128[0];
	*p++ = hex128[1];
	*p++ = '/';
	*p++ = hex128[2];
	*p++ = hex128[3];
	*p++ = '/';
	memcpy(p, hex128, 128);
	p += 128;
	memcpy(p, e, elen + 1);
	return 0;
}

static int cas_mkdir_for(const npm_state *st, const char *hex128) {
	char dir[PATH_MAX];
	int n = snprintf(dir, sizeof(dir), "%s/%c%c/%c%c", st->cas_dir, hex128[0], hex128[1], hex128[2], hex128[3]);
	if (n <= 0 || (size_t)n >= sizeof(dir)) return -1;
	return mkdir_p(dir);
}

static void compute_sri_sha512(const uint8_t *data, size_t len, char hex_out[129], char sri_out[128]) {
	uint8_t digest[HW_SHA512_LEN];
	hw_sha512(data, len, digest);
	bytes_to_hex(digest, HW_SHA512_LEN, hex_out);
	char b64[HW_BASE64_LEN(HW_SHA512_LEN)];
	hw_base64_encode(digest, HW_SHA512_LEN, b64, sizeof(b64));
	snprintf(sri_out, 128, "sha512-%s", b64);
}

// ---- Minimal JSON helpers ---------------------------------------------------------------------

static const char *json_skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *json_skip_string(const char *p, const char *end) {
	if (p >= end || *p != '"') return NULL;
	p++;
	while (p < end) {
		if (*p == '\\') {
			p += 2;
			continue;
		}
		if (*p == '"') return p + 1;
		p++;
	}
	return NULL;
}

static const char *json_skip_value(const char *p, const char *end) {
	p = json_skip_ws(p, end);
	if (p >= end) return NULL;
	if (*p == '"') return json_skip_string(p, end);
	if (*p == '{' || *p == '[') {
		char stack[64];
		int sp = 0;
		stack[sp++] = (*p == '{') ? '}' : ']';
		p++;
		while (p < end && sp > 0) {
			if (*p == '"') {
				p = json_skip_string(p, end);
				if (!p) return NULL;
				continue;
			}
			if (*p == '{') {
				if (sp >= (int)sizeof(stack)) return NULL;
				stack[sp++] = '}';
			} else if (*p == '[') {
				if (sp >= (int)sizeof(stack)) return NULL;
				stack[sp++] = ']';
			} else if (*p == '}' || *p == ']') {
				if (stack[sp - 1] != *p) return NULL;
				sp--;
			}
			p++;
		}
		return sp == 0 ? p : NULL;
	}
	while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
	return p;
}

// Find key in a JSON object slice [obj, obj_end). Returns pointer to value start.
static const char *json_obj_get(const char *obj, const char *obj_end, const char *key, const char **val_end_out) {
	const char *p = json_skip_ws(obj, obj_end);
	if (p >= obj_end || *p != '{') return NULL;
	p++;
	size_t klen = strlen(key);
	while (p < obj_end) {
		p = json_skip_ws(p, obj_end);
		if (p >= obj_end || *p == '}') return NULL;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') return NULL;
		const char *kstart = p + 1;
		const char *kend_q = json_skip_string(p, obj_end);
		if (!kend_q) return NULL;
		size_t cur_klen = (size_t)((kend_q - 1) - kstart);
		p = json_skip_ws(kend_q, obj_end);
		if (p >= obj_end || *p != ':') return NULL;
		p = json_skip_ws(p + 1, obj_end);
		const char *vend = json_skip_value(p, obj_end);
		if (!vend) return NULL;
		if (cur_klen == klen && memcmp(kstart, key, klen) == 0) {
			if (val_end_out) *val_end_out = vend;
			return p;
		}
		p = vend;
	}
	return NULL;
}

// Decode a JSON string literal [s, send) into out (NUL-terminated).
static int json_decode_str(const char *s, const char *send, char *out, size_t cap) {
	if (!s || s >= send || *s != '"' || cap == 0) return -1;
	const char *p = s + 1;
	const char *lim = send - 1;
	if (lim < p || *lim != '"') return -1;
	size_t o = 0;
	while (p < lim) {
		char c = *p++;
		if (c == '\\' && p < lim) {
			char esc = *p++;
			if (esc == 'n') {
				c = '\n';
			} else if (esc == 'r') {
				c = '\r';
			} else if (esc == 't') {
				c = '\t';
			} else {
				c = esc;
			}
		}
		if (o + 1 >= cap) return -1;
		out[o++] = c;
	}
	out[o] = '\0';
	return 0;
}

static int json_obj_get_str(const char *obj, const char *obj_end, const char *key, char *out, size_t cap) {
	const char *ve = NULL;
	const char *v = json_obj_get(obj, obj_end, key, &ve);
	if (!v || v >= ve || *v != '"') return -1;
	return json_decode_str(v, ve, out, cap);
}

static int json_obj_get_i64(const char *obj, const char *obj_end, const char *key, int64_t *out) {
	const char *ve = NULL;
	const char *v = json_obj_get(obj, obj_end, key, &ve);
	if (!v || v >= ve) return -1;
	char num[64];
	size_t n = (size_t)(ve - v);
	if (n == 0 || n >= sizeof(num)) return -1;
	memcpy(num, v, n);
	num[n] = '\0';
	char *endp = NULL;
	long long lv = strtoll(num, &endp, 10);
	if (endp == num) return -1;
	*out = (int64_t)lv;
	return 0;
}

typedef int (*json_iter_cb)(const char *key, const char *val, const char *val_end, void *ud);

static int json_obj_foreach(const char *obj, const char *obj_end, json_iter_cb cb, void *ud) {
	const char *p = json_skip_ws(obj, obj_end);
	if (p >= obj_end || *p != '{') return -1;
	p++;
	char key[256];
	while (p < obj_end) {
		p = json_skip_ws(p, obj_end);
		if (p >= obj_end || *p == '}') return 0;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') return -1;
		const char *kq = json_skip_string(p, obj_end);
		if (!kq) return -1;
		if (json_decode_str(p, kq, key, sizeof(key)) != 0) return -1;
		p = json_skip_ws(kq, obj_end);
		if (p >= obj_end || *p != ':') return -1;
		p = json_skip_ws(p + 1, obj_end);
		const char *ve = json_skip_value(p, obj_end);
		if (!ve) return -1;
		int r = cb(key, p, ve, ud);
		if (r != 0) return r;
		p = ve;
	}
	return 0;
}

// ---- Glob matching & RBAC ---------------------------------------------------------------------

static int glob_match(const char *pat, const char *str) {
	const char *p = pat;
	const char *s = str;
	const char *star = NULL;
	const char *ss = NULL;
	while (*s) {
		if (*p == '*') {
			star = p++;
			ss = s;
		} else if (*p == *s) {
			p++;
			s++;
		} else if (star) {
			p = star + 1;
			s = ++ss;
		} else {
			return 0;
		}
	}
	while (*p == '*') p++;
	return *p == '\0';
}

static int scope_allows(const char *scopes_csv, const char *pkg) {
	if (!scopes_csv || !scopes_csv[0] || !pkg || !pkg[0]) return 0;
	const char *p = scopes_csv;
	while (*p) {
		while (*p == ' ' || *p == ',') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',') p++;
		size_t n = (size_t)(p - start);
		while (n > 0 && start[n - 1] == ' ') n--;
		if (n > 0 && n < 256) {
			char pat[256];
			memcpy(pat, start, n);
			pat[n] = '\0';
			if (strcmp(pat, "*") == 0) return 1;
			if (glob_match(pat, pkg)) return 1;
		}
	}
	return 0;
}

static int scopes_is_admin(const char *scopes_csv) {
	if (!scopes_csv) return 0;
	const char *p = scopes_csv;
	while (*p) {
		while (*p == ' ' || *p == ',') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',') p++;
		size_t n = (size_t)(p - start);
		while (n > 0 && start[n - 1] == ' ') n--;
		if (n == 1 && start[0] == '*') return 1;
	}
	return 0;
}

static void acl_reload_locked(npm_state *st) {
	struct stat sb;
	if (stat(st->acl_path, &sb) != 0) {
		st->acl_count = 0;
		st->acl_loaded = 1;
		return;
	}
	if (st->acl_loaded && sb.st_mtime == st->acl_mtime && sb.st_size == st->acl_size) return;

	size_t len = 0;
	uint8_t *raw = read_whole_file(st->acl_path, 1024u * 1024u, &len);
	if (!raw) return;

	st->acl_count = 0;
	st->pubkey_count = 0;
	char *line = (char *)raw;
	while (line && *line) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		while (*line == ' ' || *line == '\t' || *line == '\r') line++;
		if (*line && *line != '#') {
			if (strncmp(line, "pubkey ", 7) == 0 && st->pubkey_count < NPM_MAX_PUBKEYS) {
				char kid[64], phex[128];
				if (sscanf(line + 7, "%63s %127s", kid, phex) == 2) {
					npm_pubkey_entry *pk = &st->pubkeys[st->pubkey_count];
					if (hex_to_bytes(phex, pk->pub, 32) == 0) {
						copy_str(pk->key_id, sizeof(pk->key_id), kid);
						st->pubkey_count++;
					}
				}
			} else if (st->acl_count < NPM_MAX_ACL) {
				char hex[128], user[64], dev[64], kid[64], scopes[512];
				int revoked = 0;
				int parsed = sscanf(line, "%127s %63s %63s %63s %511s %d", hex, user, dev, kid, scopes, &revoked);
				if (parsed >= 5) {
					npm_acl_entry *e = &st->acl[st->acl_count];
					memset(e, 0, sizeof(*e));
					if (hex_to_bytes(hex, e->sha256, HW_SHA256_LEN) == 0) {
						copy_str(e->user, sizeof(e->user), user);
						copy_str(e->device, sizeof(e->device), dev);
						copy_str(e->key_id, sizeof(e->key_id), kid);
						copy_str(e->scopes, sizeof(e->scopes), scopes);
						e->revoked = (parsed >= 6 && revoked != 0) ? 1 : 0;
						st->acl_count++;
					}
				}
			}
		}
		line = nl ? nl + 1 : NULL;
	}
	free(raw);
	st->acl_mtime = sb.st_mtime;
	st->acl_size = sb.st_size;
	st->acl_loaded = 1;
}

static int authenticate_req(npm_state *st, const hw_app_http_req *req, npm_identity *out) {
	memset(out, 0, sizeof(*out));
	const char *auth = get_header(req, "Authorization");
	if (!auth) return 0;
	while (*auth == ' ' || *auth == '\t') auth++;
	if (strncasecmp(auth, "Bearer ", 7) != 0) return 0;
	const char *tok = auth + 7;
	while (*tok == ' ' || *tok == '\t') tok++;
	size_t tlen = strlen(tok);
	while (tlen > 0 && (tok[tlen - 1] == ' ' || tok[tlen - 1] == '\t' || tok[tlen - 1] == '\r')) tlen--;
	if (tlen == 0) return 0;

	uint8_t digest[HW_SHA256_LEN];
	hw_sha256(tok, tlen, digest);

	int found = 0;
	npm_identity best;
	memset(&best, 0, sizeof(best));

	pthread_mutex_lock(&st->mu);
	acl_reload_locked(st);
	for (size_t i = 0; i < st->acl_count; i++) {
		const npm_acl_entry *e = &st->acl[i];
		int eq = hw_ct_equal(digest, e->sha256, HW_SHA256_LEN);
		if (eq && !e->revoked && !found) {
			best.authenticated = 1;
			copy_str(best.user, sizeof(best.user), e->user);
			copy_str(best.device, sizeof(best.device), e->device);
			copy_str(best.key_id, sizeof(best.key_id), e->key_id);
			copy_str(best.scopes, sizeof(best.scopes), e->scopes);
			best.is_admin = scopes_is_admin(e->scopes);
			found = 1;
		}
	}
	pthread_mutex_unlock(&st->mu);

	// Optional bootstrap env token: HW_NPM_TOKEN -> vida devbox bootstrap *
	const char *env_tok = getenv("HW_NPM_TOKEN");
	if (env_tok && env_tok[0]) {
		uint8_t edig[HW_SHA256_LEN];
		hw_sha256(env_tok, strlen(env_tok), edig);
		if (hw_ct_equal(digest, edig, HW_SHA256_LEN) && !found) {
			best.authenticated = 1;
			copy_str(best.user, sizeof(best.user), "vida");
			copy_str(best.device, sizeof(best.device), "devbox");
			copy_str(best.key_id, sizeof(best.key_id), "bootstrap");
			copy_str(best.scopes, sizeof(best.scopes), "*");
			best.is_admin = 1;
			found = 1;
		}
	}

	if (found) {
		*out = best;
		return 1;
	}
	return 0;
}

static void audit_log(npm_state *st, const npm_identity *id, const char *action, const char *pkg, const char *sha512,
                      int status, const char *ip) {
	npm_buf b;
	nb_init(&b);
	char num[32];
	nb_puts(&b, "{\"ts\":");
	snprintf(num, sizeof(num), "%lld", (long long)time(NULL));
	nb_puts(&b, num);
	nb_puts(&b, ",\"user\":");
	nb_json_str(&b, (id && id->authenticated) ? id->user : "anon");
	nb_puts(&b, ",\"device\":");
	nb_json_str(&b, (id && id->authenticated) ? id->device : "none");
	nb_puts(&b, ",\"key_id\":");
	nb_json_str(&b, (id && id->authenticated) ? id->key_id : "none");
	nb_puts(&b, ",\"action\":");
	nb_json_str(&b, action ? action : "");
	nb_puts(&b, ",\"pkg\":");
	nb_json_str(&b, pkg ? pkg : "");
	nb_puts(&b, ",\"sha512\":");
	nb_json_str(&b, sha512 ? sha512 : "");
	nb_puts(&b, ",\"status\":");
	snprintf(num, sizeof(num), "%d", status);
	nb_puts(&b, num);
	nb_puts(&b, ",\"ip\":");
	nb_json_str(&b, ip ? ip : "");
	nb_puts(&b, "}\n");

	pthread_mutex_lock(&st->mu);
	int fd = open(st->audit_path, O_WRONLY | O_CREAT | O_APPEND, 0640);
	if (fd >= 0) {
		const char *p = b.data;
		size_t left = b.len;
		while (left > 0) {
			ssize_t w = write(fd, p, left);
			if (w < 0) {
				if (errno == EINTR) continue;
				break;
			}
			p += (size_t)w;
			left -= (size_t)w;
		}
		close(fd);
	}
	pthread_mutex_unlock(&st->mu);
	nb_free(&b);
}

// ---- Packument rewriting & helpers ------------------------------------------------------------

static void base_origin_for(const hw_app_http_req *req, char *out, size_t cap) {
	if (req && req->host && req->host[0] && !strchr(req->host, '/') && !strchr(req->host, ' ') &&
	    !strchr(req->host, '\r') && !strchr(req->host, '\n')) {
		snprintf(out, cap, "https://%s", req->host);
		return;
	}
	copy_str(out, cap, NPM_DEFAULT_ORIGIN);
}

static int record_cas_pkg(npm_state *st, const char *hex128, const char *pkg) {
	char ppath[PATH_MAX];
	if (cas_path_for(st, hex128, ".pkg", ppath, sizeof(ppath)) != 0) return -1;
	size_t len = 0;
	uint8_t *existing = read_whole_file(ppath, 64u * 1024u, &len);
	npm_buf b;
	nb_init(&b);
	size_t pkg_len = strlen(pkg);
	if (existing) {
		const char *cur = (const char *)existing;
		while (*cur) {
			const char *nl = strchr(cur, '\n');
			size_t ln = nl ? (size_t)(nl - cur) : strlen(cur);
			if (ln == pkg_len && memcmp(cur, pkg, ln) == 0) {
				free(existing);
				nb_free(&b);
				return 0;
			}
			cur = nl ? nl + 1 : cur + ln;
		}
		nb_append(&b, existing, len);
		if (len > 0 && existing[len - 1] != '\n') nb_putc(&b, '\n');
		free(existing);
	}
	nb_puts(&b, pkg);
	nb_putc(&b, '\n');
	int r = atomic_write_file(st, ppath, b.data, b.len);
	nb_free(&b);
	return r;
}

static int cas_pkg_allowed(npm_state *st, const char *hex128, const npm_identity *id) {
	if (id->is_admin) return 1;
	char ppath[PATH_MAX];
	if (cas_path_for(st, hex128, ".pkg", ppath, sizeof(ppath)) != 0) return 0;
	size_t len = 0;
	uint8_t *data = read_whole_file(ppath, 64u * 1024u, &len);
	if (!data) return 0;
	int allowed = 0;
	char *cur = (char *)data;
	while (cur && *cur) {
		char *nl = strchr(cur, '\n');
		if (nl) *nl = '\0';
		if (*cur && scope_allows(id->scopes, cur)) {
			allowed = 1;
			break;
		}
		cur = nl ? nl + 1 : NULL;
	}
	free(data);
	return allowed;
}

typedef struct ver_rewrite_ctx {
	npm_buf *out;
	const char *origin;
	int is_public;
	int abbrev;
	int count;
} ver_rewrite_ctx;

static int append_version_rewritten(npm_buf *out, const char *vobj, const char *vend, const char *origin, int is_public,
                                    int abbrev) {
	char name[NPM_MAX_PKG_LEN + 1] = "";
	char version[128] = "";
	char desc[512] = "";
	char shasum[64] = "";
	char integrity[160] = "";
	char sha512[140] = "";
	int64_t size_val = 0;

	json_obj_get_str(vobj, vend, "name", name, sizeof(name));
	json_obj_get_str(vobj, vend, "version", version, sizeof(version));
	json_obj_get_str(vobj, vend, "description", desc, sizeof(desc));

	const char *dend = NULL;
	const char *dobj = json_obj_get(vobj, vend, "dist", &dend);
	if (dobj) {
		json_obj_get_str(dobj, dend, "shasum", shasum, sizeof(shasum));
		json_obj_get_str(dobj, dend, "integrity", integrity, sizeof(integrity));
		json_obj_get_str(dobj, dend, "sha512", sha512, sizeof(sha512));
		json_obj_get_i64(dobj, dend, "size", &size_val);
	}

	nb_puts(out, "{\"name\":");
	nb_json_str(out, name);
	nb_puts(out, ",\"version\":");
	nb_json_str(out, version);
	if (!abbrev && desc[0]) {
		nb_puts(out, ",\"description\":");
		nb_json_str(out, desc);
	}
	nb_puts(out, ",\"dist\":{\"shasum\":");
	nb_json_str(out, shasum);
	nb_puts(out, ",\"integrity\":");
	nb_json_str(out, integrity);
	nb_puts(out, ",\"tarball\":");
	if (is_lower_hex_str(sha512, 128)) {
		char tb[512];
		snprintf(tb, sizeof(tb), "%s/%ssha512/%c%c/%c%c/%s.tgz", origin, is_public ? "" : "_private/", sha512[0],
		         sha512[1], sha512[2], sha512[3], sha512);
		nb_json_str(out, tb);
	} else {
		nb_json_str(out, "");
	}
	char snum[32];
	snprintf(snum, sizeof(snum), "%lld", (long long)size_val);
	nb_puts(out, ",\"size\":");
	nb_puts(out, snum);
	nb_puts(out, "}}");
	return 0;
}

static int iter_rewrite_version(const char *key, const char *val, const char *vend, void *ud) {
	ver_rewrite_ctx *ctx = (ver_rewrite_ctx *)ud;
	if (ctx->count > 0) nb_putc(ctx->out, ',');
	nb_json_str(ctx->out, key);
	nb_putc(ctx->out, ':');
	append_version_rewritten(ctx->out, val, vend, ctx->origin, ctx->is_public, ctx->abbrev);
	ctx->count++;
	return 0;
}

static int build_packument_json(const uint8_t *raw, size_t len, const char *origin, int abbrev, npm_buf *out) {
	const char *s = (const char *)raw;
	const char *end = s + len;
	char name[NPM_MAX_PKG_LEN + 1] = "";
	char vis[32] = "private";
	json_obj_get_str(s, end, "name", name, sizeof(name));
	json_obj_get_str(s, end, "visibility", vis, sizeof(vis));
	int is_public = (strcmp(vis, "public") == 0);

	const char *dt_end = NULL;
	const char *dt = json_obj_get(s, end, "dist-tags", &dt_end);
	const char *v_end = NULL;
	const char *vers = json_obj_get(s, end, "versions", &v_end);
	const char *t_end = NULL;
	const char *times = json_obj_get(s, end, "time", &t_end);

	nb_puts(out, "{\"name\":");
	nb_json_str(out, name);
	nb_puts(out, ",\"visibility\":");
	nb_json_str(out, is_public ? "public" : "private");
	nb_puts(out, ",\"dist-tags\":");
	if (dt && dt_end > dt) {
		nb_append(out, dt, (size_t)(dt_end - dt));
	} else {
		nb_puts(out, "{}");
	}
	if (!abbrev && times && t_end > times) {
		nb_puts(out, ",\"time\":");
		nb_append(out, times, (size_t)(t_end - times));
	}
	nb_puts(out, ",\"versions\":{");
	if (vers && v_end > vers) {
		ver_rewrite_ctx ctx = {out, origin, is_public, abbrev, 0};
		json_obj_foreach(vers, v_end, iter_rewrite_version, &ctx);
	}
	nb_puts(out, "}}");
	return 0;
}

typedef struct copy_kv_ctx {
	npm_buf *out;
	const char *skip_key;
	int count;
} copy_kv_ctx;

static int iter_copy_kv(const char *key, const char *val, const char *vend, void *ud) {
	copy_kv_ctx *ctx = (copy_kv_ctx *)ud;
	if (ctx->skip_key && strcmp(key, ctx->skip_key) == 0) return 0;
	if (ctx->count > 0) nb_putc(ctx->out, ',');
	nb_json_str(ctx->out, key);
	nb_putc(ctx->out, ':');
	nb_append(ctx->out, val, (size_t)(vend - val));
	ctx->count++;
	return 0;
}

static int lookup_sign_pubkey(npm_state *st, const char *key_id, uint8_t out_pub[32]) {
	int found = 0;
	pthread_mutex_lock(&st->mu);
	acl_reload_locked(st);
	for (size_t i = 0; i < st->pubkey_count; i++) {
		if (strcmp(st->pubkeys[i].key_id, key_id) == 0) {
			memcpy(out_pub, st->pubkeys[i].pub, 32);
			found = 1;
			break;
		}
	}
	pthread_mutex_unlock(&st->mu);
	if (found) return 1;
	const char *env_pk = getenv("HW_NPM_SIGN_PUBKEY");
	if (env_pk && hex_to_bytes(env_pk, out_pub, 32) == 0) return 1;
	return 0;
}

static int save_packument_merge(npm_state *st, const char *pkg, const char *visibility, const char *version,
                                const char *tag, const char *description, const char *shasum, const char *integrity,
                                const char *sha512_hex, size_t tb_size, int64_t now_sec, int verified,
                                const char *signer_key_id, const char *tree_sha512) {
	char mpath[PATH_MAX];
	if (meta_path_for(st, pkg, mpath, sizeof(mpath)) != 0) return -1;

	size_t olen = 0;
	uint8_t *old = read_whole_file(mpath, NPM_MAX_META_SIZE, &olen);
	const char *os = old ? (const char *)old : NULL;
	const char *oend = old ? (const char *)old + olen : NULL;

	const char *dt_end = NULL;
	const char *dt = os ? json_obj_get(os, oend, "dist-tags", &dt_end) : NULL;
	const char *v_end = NULL;
	const char *vers = os ? json_obj_get(os, oend, "versions", &v_end) : NULL;
	const char *t_end = NULL;
	const char *times = os ? json_obj_get(os, oend, "time", &t_end) : NULL;

	// Immutable version overwrite protection (409)
	if (vers && version && version[0]) {
		const char *ev_end = NULL;
		if (json_obj_get(vers, v_end, version, &ev_end) != NULL) {
			free(old);
			return -409;
		}
	}

	// Refuse downgrading a verified package to unsigned (422)
	if (os) {
		const char *pve = NULL;
		const char *pvv = json_obj_get(os, oend, "verified", &pve);
		if (pvv && (size_t)(pve - pvv) == 4 && memcmp(pvv, "true", 4) == 0 && !verified) {
			free(old);
			return -422;
		}
	}

	int is_public = (visibility && strcmp(visibility, "public") == 0);
	npm_buf out;
	nb_init(&out);
	nb_puts(&out, "{\"name\":");
	nb_json_str(&out, pkg);
	nb_puts(&out, ",\"visibility\":");
	nb_json_str(&out, is_public ? "public" : "private");
	nb_puts(&out, verified ? ",\"verified\":true" : ",\"verified\":false");
	if (verified && signer_key_id && signer_key_id[0]) {
		nb_puts(&out, ",\"signerKeyId\":");
		nb_json_str(&out, signer_key_id);
	}
	if (verified && tree_sha512 && tree_sha512[0]) {
		nb_puts(&out, ",\"filesTreeSha512\":");
		nb_json_str(&out, tree_sha512);
	}

	nb_puts(&out, ",\"dist-tags\":{");
	copy_kv_ctx dctx = {&out, tag, 0};
	if (dt && dt_end > dt) json_obj_foreach(dt, dt_end, iter_copy_kv, &dctx);
	if (tag && tag[0]) {
		if (dctx.count > 0) nb_putc(&out, ',');
		nb_json_str(&out, tag);
		nb_putc(&out, ':');
		nb_json_str(&out, version);
	}
	nb_putc(&out, '}');

	char num[32];
	nb_puts(&out, ",\"time\":{");
	copy_kv_ctx tctx = {&out, version, 0};
	if (times && t_end > times) json_obj_foreach(times, t_end, iter_copy_kv, &tctx);
	if (tctx.count > 0) nb_putc(&out, ',');
	nb_json_str(&out, version);
	snprintf(num, sizeof(num), ":%lld}", (long long)now_sec);
	nb_puts(&out, num);

	nb_puts(&out, ",\"versions\":{");
	copy_kv_ctx vctx = {&out, version, 0};
	if (vers && v_end > vers) json_obj_foreach(vers, v_end, iter_copy_kv, &vctx);
	if (vctx.count > 0) nb_putc(&out, ',');
	nb_json_str(&out, version);
	nb_puts(&out, ":{\"name\":");
	nb_json_str(&out, pkg);
	nb_puts(&out, ",\"version\":");
	nb_json_str(&out, version);
	if (description && description[0]) {
		nb_puts(&out, ",\"description\":");
		nb_json_str(&out, description);
	}
	nb_puts(&out, ",\"dist\":{\"shasum\":");
	nb_json_str(&out, shasum);
	nb_puts(&out, ",\"integrity\":");
	nb_json_str(&out, integrity);
	nb_puts(&out, ",\"sha512\":");
	nb_json_str(&out, sha512_hex);
	nb_puts(&out, ",\"size\":");
	snprintf(num, sizeof(num), "%zu", tb_size);
	nb_puts(&out, num);
	nb_puts(&out, "}}}");
	nb_putc(&out, '}');

	int r = atomic_write_file(st, mpath, out.data, out.len);
	nb_free(&out);
	free(old);
	return r;
}

static int update_dist_tag(npm_state *st, const char *pkg, const char *tag, const char *ver_or_null) {
	char mpath[PATH_MAX];
	if (meta_path_for(st, pkg, mpath, sizeof(mpath)) != 0) return -1;
	size_t olen = 0;
	uint8_t *old = read_whole_file(mpath, NPM_MAX_META_SIZE, &olen);
	if (!old) return -2;
	const char *os = (const char *)old;
	const char *oend = os + olen;

	char vis[32] = "private";
	json_obj_get_str(os, oend, "visibility", vis, sizeof(vis));
	const char *dt_end = NULL;
	const char *dt = json_obj_get(os, oend, "dist-tags", &dt_end);
	const char *v_end = NULL;
	const char *vers = json_obj_get(os, oend, "versions", &v_end);
	const char *t_end = NULL;
	const char *times = json_obj_get(os, oend, "time", &t_end);

	npm_buf out;
	nb_init(&out);
	nb_puts(&out, "{\"name\":");
	nb_json_str(&out, pkg);
	nb_puts(&out, ",\"visibility\":");
	nb_json_str(&out, vis);
	nb_puts(&out, ",\"dist-tags\":{");
	copy_kv_ctx dctx = {&out, tag, 0};
	if (dt && dt_end > dt) json_obj_foreach(dt, dt_end, iter_copy_kv, &dctx);
	if (ver_or_null && ver_or_null[0]) {
		if (dctx.count > 0) nb_putc(&out, ',');
		nb_json_str(&out, tag);
		nb_putc(&out, ':');
		nb_json_str(&out, ver_or_null);
	}
	nb_putc(&out, '}');
	if (times && t_end > times) {
		nb_puts(&out, ",\"time\":");
		nb_append(&out, times, (size_t)(t_end - times));
	}
	if (vers && v_end > vers) {
		nb_puts(&out, ",\"versions\":");
		nb_append(&out, vers, (size_t)(v_end - vers));
	} else {
		nb_puts(&out, ",\"versions\":{}");
	}
	nb_putc(&out, '}');
	int r = atomic_write_file(st, mpath, out.data, out.len);
	nb_free(&out);
	free(old);
	return r;
}

// ---- Query parameter helper -------------------------------------------------------------------

static int query_get(const char *query, const char *key, char *out, size_t cap) {
	if (!query || !key || cap == 0) return -1;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t plen = amp ? (size_t)(amp - p) : strlen(p);
		if (plen > klen && memcmp(p, key, klen) == 0 && p[klen] == '=') {
			const char *v = p + klen + 1;
			size_t vlen = plen - klen - 1;
			if (vlen >= cap) vlen = cap - 1;
			memcpy(out, v, vlen);
			out[vlen] = '\0';
			return 0;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return -1;
}

// ---- HTTP handlers ----------------------------------------------------------------------------

static int serve_tarball(npm_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *rel,
                         int is_private, const npm_identity *id) {
	// rel is "<aa>/<bb>/<hex128>.tgz"
	char aa[4], bb[4], hex[132];
	if (strlen(rel) != 2 + 1 + 2 + 1 + 128 + 4) return resp_err(resp, 404, "not found");
	if (rel[2] != '/' || rel[5] != '/' || strcmp(rel + 134, ".tgz") != 0) return resp_err(resp, 404, "not found");
	memcpy(aa, rel, 2);
	aa[2] = '\0';
	memcpy(bb, rel + 3, 2);
	bb[2] = '\0';
	memcpy(hex, rel + 6, 128);
	hex[128] = '\0';
	if (!is_lower_hex_str(aa, 2) || !is_lower_hex_str(bb, 2) || !is_lower_hex_str(hex, 128)) {
		return resp_err(resp, 404, "not found");
	}
	if (hex[0] != aa[0] || hex[1] != aa[1] || hex[2] != bb[0] || hex[3] != bb[1]) {
		return resp_err(resp, 404, "not found");
	}

	if (is_private) {
		if (!id->authenticated) return resp_err(resp, 401, "authentication required");
		if (!cas_pkg_allowed(st, hex, id)) {
			audit_log(st, id, "private-GET", "", hex, 403, req->client_ip);
			return resp_err(resp, 403, "forbidden");
		}
	} else {
		char pub_path[PATH_MAX];
		if (cas_path_for(st, hex, ".pub", pub_path, sizeof(pub_path)) != 0 || access(pub_path, F_OK) != 0) {
			return resp_err(resp, 404, "not found");
		}
	}

	char tgz_path[PATH_MAX];
	if (cas_path_for(st, hex, ".tgz", tgz_path, sizeof(tgz_path)) != 0) return resp_err(resp, 404, "not found");
	int fd = open(tgz_path, O_RDONLY);
	if (fd < 0) return resp_err(resp, 404, "not found");
	struct stat sb;
	if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0) {
		close(fd);
		return resp_err(resp, 404, "not found");
	}
	uint64_t total = (uint64_t)sb.st_size;
	uint64_t start = 0;
	uint64_t end = total > 0 ? total - 1 : 0;
	int is_range = 0;

	const char *rhdr = get_header(req, "Range");
	if (rhdr && strncmp(rhdr, "bytes=", 6) == 0 && total > 0) {
		const char *spec = rhdr + 6;
		const char *dash = strchr(spec, '-');
		if (dash) {
			char s1[32], s2[32];
			size_t l1 = (size_t)(dash - spec);
			size_t l2 = strlen(dash + 1);
			if (l1 < sizeof(s1) && l2 < sizeof(s2)) {
				memcpy(s1, spec, l1);
				s1[l1] = '\0';
				memcpy(s2, dash + 1, l2);
				s2[l2] = '\0';
				if (s1[0] == '\0' && s2[0] != '\0') {
					uint64_t suf = strtoull(s2, NULL, 10);
					if (suf > 0) {
						start = suf >= total ? 0 : total - suf;
						end = total - 1;
						is_range = 1;
					}
				} else if (s1[0] != '\0') {
					start = strtoull(s1, NULL, 10);
					end = s2[0] ? strtoull(s2, NULL, 10) : total - 1;
					if (start >= total || end < start) {
						close(fd);
						char cr[96];
						snprintf(cr, sizeof(cr), "Content-Range: bytes */%llu", (unsigned long long)total);
						resp_add_header(resp, cr);
						return resp_err(resp, 416, "range not satisfiable");
					}
					if (end >= total) end = total - 1;
					is_range = 1;
				}
			}
		}
	}

	uint64_t send_len = total > 0 ? (end - start + 1) : 0;
	if (is_range && start > 0) {
		if (lseek(fd, (off_t)start, SEEK_SET) < 0) {
			close(fd);
			return resp_err(resp, 500, "seek failed");
		}
	}

	resp->status = is_range ? 206 : 200;
	copy_str(resp->content_type, sizeof(resp->content_type), "application/gzip");
	resp_add_header(resp, "Accept-Ranges: bytes");
	if (is_private) {
		resp_add_header(resp, "Cache-Control: private, no-store");
		resp_add_header(resp, "Vary: Authorization");
		audit_log(st, id, "private-GET", "", hex, resp->status, req->client_ip);
	} else {
		resp_add_header(resp, "Cache-Control: public, max-age=31536000, immutable");
	}
	if (is_range) {
		char cr[128];
		snprintf(cr, sizeof(cr), "Content-Range: bytes %llu-%llu/%llu", (unsigned long long)start,
		         (unsigned long long)end, (unsigned long long)total);
		resp_add_header(resp, cr);
	}
	resp->file_fd = fd;
	resp->file_size = send_len;
	resp->body = NULL;
	resp->body_len = 0;
	resp->body_cap = 0;
	return 1;
}

static int handle_catalog_or_browser(npm_state *st, const hw_app_http_req *req, hw_app_http_resp *resp,
                                     const npm_identity *id, int force_json) {
	const char *accept = get_header(req, "Accept");
	int want_json = force_json || (accept && strstr(accept, "application/json") != NULL);

	DIR *d = opendir(st->meta_dir);
	npm_buf out;
	nb_init(&out);
	if (want_json) {
		nb_puts(&out, "{\"packages\":[");
	} else {
		nb_puts(&out, "<!doctype html><html><head><meta charset=\"utf-8\"><title>pm.eli.gift</title>"
		              "<style>body{font-family:monospace;max-width:720px;margin:2em auto;padding:0 1em}"
		              "table{width:100%;border-collapse:collapse}td,th{text-align:left;padding:4px 8px;"
		              "border-bottom:1px solid #ddd}</style></head><body><h1>pm.eli.gift</h1>"
		              "<table><tr><th>Package</th><th>Latest</th><th>Visibility</th></tr>");
	}
	int count = 0;
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)) != NULL) {
			size_t nlen = strlen(de->d_name);
			if (nlen < 6 || strcmp(de->d_name + nlen - 5, ".json") != 0) continue;
			char fpath[PATH_MAX + 300];
			snprintf(fpath, sizeof(fpath), "%s/%s", st->meta_dir, de->d_name);
			size_t flen = 0;
			uint8_t *raw = read_whole_file(fpath, NPM_MAX_META_SIZE, &flen);
			if (!raw) continue;
			const char *s = (const char *)raw;
			const char *end = s + flen;
			char name[NPM_MAX_PKG_LEN + 1] = "";
			char vis[32] = "private";
			char latest[128] = "";
			char signer_kid[64] = "";
			int is_verified = 0;
			json_obj_get_str(s, end, "name", name, sizeof(name));
			json_obj_get_str(s, end, "visibility", vis, sizeof(vis));
			json_obj_get_str(s, end, "signerKeyId", signer_kid, sizeof(signer_kid));
			const char *vfe = NULL;
			const char *vfv = json_obj_get(s, end, "verified", &vfe);
			if (vfv && (size_t)(vfe - vfv) == 4 && memcmp(vfv, "true", 4) == 0) is_verified = 1;
			const char *dte = NULL;
			const char *dt = json_obj_get(s, end, "dist-tags", &dte);
			if (dt) json_obj_get_str(dt, dte, "latest", latest, sizeof(latest));
			free(raw);
			int is_pub = (strcmp(vis, "public") == 0);
			if (!is_pub && !(id->authenticated && scope_allows(id->scopes, name))) continue;
			if (want_json) {
				if (count > 0) nb_putc(&out, ',');
				nb_puts(&out, "{\"name\":");
				nb_json_str(&out, name);
				nb_puts(&out, ",\"latest\":");
				nb_json_str(&out, latest);
				nb_puts(&out, ",\"visibility\":");
				nb_json_str(&out, is_pub ? "public" : "private");
				nb_puts(&out, is_verified ? ",\"verified\":true" : ",\"verified\":false");
				if (signer_kid[0]) {
					nb_puts(&out, ",\"signerKeyId\":");
					nb_json_str(&out, signer_kid);
				}
				nb_putc(&out, '}');
			} else {
				nb_puts(&out, "<tr><td>");
				nb_html_esc(&out, name);
				if (is_verified) nb_puts(&out, " [VERIFIED]");
				nb_puts(&out, "</td><td>");
				nb_html_esc(&out, latest);
				nb_puts(&out, "</td><td>");
				nb_html_esc(&out, is_pub ? "public" : "private");
				nb_puts(&out, "</td></tr>");
			}
			count++;
		}
		closedir(d);
	}
	if (want_json) {
		nb_puts(&out, "]}");
		resp_set_json_buf(resp, 200, "application/json; charset=utf-8", &out);
	} else {
		nb_puts(&out, "</table></body></html>");
		resp_add_header(resp, "Referrer-Policy: no-referrer");
		resp_set_bytes(resp, 200, "text/html; charset=utf-8", out.data, out.len);
	}
	nb_free(&out);
	return 1;
}

static int handle_search(npm_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const npm_identity *id) {
	char text[128] = "";
	char size_s[16] = "";
	query_get(req->query, "text", text, sizeof(text));
	int max_size = 20;
	if (query_get(req->query, "size", size_s, sizeof(size_s)) == 0) {
		int v = atoi(size_s);
		if (v > 0 && v <= 250) max_size = v;
	}
	char origin[256];
	base_origin_for(req, origin, sizeof(origin));

	DIR *d = opendir(st->meta_dir);
	npm_buf out;
	nb_init(&out);
	nb_puts(&out, "{\"objects\":[");
	int total = 0;
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)) != NULL && total < max_size) {
			size_t nlen = strlen(de->d_name);
			if (nlen < 6 || strcmp(de->d_name + nlen - 5, ".json") != 0) continue;
			char fpath[PATH_MAX + 300];
			snprintf(fpath, sizeof(fpath), "%s/%s", st->meta_dir, de->d_name);
			size_t flen = 0;
			uint8_t *raw = read_whole_file(fpath, NPM_MAX_META_SIZE, &flen);
			if (!raw) continue;
			const char *s = (const char *)raw;
			const char *end = s + flen;
			char name[NPM_MAX_PKG_LEN + 1] = "";
			char vis[32] = "private";
			char latest[128] = "";
			char desc[512] = "";
			json_obj_get_str(s, end, "name", name, sizeof(name));
			json_obj_get_str(s, end, "visibility", vis, sizeof(vis));
			const char *dte = NULL;
			const char *dt = json_obj_get(s, end, "dist-tags", &dte);
			if (dt) json_obj_get_str(dt, dte, "latest", latest, sizeof(latest));
			if (latest[0]) {
				const char *ve = NULL;
				const char *vers = json_obj_get(s, end, "versions", &ve);
				if (vers) {
					const char *vve = NULL;
					const char *vobj = json_obj_get(vers, ve, latest, &vve);
					if (vobj) json_obj_get_str(vobj, vve, "description", desc, sizeof(desc));
				}
			}
			free(raw);
			int is_pub = (strcmp(vis, "public") == 0);
			if (!is_pub && !(id->authenticated && scope_allows(id->scopes, name))) continue;
			if (text[0] && strstr(name, text) == NULL && strstr(desc, text) == NULL) continue;
			if (total > 0) nb_putc(&out, ',');
			nb_puts(&out, "{\"package\":{\"name\":");
			nb_json_str(&out, name);
			nb_puts(&out, ",\"version\":");
			nb_json_str(&out, latest);
			nb_puts(&out, ",\"description\":");
			nb_json_str(&out, desc);
			nb_puts(&out, ",\"visibility\":");
			nb_json_str(&out, is_pub ? "public" : "private");
			char link[512];
			snprintf(link, sizeof(link), "%s/%s", origin, name);
			nb_puts(&out, ",\"links\":{\"npm\":");
			nb_json_str(&out, link);
			nb_puts(&out, "}}}");
			total++;
		}
		closedir(d);
	}
	char tbuf[32];
	snprintf(tbuf, sizeof(tbuf), "],\"total\":%d}", total);
	nb_puts(&out, tbuf);
	resp_set_json_buf(resp, 200, "application/json; charset=utf-8", &out);
	nb_free(&out);
	return 1;
}

typedef struct first_kv_ctx {
	char key[256];
	const char *val;
	const char *vend;
	int found;
} first_kv_ctx;

static int iter_first_kv(const char *key, const char *val, const char *vend, void *ud) {
	first_kv_ctx *ctx = (first_kv_ctx *)ud;
	copy_str(ctx->key, sizeof(ctx->key), key);
	ctx->val = val;
	ctx->vend = vend;
	ctx->found = 1;
	return 1;
}

static int handle_publish(npm_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const char *pkg,
                          const npm_identity *id) {
	if (!id->authenticated) return resp_err(resp, 401, "authentication required");
	if (!scope_allows(id->scopes, pkg)) {
		audit_log(st, id, "publish", pkg, "", 403, req->client_ip);
		return resp_err(resp, 403, "forbidden");
	}
	if (!req->body || req->body_len == 0) return resp_err(resp, 400, "empty body");

	char version[128] = "0.0.0-raw";
	char tag[64] = "latest";
	char vis[32] = "private";
	char desc[512] = "";
	char expected_sri[160] = "";
	uint8_t *tb_data = NULL;
	size_t tb_len = 0;
	int owns_tb = 0;

	const char *ct = get_header(req, "Content-Type");
	int is_raw = (ct && (strcasestr(ct, "octet-stream") || strcasestr(ct, "gzip") || strcasestr(ct, "x-tar"))) ||
	             (req->body_len >= 2 && req->body[0] == 0x1f && req->body[1] == 0x8b);

	if (is_raw) {
		tb_data = (uint8_t *)(uintptr_t)req->body;
		tb_len = req->body_len;
		const char *vh = get_header(req, "X-Npm-Version");
		if (vh && vh[0]) {
			copy_str(version, sizeof(version), vh);
		} else {
			query_get(req->query, "version", version, sizeof(version));
		}
		const char *th = get_header(req, "X-Npm-Tag");
		if (th && th[0]) copy_str(tag, sizeof(tag), th);
		const char *vish = get_header(req, "X-Npm-Visibility");
		if (vish && strcmp(vish, "public") == 0) copy_str(vis, sizeof(vis), "public");
		const char *ih = get_header(req, "X-Npm-Integrity");
		if (ih && ih[0]) copy_str(expected_sri, sizeof(expected_sri), ih);
	} else {
		const char *s = (const char *)req->body;
		const char *end = s + req->body_len;
		char body_name[NPM_MAX_PKG_LEN + 1] = "";
		if (json_obj_get_str(s, end, "name", body_name, sizeof(body_name)) == 0 && body_name[0]) {
			char canon_body_name[NPM_MAX_PKG_LEN + 1];
			if (canonicalize_pkg_name(body_name, strlen(body_name), canon_body_name, sizeof(canon_body_name)) != 0 ||
			    strcmp(canon_body_name, pkg) != 0) {
				audit_log(st, id, "publish", pkg, "", 400, req->client_ip);
				return resp_err(resp, 400, "body name does not match url package");
			}
		}
		if (json_obj_get_str(s, end, "visibility", vis, sizeof(vis)) != 0) copy_str(vis, sizeof(vis), "private");
		const char *dte = NULL;
		const char *dt = json_obj_get(s, end, "dist-tags", &dte);
		if (dt) {
			first_kv_ctx fdt;
			memset(&fdt, 0, sizeof(fdt));
			if (json_obj_foreach(dt, dte, iter_first_kv, &fdt) == 1 && fdt.found) {
				copy_str(tag, sizeof(tag), fdt.key);
				json_decode_str(fdt.val, fdt.vend, version, sizeof(version));
			}
		}
		const char *ve = NULL;
		const char *vers = json_obj_get(s, end, "versions", &ve);
		if (vers) {
			const char *vve = NULL;
			const char *vobj = version[0] ? json_obj_get(vers, ve, version, &vve) : NULL;
			if (!vobj) {
				first_kv_ctx fv;
				memset(&fv, 0, sizeof(fv));
				if (json_obj_foreach(vers, ve, iter_first_kv, &fv) == 1 && fv.found) {
					copy_str(version, sizeof(version), fv.key);
					vobj = fv.val;
					vve = fv.vend;
				}
			}
			if (vobj) {
				json_obj_get_str(vobj, vve, "description", desc, sizeof(desc));
				const char *de = NULL;
				const char *dobj = json_obj_get(vobj, vve, "dist", &de);
				if (dobj) json_obj_get_str(dobj, de, "integrity", expected_sri, sizeof(expected_sri));
			}
		}
		const char *ae = NULL;
		const char *att = json_obj_get(s, end, "_attachments", &ae);
		if (!att) return resp_err(resp, 400, "missing _attachments");
		first_kv_ctx fa;
		memset(&fa, 0, sizeof(fa));
		if (json_obj_foreach(att, ae, iter_first_kv, &fa) != 1 || !fa.found) {
			return resp_err(resp, 400, "empty _attachments");
		}
		const char *b64e = NULL;
		const char *b64v = json_obj_get(fa.val, fa.vend, "data", &b64e);
		if (!b64v || b64e <= b64v + 2 || *b64v != '"') return resp_err(resp, 400, "missing attachment data");
		tb_data = base64_decode_alloc(b64v + 1, (size_t)((b64e - 1) - (b64v + 1)), &tb_len);
		if (!tb_data) return resp_err(resp, 400, "invalid base64 attachment");
		owns_tb = 1;
	}

	char sha512_hex[129];
	char computed_sri[128];
	compute_sri_sha512(tb_data, tb_len, sha512_hex, computed_sri);

	if (expected_sri[0]) {
		size_t elen = strlen(expected_sri);
		size_t clen = strlen(computed_sri);
		if (elen != clen || !hw_ct_equal(expected_sri, computed_sri, clen)) {
			if (owns_tb) free(tb_data);
			audit_log(st, id, "publish", pkg, sha512_hex, 422, req->client_ip);
			return resp_err(resp, 422, "sha512 integrity mismatch");
		}
	}

	// Optional Ed25519 pipeline attestation (bound to server-computed sha512_hex & canonical URL pkg@ver).
	int verified = 0;
	char att_sig_hex[160] = "";
	char att_kid[64] = "";
	char att_tree[140] = "";
	char att_git[64] = "";
	int64_t att_ts = 0;
	const char *hsig = get_header(req, "X-Holysign-Ed25519");
	if (hsig && hsig[0]) {
		copy_str(att_sig_hex, sizeof(att_sig_hex), hsig);
		const char *hk = get_header(req, "X-Holysign-KeyId");
		const char *ht = get_header(req, "X-Holysign-TreeSha512");
		const char *hg = get_header(req, "X-Holysign-GitSha");
		const char *hts = get_header(req, "X-Holysign-Ts");
		if (hk) copy_str(att_kid, sizeof(att_kid), hk);
		if (ht) copy_str(att_tree, sizeof(att_tree), ht);
		if (hg) copy_str(att_git, sizeof(att_git), hg);
		if (hts) att_ts = strtoll(hts, NULL, 10);
	}
	if (att_sig_hex[0]) {
		hw_npm_attestation att;
		memset(&att, 0, sizeof(att));
		uint8_t pub[32];
		if (!lookup_sign_pubkey(st, att_kid, pub) || hex_to_bytes(att_sig_hex, att.sig, 64) != 0 ||
		    hex_to_bytes(sha512_hex, att.tarball_sha512, HW_SHA512_LEN) != 0 ||
		    hex_to_bytes(att_tree, att.tree_sha512, HW_SHA512_LEN) != 0) {
			if (owns_tb) free(tb_data);
			audit_log(st, id, "publish", pkg, sha512_hex, 422, req->client_ip);
			return resp_err(resp, 422, "invalid attestation");
		}
		att.pkg = pkg;
		att.ver = version;
		att.signer_key_id = att_kid;
		att.git_sha = att_git;
		att.ts = (uint64_t)(att_ts >= 0 ? att_ts : 0);
		if (hw_npm_attest_verify(&att, pub) != 0) {
			if (owns_tb) free(tb_data);
			audit_log(st, id, "publish", pkg, sha512_hex, 422, req->client_ip);
			return resp_err(resp, 422, "attestation signature mismatch");
		}
		verified = 1;
	}

	uint8_t sha1_dig[HW_SHA1_LEN];
	hw_sha1(tb_data, tb_len, sha1_dig);
	char shasum[41];
	bytes_to_hex(sha1_dig, HW_SHA1_LEN, shasum);

	if (cas_mkdir_for(st, sha512_hex) != 0) {
		if (owns_tb) free(tb_data);
		return resp_err(resp, 500, "failed to create cas dir");
	}
	char tgz_path[PATH_MAX];
	if (cas_path_for(st, sha512_hex, ".tgz", tgz_path, sizeof(tgz_path)) != 0 ||
	    (access(tgz_path, F_OK) != 0 && atomic_write_file(st, tgz_path, tb_data, tb_len) != 0)) {
		if (owns_tb) free(tb_data);
		return resp_err(resp, 500, "failed to store tarball");
	}
	if (owns_tb) free(tb_data);

	int is_public = (strcmp(vis, "public") == 0);
	if (is_public) {
		char pub_path[PATH_MAX];
		if (cas_path_for(st, sha512_hex, ".pub", pub_path, sizeof(pub_path)) == 0) {
			atomic_write_file(st, pub_path, "", 0);
		}
	}
	record_cas_pkg(st, sha512_hex, pkg);

	pthread_mutex_lock(&st->mu);
	int mr = save_packument_merge(st, pkg, is_public ? "public" : "private", version, tag, desc, shasum, computed_sri,
	                              sha512_hex, tb_len, (int64_t)time(NULL), verified, att_kid, att_tree);
	pthread_mutex_unlock(&st->mu);
	if (mr == -409) {
		audit_log(st, id, "publish", pkg, sha512_hex, 409, req->client_ip);
		return resp_err(resp, 409, "version already exists");
	}
	if (mr == -422) {
		audit_log(st, id, "publish", pkg, sha512_hex, 422, req->client_ip);
		return resp_err(resp, 422, "cannot downgrade verified package to unsigned");
	}
	if (mr != 0) return resp_err(resp, 500, "failed to store metadata");

	audit_log(st, id, "publish", pkg, sha512_hex, 201, req->client_ip);

	npm_buf out;
	nb_init(&out);
	nb_puts(&out, "{\"ok\":true,\"id\":");
	nb_json_str(&out, pkg);
	nb_puts(&out, ",\"version\":");
	nb_json_str(&out, version);
	nb_puts(&out, ",\"visibility\":");
	nb_json_str(&out, is_public ? "public" : "private");
	nb_puts(&out, verified ? ",\"verified\":true" : ",\"verified\":false");
	nb_puts(&out, ",\"integrity\":");
	nb_json_str(&out, computed_sri);
	nb_puts(&out, ",\"sha512\":");
	nb_json_str(&out, sha512_hex);
	nb_putc(&out, '}');
	resp_set_json_buf(resp, 201, "application/json; charset=utf-8", &out);
	nb_free(&out);
	return 1;
}

// ---- Prune (mark-and-sweep GC with 1h grace TTL) ----------------------------------------------

typedef struct ver_time_ent {
	char ver[128];
	int64_t ts;
} ver_time_ent;

typedef struct prune_time_ctx {
	ver_time_ent items[NPM_MAX_VERSIONS];
	size_t count;
} prune_time_ctx;

static int iter_prune_time(const char *key, const char *val, const char *vend, void *ud) {
	prune_time_ctx *ctx = (prune_time_ctx *)ud;
	if (ctx->count >= NPM_MAX_VERSIONS) return 0;
	copy_str(ctx->items[ctx->count].ver, sizeof(ctx->items[ctx->count].ver), key);
	char num[64];
	size_t n = (size_t)(vend - val);
	if (n >= sizeof(num)) n = sizeof(num) - 1;
	memcpy(num, val, n);
	num[n] = '\0';
	ctx->items[ctx->count].ts = strtoll(num, NULL, 10);
	ctx->count++;
	return 0;
}

static int cmp_ver_time_desc(const void *a, const void *b) {
	const ver_time_ent *x = (const ver_time_ent *)a;
	const ver_time_ent *y = (const ver_time_ent *)b;
	if (x->ts > y->ts) return -1;
	if (x->ts < y->ts) return 1;
	return strcmp(y->ver, x->ver);
}

#define NPM_KEEP_BUCKETS 2048u

typedef struct keep_set {
	char hexes[1024][129];
	uint16_t slot[NPM_KEEP_BUCKETS]; // 0 = empty, idx + 1 otherwise
	size_t count;
} keep_set;

static inline uint32_t keep_hash_hex(const char *hex) {
	uint32_t h = 2166136261u;
	for (int i = 0; i < 16; i++) {
		h ^= (unsigned char)hex[i];
		h *= 16777619u;
	}
	return h;
}

static void keep_set_add(keep_set *ks, const char *hex) {
	if (!is_lower_hex_str(hex, 128) || ks->count >= 1024) return;
	uint32_t idx = keep_hash_hex(hex) & (NPM_KEEP_BUCKETS - 1u);
	while (ks->slot[idx] != 0) {
		if (memcmp(ks->hexes[ks->slot[idx] - 1u], hex, 128) == 0) return;
		idx = (idx + 1u) & (NPM_KEEP_BUCKETS - 1u);
	}
	memcpy(ks->hexes[ks->count], hex, 129);
	ks->slot[idx] = (uint16_t)(ks->count + 1u);
	ks->count++;
}

static int keep_set_has(const keep_set *ks, const char *hex) {
	uint32_t idx = keep_hash_hex(hex) & (NPM_KEEP_BUCKETS - 1u);
	while (ks->slot[idx] != 0) {
		if (memcmp(ks->hexes[ks->slot[idx] - 1u], hex, 128) == 0) return 1;
		idx = (idx + 1u) & (NPM_KEEP_BUCKETS - 1u);
	}
	return 0;
}

typedef struct tag_mark_ctx {
	const char *vers;
	const char *ve;
	keep_set *ks;
} tag_mark_ctx;

static int iter_mark_tag(const char *key, const char *val, const char *vend, void *ud) {
	(void)key;
	tag_mark_ctx *ctx = (tag_mark_ctx *)ud;
	char ver[128];
	if (json_decode_str(val, vend, ver, sizeof(ver)) != 0 || !ctx->vers) return 0;
	const char *vve = NULL;
	const char *vobj = json_obj_get(ctx->vers, ctx->ve, ver, &vve);
	if (!vobj) return 0;
	const char *de = NULL;
	const char *dobj = json_obj_get(vobj, vve, "dist", &de);
	if (!dobj) return 0;
	char hex[140];
	if (json_obj_get_str(dobj, de, "sha512", hex, sizeof(hex)) == 0) keep_set_add(ctx->ks, hex);
	return 0;
}

static int handle_prune(npm_state *st, const hw_app_http_req *req, hw_app_http_resp *resp, const npm_identity *id) {
	if (!id->authenticated) return resp_err(resp, 401, "authentication required");
	if (!id->is_admin) {
		audit_log(st, id, "prune", "", "", 403, req->client_ip);
		return resp_err(resp, 403, "admin required");
	}
	int64_t keep_n = 3;
	char ks_q[32];
	if (query_get(req->query, "keep_versions", ks_q, sizeof(ks_q)) == 0) {
		int v = atoi(ks_q);
		if (v >= 1 && v <= 100) keep_n = v;
	} else if (req->body && req->body_len > 0) {
		int64_t v = 0;
		if (json_obj_get_i64((const char *)req->body, (const char *)req->body + req->body_len, "keep_versions", &v) ==
		        0 &&
		    v >= 1 && v <= 100) {
			keep_n = v;
		}
	}

	keep_set *keep = calloc(1, sizeof(*keep));
	if (!keep) return resp_err(resp, 500, "oom");

	pthread_mutex_lock(&st->mu);
	DIR *md = opendir(st->meta_dir);
	if (md) {
		struct dirent *de;
		while ((de = readdir(md)) != NULL) {
			size_t nlen = strlen(de->d_name);
			if (nlen < 6 || strcmp(de->d_name + nlen - 5, ".json") != 0) continue;
			char fpath[PATH_MAX + 300];
			snprintf(fpath, sizeof(fpath), "%s/%s", st->meta_dir, de->d_name);
			size_t flen = 0;
			uint8_t *raw = read_whole_file(fpath, NPM_MAX_META_SIZE, &flen);
			if (!raw) continue;
			const char *s = (const char *)raw;
			const char *end = s + flen;
			const char *dte = NULL;
			const char *dt = json_obj_get(s, end, "dist-tags", &dte);
			const char *ve = NULL;
			const char *vers = json_obj_get(s, end, "versions", &ve);
			const char *te = NULL;
			const char *times = json_obj_get(s, end, "time", &te);
			if (dt && vers) {
				tag_mark_ctx tmc = {vers, ve, keep};
				json_obj_foreach(dt, dte, iter_mark_tag, &tmc);
			}
			if (times && vers) {
				prune_time_ctx ptc;
				memset(&ptc, 0, sizeof(ptc));
				json_obj_foreach(times, te, iter_prune_time, &ptc);
				qsort(ptc.items, ptc.count, sizeof(ptc.items[0]), cmp_ver_time_desc);
				size_t lim = (size_t)keep_n < ptc.count ? (size_t)keep_n : ptc.count;
				for (size_t i = 0; i < lim; i++) {
					const char *vve = NULL;
					const char *vobj = json_obj_get(vers, ve, ptc.items[i].ver, &vve);
					if (!vobj) continue;
					const char *de2 = NULL;
					const char *dobj = json_obj_get(vobj, vve, "dist", &de2);
					if (!dobj) continue;
					char hex[140];
					if (json_obj_get_str(dobj, de2, "sha512", hex, sizeof(hex)) == 0) keep_set_add(keep, hex);
				}
			}
			free(raw);
		}
		closedir(md);
	}

	time_t now = time(NULL);
	size_t pruned = 0;
	size_t kept = 0;
	DIR *d1 = opendir(st->cas_dir);
	if (d1) {
		struct dirent *e1;
		while ((e1 = readdir(d1)) != NULL) {
			if (!is_lower_hex_str(e1->d_name, 2)) continue;
			char p1[PATH_MAX + 300];
			snprintf(p1, sizeof(p1), "%s/%s", st->cas_dir, e1->d_name);
			DIR *d2 = opendir(p1);
			if (!d2) continue;
			struct dirent *e2;
			while ((e2 = readdir(d2)) != NULL) {
				if (!is_lower_hex_str(e2->d_name, 2)) continue;
				char p2[PATH_MAX + 600];
				snprintf(p2, sizeof(p2), "%s/%s", p1, e2->d_name);
				DIR *d3 = opendir(p2);
				if (!d3) continue;
				struct dirent *e3;
				while ((e3 = readdir(d3)) != NULL) {
					size_t fl = strlen(e3->d_name);
					if (fl != 132 || strcmp(e3->d_name + 128, ".tgz") != 0) continue;
					char hex[129];
					memcpy(hex, e3->d_name, 128);
					hex[128] = '\0';
					char tgz[PATH_MAX + 900];
					snprintf(tgz, sizeof(tgz), "%s/%s", p2, e3->d_name);
					struct stat sb;
					int in_grace = (stat(tgz, &sb) == 0 && (now - sb.st_mtime) < NPM_GRACE_TTL_SEC);
					if (keep_set_has(keep, hex) || in_grace) {
						kept++;
						continue;
					}
					if (unlink(tgz) == 0) {
						pruned++;
						char side[PATH_MAX + 900];
						snprintf(side, sizeof(side), "%s/%s.pub", p2, hex);
						unlink(side);
						snprintf(side, sizeof(side), "%s/%s.pkg", p2, hex);
						unlink(side);
					}
				}
				closedir(d3);
			}
			closedir(d2);
		}
		closedir(d1);
	}
	pthread_mutex_unlock(&st->mu);
	free(keep);

	audit_log(st, id, "prune", "", "", 200, req->client_ip);

	char jbuf[256];
	snprintf(jbuf, sizeof(jbuf), "{\"ok\":true,\"keep_versions\":%lld,\"pruned_blobs\":%zu,\"kept_blobs\":%zu}",
	         (long long)keep_n, pruned, kept);
	resp_set_bytes(resp, 200, "application/json; charset=utf-8", jbuf, strlen(jbuf));
	return 1;
}

// ---- Module callbacks -------------------------------------------------------------------------

static void *npm_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	npm_state *st = calloc(1, sizeof(*st));
	if (!st) {
		snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	const char *dir = (host && host->arg && host->arg[0]) ? host->arg : NPM_DEFAULT_STORAGE;
	copy_str(st->storage_dir, sizeof(st->storage_dir), dir);
	snprintf(st->meta_dir, sizeof(st->meta_dir), "%s/meta", st->storage_dir);
	snprintf(st->cas_dir, sizeof(st->cas_dir), "%s/cas/sha512", st->storage_dir);
	snprintf(st->acl_path, sizeof(st->acl_path), "%s/acl.conf", st->storage_dir);
	snprintf(st->audit_path, sizeof(st->audit_path), "%s/audit.jsonl", st->storage_dir);
	pthread_mutex_init(&st->mu, NULL);

	if (mkdir_p(st->meta_dir) != 0 || mkdir_p(st->cas_dir) != 0) {
		snprintf(err, err_cap, "cannot create storage dirs under %s", st->storage_dir);
		pthread_mutex_destroy(&st->mu);
		free(st);
		return NULL;
	}
	return st;
}

static void npm_destroy(void *state) {
	npm_state *st = (npm_state *)state;
	if (!st) return;
	pthread_mutex_destroy(&st->mu);
	free(st);
}

static int npm_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	npm_state *st = (npm_state *)state;
	if (!st || !req || !req->method || !req->path) return 0;

	const char *m = req->method;
	const char *p = req->path;
	int is_get = (strcmp(m, "GET") == 0 || strcmp(m, "HEAD") == 0);

	npm_identity id;
	authenticate_req(st, req, &id);

	// GET /-/ping
	if (is_get && strcmp(p, "/-/ping") == 0) {
		return resp_set_bytes(resp, 200, "application/json; charset=utf-8", "{}", 2) == 0 ? 1 : -1;
	}

	// GET /-/whoami
	if (is_get && strcmp(p, "/-/whoami") == 0) {
		if (!id.authenticated) return resp_err(resp, 401, "authentication required");
		npm_buf b;
		nb_init(&b);
		char uname[160];
		snprintf(uname, sizeof(uname), "%s:%s", id.user, id.device);
		nb_puts(&b, "{\"username\":");
		nb_json_str(&b, uname);
		nb_puts(&b, ",\"user\":");
		nb_json_str(&b, id.user);
		nb_puts(&b, ",\"device\":");
		nb_json_str(&b, id.device);
		nb_putc(&b, '}');
		resp_set_json_buf(resp, 200, "application/json; charset=utf-8", &b);
		nb_free(&b);
		return 1;
	}

	// GET /
	if (is_get && strcmp(p, "/") == 0) {
		return handle_catalog_or_browser(st, req, resp, &id, 0);
	}

	// GET /-/v1/catalog
	if (is_get && strcmp(p, "/-/v1/catalog") == 0) {
		return handle_catalog_or_browser(st, req, resp, &id, 1);
	}

	// GET /-/v1/search
	if (is_get && strcmp(p, "/-/v1/search") == 0) {
		return handle_search(st, req, resp, &id);
	}

	// GET /-/v1/audit (admin-only JSONL stream for `holywisp audit`)
	if (is_get && strcmp(p, "/-/v1/audit") == 0) {
		if (!id.authenticated || !id.is_admin) {
			audit_log(st, &id, "audit-read", "", "", 403, req->client_ip);
			return resp_err(resp, 403, "admin required");
		}
		pthread_mutex_lock(&st->mu);
		size_t alen = 0;
		uint8_t *adata = read_whole_file(st->audit_path, 4u * 1024u * 1024u, &alen);
		pthread_mutex_unlock(&st->mu);
		resp_add_header(resp, "Cache-Control: private, no-store");
		resp_add_header(resp, "Vary: Authorization");
		int rc = resp_set_bytes(resp, 200, "application/x-ndjson; charset=utf-8", adata ? (const void *)adata : "",
		                        adata ? alen : 0);
		free(adata);
		return rc == 0 ? 1 : -1;
	}

	// POST /-/v1/prune
	if (strcmp(m, "POST") == 0 && strcmp(p, "/-/v1/prune") == 0) {
		return handle_prune(st, req, resp, &id);
	}

	// GET /sha512/<aa>/<bb>/<hex>.tgz
	if (is_get && strncmp(p, "/sha512/", 8) == 0) {
		return serve_tarball(st, req, resp, p + 8, 0, &id);
	}

	// GET /_private/sha512/<aa>/<bb>/<hex>.tgz
	if (is_get && strncmp(p, "/_private/sha512/", 17) == 0) {
		return serve_tarball(st, req, resp, p + 17, 1, &id);
	}

	// /-/package/<pkg>/dist-tags[/<tag>]
	if (strncmp(p, "/-/package/", 11) == 0) {
		const char *rest = p + 11;
		const char *dt_pos = strstr(rest, "/dist-tags");
		if (!dt_pos) return resp_err(resp, 404, "not found");
		char pkg[NPM_MAX_PKG_LEN + 1];
		if (canonicalize_pkg_name(rest, (size_t)(dt_pos - rest), pkg, sizeof(pkg)) != 0) {
			return resp_err(resp, 400, "invalid package name");
		}
		const char *after = dt_pos + 10;
		if (is_get && *after == '\0') {
			char mpath[PATH_MAX];
			if (meta_path_for(st, pkg, mpath, sizeof(mpath)) != 0) return resp_err(resp, 404, "not found");
			size_t mlen = 0;
			uint8_t *raw = read_whole_file(mpath, NPM_MAX_META_SIZE, &mlen);
			if (!raw) return resp_err(resp, 404, "not found");
			const char *s = (const char *)raw;
			const char *end = s + mlen;
			char vis[32] = "private";
			json_obj_get_str(s, end, "visibility", vis, sizeof(vis));
			if (strcmp(vis, "public") != 0) {
				if (!id.authenticated) {
					free(raw);
					return resp_err(resp, 401, "authentication required");
				}
				if (!scope_allows(id.scopes, pkg)) {
					free(raw);
					audit_log(st, &id, "private-GET", pkg, "", 403, req->client_ip);
					return resp_err(resp, 403, "forbidden");
				}
				resp_add_header(resp, "Cache-Control: private, no-store");
				resp_add_header(resp, "Vary: Authorization");
			}
			const char *dte = NULL;
			const char *dt = json_obj_get(s, end, "dist-tags", &dte);
			if (dt && dte > dt) {
				resp_set_bytes(resp, 200, "application/json; charset=utf-8", dt, (size_t)(dte - dt));
			} else {
				resp_set_bytes(resp, 200, "application/json; charset=utf-8", "{}", 2);
			}
			free(raw);
			return 1;
		}
		if (*after == '/' && after[1] != '\0') {
			const char *tag = after + 1;
			if (strchr(tag, '/') != NULL || strlen(tag) >= 64) return resp_err(resp, 400, "invalid tag");
			if (!id.authenticated) return resp_err(resp, 401, "authentication required");
			if (!scope_allows(id.scopes, pkg)) {
				audit_log(st, &id, "tag", pkg, "", 403, req->client_ip);
				return resp_err(resp, 403, "forbidden");
			}
			if (strcmp(m, "PUT") == 0) {
				char ver[128] = "";
				if (req->body && req->body_len > 0) {
					if (req->body[0] == '"') {
						if (json_decode_str((const char *)req->body, (const char *)req->body + req->body_len, ver,
						                    sizeof(ver)) != 0) {
							return resp_err(resp, 400, "invalid version string");
						}
					} else {
						size_t n = req->body_len < sizeof(ver) - 1 ? req->body_len : sizeof(ver) - 1;
						memcpy(ver, req->body, n);
						ver[n] = '\0';
						while (n > 0 && (ver[n - 1] == '\n' || ver[n - 1] == '\r' || ver[n - 1] == ' '))
							ver[--n] = '\0';
					}
				}
				if (!ver[0]) return resp_err(resp, 400, "empty version");
				pthread_mutex_lock(&st->mu);
				int r = update_dist_tag(st, pkg, tag, ver);
				pthread_mutex_unlock(&st->mu);
				if (r == -2) return resp_err(resp, 404, "package not found");
				if (r != 0) return resp_err(resp, 500, "failed to update tag");
				audit_log(st, &id, "tag", pkg, "", 200, req->client_ip);
				return resp_set_bytes(resp, 200, "application/json; charset=utf-8", "{\"ok\":true}", 11) == 0 ? 1 : -1;
			}
			if (strcmp(m, "DELETE") == 0) {
				pthread_mutex_lock(&st->mu);
				int r = update_dist_tag(st, pkg, tag, NULL);
				pthread_mutex_unlock(&st->mu);
				if (r == -2) return resp_err(resp, 404, "package not found");
				if (r != 0) return resp_err(resp, 500, "failed to delete tag");
				audit_log(st, &id, "tag", pkg, "", 200, req->client_ip);
				return resp_set_bytes(resp, 200, "application/json; charset=utf-8", "{\"ok\":true}", 11) == 0 ? 1 : -1;
			}
		}
		return resp_err(resp, 405, "method not allowed");
	}

	// Reject any other /-/ route cleanly
	if (strncmp(p, "/-/", 3) == 0) return resp_err(resp, 404, "not found");

	// Package routes: /<pkg> or /<pkg>/<ver_or_tag>
	if (p[0] != '/') return 0;
	const char *raw_path = p + 1;
	size_t rlen = strlen(raw_path);
	if (rlen == 0) return 0;

	// Quick reject raw traversal / double-slash before splitting version
	if (strstr(raw_path, "..") != NULL || strstr(raw_path, "//") != NULL) {
		return resp_err(resp, 400, "invalid path");
	}

	char pkg[NPM_MAX_PKG_LEN + 1];
	char ver_or_tag[128] = "";

	if (strcmp(m, "PUT") == 0) {
		if (canonicalize_pkg_name(raw_path, rlen, pkg, sizeof(pkg)) != 0) {
			return resp_err(resp, 400, "invalid package name");
		}
		return handle_publish(st, req, resp, pkg, &id);
	}

	if (strcmp(m, "DELETE") == 0) {
		if (canonicalize_pkg_name(raw_path, rlen, pkg, sizeof(pkg)) != 0) {
			return resp_err(resp, 400, "invalid package name");
		}
		if (!id.authenticated) return resp_err(resp, 401, "authentication required");
		if (!scope_allows(id.scopes, pkg)) {
			audit_log(st, &id, "unpublish", pkg, "", 403, req->client_ip);
			return resp_err(resp, 403, "forbidden");
		}
		char mpath[PATH_MAX];
		if (meta_path_for(st, pkg, mpath, sizeof(mpath)) != 0) return resp_err(resp, 404, "not found");
		pthread_mutex_lock(&st->mu);
		int ur = unlink(mpath);
		pthread_mutex_unlock(&st->mu);
		if (ur != 0) return resp_err(resp, 404, "not found");
		audit_log(st, &id, "unpublish", pkg, "", 200, req->client_ip);
		return resp_set_bytes(resp, 200, "application/json; charset=utf-8", "{\"ok\":true}", 11) == 0 ? 1 : -1;
	}

	if (!is_get) return resp_err(resp, 405, "method not allowed");

	// Split /<pkg> vs /<pkg>/<ver_or_tag> (accounting for @scope/name and @scope%2fname)
	size_t pkg_raw_len = rlen;
	if (raw_path[0] == '@') {
		const char *s1 = strchr(raw_path, '/');
		if (s1) {
			const char *s2 = strchr(s1 + 1, '/');
			if (s2) {
				pkg_raw_len = (size_t)(s2 - raw_path);
				copy_str(ver_or_tag, sizeof(ver_or_tag), s2 + 1);
			}
		}
	} else {
		const char *s1 = strchr(raw_path, '/');
		if (s1) {
			pkg_raw_len = (size_t)(s1 - raw_path);
			copy_str(ver_or_tag, sizeof(ver_or_tag), s1 + 1);
		}
	}

	if (canonicalize_pkg_name(raw_path, pkg_raw_len, pkg, sizeof(pkg)) != 0) {
		return resp_err(resp, 400, "invalid package name");
	}

	char mpath[PATH_MAX];
	if (meta_path_for(st, pkg, mpath, sizeof(mpath)) != 0) return resp_err(resp, 404, "not found");
	size_t mlen = 0;
	uint8_t *raw = read_whole_file(mpath, NPM_MAX_META_SIZE, &mlen);
	if (!raw) return resp_err(resp, 404, "not found");

	const char *s = (const char *)raw;
	const char *end = s + mlen;
	char vis[32] = "private";
	json_obj_get_str(s, end, "visibility", vis, sizeof(vis));
	int is_public = (strcmp(vis, "public") == 0);
	if (!is_public) {
		if (!id.authenticated) {
			free(raw);
			return resp_err(resp, 401, "authentication required");
		}
		if (!scope_allows(id.scopes, pkg)) {
			free(raw);
			audit_log(st, &id, "private-GET", pkg, "", 403, req->client_ip);
			return resp_err(resp, 403, "forbidden");
		}
		resp_add_header(resp, "Cache-Control: private, no-store");
		resp_add_header(resp, "Vary: Authorization");
		audit_log(st, &id, "private-GET", pkg, "", 200, req->client_ip);
	}

	char origin[256];
	base_origin_for(req, origin, sizeof(origin));

	if (ver_or_tag[0]) {
		const char *dte = NULL;
		const char *dt = json_obj_get(s, end, "dist-tags", &dte);
		char resolved_ver[128];
		copy_str(resolved_ver, sizeof(resolved_ver), ver_or_tag);
		if (dt) {
			char tag_ver[128];
			if (json_obj_get_str(dt, dte, ver_or_tag, tag_ver, sizeof(tag_ver)) == 0) {
				copy_str(resolved_ver, sizeof(resolved_ver), tag_ver);
			}
		}
		const char *ve = NULL;
		const char *vers = json_obj_get(s, end, "versions", &ve);
		const char *vve = NULL;
		const char *vobj = vers ? json_obj_get(vers, ve, resolved_ver, &vve) : NULL;
		if (!vobj) {
			free(raw);
			return resp_err(resp, 404, "version not found");
		}
		npm_buf out;
		nb_init(&out);
		append_version_rewritten(&out, vobj, vve, origin, is_public, 0);
		resp_set_json_buf(resp, 200, "application/json; charset=utf-8", &out);
		nb_free(&out);
		free(raw);
		return 1;
	}

	const char *accept = get_header(req, "Accept");
	int abbrev = (accept && strstr(accept, "application/vnd.npm.install-v1+json") != NULL);
	npm_buf out;
	nb_init(&out);
	build_packument_json(raw, mlen, origin, abbrev, &out);
	resp_set_json_buf(resp, 200, abbrev ? "application/vnd.npm.install-v1+json" : "application/json; charset=utf-8",
	                  &out);
	nb_free(&out);
	free(raw);
	return 1;
}

static const hw_app_module g_npm_registry_mod = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "npm_registry",
    .default_mounts = {"/"},
    .default_mount_count = 1,
    .init = npm_init,
    .on_http = npm_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = npm_destroy,
};

const hw_app_module *hw_app_npm_registry_v1(void) {
	return &g_npm_registry_mod;
}
