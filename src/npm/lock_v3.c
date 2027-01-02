/*
 * src/npm/lock_v3.c - Zero-DOM streaming scanner for package-lock.json v3 and binary
 * hnpm.lock.bin cache with a 64-byte header storing hw_sha256(package-lock.json) +
 * hw_sha256(package.json) for automatic byte-drift invalidation, plus canonical v3 writer.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#define HNLK_MAGIC   "HNLK"
#define HNLK_VERSION 2u
#define HNLK_HDR_LEN 64u /* 32B lock_sha256 + 32B pkg_sha256 */

#define HNLK_FLAG_DEV           1u
#define HNLK_FLAG_OPTIONAL      2u
#define HNLK_FLAG_PEER          4u
#define HNLK_FLAG_HAS_SCRIPT    8u
#define HNLK_FLAG_PLATFORM_SKIP 16u
#define HNLK_FLAG_LINK          32u

typedef struct {
	char *path;
	char *name;
	char *version;
	char *resolved;
	char *integrity;
	uint32_t flags;
} hw_hnpm_lock_entry;

typedef struct {
	uint8_t lock_sha256[HW_SHA256_LEN];
	uint8_t pkg_sha256[HW_SHA256_LEN];
	char *root_name;
	char *root_version;
	uint32_t lockfile_version;
	hw_hnpm_lock_entry *entries;
	size_t count;
	size_t cap;
} hw_hnpm_lock;

void hw_hnpm_lock_free(hw_hnpm_lock *lk);
int hw_hnpm_lock_scan_buf(const char *json, size_t len, hw_hnpm_lock *out);
int hw_hnpm_lock_scan_file(const char *lock_path, const char *pkg_path, hw_hnpm_lock *out);
int hw_hnpm_lock_write_bin(const char *bin_path, const hw_hnpm_lock *lk);
int hw_hnpm_lock_read_bin(const char *bin_path, const uint8_t lock_sha[HW_SHA256_LEN],
                          const uint8_t pkg_sha[HW_SHA256_LEN], hw_hnpm_lock *out);
int hw_hnpm_lock_load_cached(const char *lock_path, const char *pkg_path, const char *bin_path, hw_hnpm_lock *out,
                             int *out_cache_hit);
int hw_hnpm_lock_write_v3(const char *lock_path, const hw_hnpm_lock *lk);

static uint32_t rd_le32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr_le32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v & 0xffu);
	p[1] = (uint8_t)((v >> 8) & 0xffu);
	p[2] = (uint8_t)((v >> 16) & 0xffu);
	p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static char *xstrdup_n(const char *s, size_t n) {
	char *p = malloc(n + 1);
	if (!p) return NULL;
	if (n > 0) memcpy(p, s, n);
	p[n] = '\0';
	return p;
}

static uint8_t *read_entire_file(const char *path, size_t *out_len) {
	*out_len = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return NULL;
	}
	if (st.st_size < 0 || (uint64_t)st.st_size > (uint64_t)(128u * 1024u * 1024u)) {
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
	*out_len = off;
	return buf;
}

static int sha256_file_or_empty(const char *path, uint8_t out[HW_SHA256_LEN]) {
	if (!path || !path[0]) {
		hw_sha256("", 0, out);
		return 0;
	}
	size_t len = 0;
	uint8_t *buf = read_entire_file(path, &len);
	if (!buf) {
		hw_sha256("", 0, out);
		return -1;
	}
	hw_sha256(buf, len, out);
	free(buf);
	return 0;
}

void hw_hnpm_lock_free(hw_hnpm_lock *lk) {
	if (!lk) return;
	free(lk->root_name);
	free(lk->root_version);
	for (size_t i = 0; i < lk->count; i++) {
		free(lk->entries[i].path);
		free(lk->entries[i].name);
		free(lk->entries[i].version);
		free(lk->entries[i].resolved);
		free(lk->entries[i].integrity);
	}
	free(lk->entries);
	memset(lk, 0, sizeof(*lk));
}

static int lock_push_entry(hw_hnpm_lock *lk, hw_hnpm_lock_entry *e) {
	if (lk->count == lk->cap) {
		size_t ncap = lk->cap ? lk->cap * 2 : 64;
		if (ncap < lk->cap || ncap > SIZE_MAX / sizeof(*lk->entries)) return -1;
		hw_hnpm_lock_entry *ne = realloc(lk->entries, ncap * sizeof(*lk->entries));
		if (!ne) return -1;
		lk->entries = ne;
		lk->cap = ncap;
	}
	lk->entries[lk->count++] = *e;
	memset(e, 0, sizeof(*e));
	return 0;
}

static inline int swar_has_json_special(uint64_t w) {
	/* True if any byte in w is '"', '\\', or < 0x20. */
	uint64_t q = w ^ 0x2222222222222222ULL;
	uint64_t b = w ^ 0x5c5c5c5c5c5c5c5cULL;
	uint64_t has_q = (q - 0x0101010101010101ULL) & ~q & 0x8080808080808080ULL;
	uint64_t has_b = (b - 0x0101010101010101ULL) & ~b & 0x8080808080808080ULL;
	uint64_t hi = w & 0x8080808080808080ULL;
	uint64_t lo = w & 0x7f7f7f7f7f7f7f7fULL;
	uint64_t has_ctrl = (((lo | 0x8080808080808080ULL) - 0x2020202020202020ULL) ^ 0x8080808080808080ULL) & ~hi &
	                    0x8080808080808080ULL;
	return (has_q | has_b | has_ctrl) != 0;
}

static size_t json_scan_plain_str(const char *s, size_t len, size_t pos) {
	while (pos + 8 <= len) {
		uint64_t w;
		memcpy(&w, s + pos, 8);
		if (swar_has_json_special(w)) break;
		pos += 8;
	}
	while (pos < len) {
		unsigned char c = (unsigned char)s[pos];
		if (c == '"' || c == '\\' || c < 0x20) break;
		pos++;
	}
	return pos;
}

static const char *infer_name_from_path_n(const char *path, size_t len, size_t *out_len) {
	static const char marker[] = "node_modules/";
	const size_t mlen = sizeof(marker) - 1;
	const char *last = NULL;
	const char *p = path;
	size_t rem = len;
	while (rem >= mlen) {
		const char *hit = memchr(p, 'n', rem - mlen + 1);
		if (!hit) break;
		size_t left = (size_t)(p + rem - hit);
		if (left >= mlen && memcmp(hit, marker, mlen) == 0) {
			last = hit + mlen;
			p = last;
			rem = left - mlen;
		} else {
			p = hit + 1;
			rem = left - 1;
		}
	}
	if (last) {
		*out_len = (size_t)((path + len) - last);
		return last;
	}
	*out_len = len;
	return path;
}

/* ---- Zero-DOM streaming JSON scanner ---- */

typedef struct {
	const char *s;
	size_t len;
	size_t pos;
} jscan;

static inline void jskip_ws(jscan *js) {
	const char *s = js->s;
	size_t pos = js->pos;
	size_t len = js->len;
	while (pos < len) {
		unsigned char c = (unsigned char)s[pos];
		if (c > ' ') break;
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
			pos++;
		} else {
			break;
		}
	}
	js->pos = pos;
}

/* Skip a JSON string (validating escapes and control chars) with SWAR plain-run scanning. */
static int jskip_string(jscan *js) {
	jskip_ws(js);
	if (js->pos >= js->len || js->s[js->pos] != '"') return -1;
	size_t pos = js->pos + 1;
	const char *s = js->s;
	size_t len = js->len;
	while (pos < len) {
		pos = json_scan_plain_str(s, len, pos);
		if (pos >= len) return -1;
		unsigned char c = (unsigned char)s[pos++];
		if (c == '"') {
			js->pos = pos;
			return 0;
		}
		if (c == '\\') {
			if (pos >= len) return -1;
			char esc = s[pos++];
			switch (esc) {
			case '"':
			case '\\':
			case '/':
			case 'b':
			case 'f':
			case 'n':
			case 'r':
			case 't':
				break;
			case 'u':
				if (pos + 4 > len) return -1;
				pos += 4;
				break;
			default:
				return -1;
			}
		} else {
			return -1;
		}
	}
	return -1;
}

static int jread_string_unesc(jscan *js, size_t start, size_t plain_end, char **out, size_t *out_len) {
	size_t n = plain_end - start;
	size_t cap = n + 64;
	char *buf = malloc(cap);
	if (!buf) return -1;
	if (n > 0) memcpy(buf, js->s + start, n);

	size_t pos = plain_end;
	const char *s = js->s;
	size_t len = js->len;
	while (pos < len) {
		unsigned char c = (unsigned char)s[pos++];
		if (c == '"') {
			buf[n] = '\0';
			*out = buf;
			if (out_len) *out_len = n;
			js->pos = pos;
			return 0;
		}
		if (c == '\\') {
			if (pos >= len) {
				free(buf);
				return -1;
			}
			char esc = s[pos++];
			switch (esc) {
			case '"':
				c = '"';
				break;
			case '\\':
				c = '\\';
				break;
			case '/':
				c = '/';
				break;
			case 'b':
				c = '\b';
				break;
			case 'f':
				c = '\f';
				break;
			case 'n':
				c = '\n';
				break;
			case 'r':
				c = '\r';
				break;
			case 't':
				c = '\t';
				break;
			case 'u':
				if (pos + 4 > len) {
					free(buf);
					return -1;
				}
				pos += 4;
				c = '?';
				break;
			default:
				free(buf);
				return -1;
			}
		} else if (c < 0x20) {
			free(buf);
			return -1;
		}
		if (n + 2 > cap) {
			size_t ncap = cap * 2;
			char *nb = realloc(buf, ncap);
			if (!nb) {
				free(buf);
				return -1;
			}
			buf = nb;
			cap = ncap;
		}
		buf[n++] = (char)c;
	}
	free(buf);
	return -1;
}

static int jread_string(jscan *js, char **out, size_t *out_len) {
	if (!out) return jskip_string(js);
	jskip_ws(js);
	if (js->pos >= js->len || js->s[js->pos] != '"') return -1;
	size_t start = js->pos + 1;
	size_t end = json_scan_plain_str(js->s, js->len, start);
	if (end >= js->len) return -1;
	if (js->s[end] == '"') {
		size_t n = end - start;
		char *buf = xstrdup_n(js->s + start, n);
		if (!buf) return -1;
		*out = buf;
		if (out_len) *out_len = n;
		js->pos = end + 1;
		return 0;
	}
	if (js->s[end] == '\\') {
		return jread_string_unesc(js, start, end, out, out_len);
	}
	return -1;
}

/* Zero-copy slice read: *out_heap is NULL in the unescaped fast path. */
static int jread_str_slice(jscan *js, const char **out_ptr, size_t *out_len, char **out_heap) {
	*out_heap = NULL;
	jskip_ws(js);
	if (js->pos >= js->len || js->s[js->pos] != '"') return -1;
	size_t start = js->pos + 1;
	size_t end = json_scan_plain_str(js->s, js->len, start);
	if (end >= js->len) return -1;
	if (js->s[end] == '"') {
		*out_ptr = js->s + start;
		*out_len = end - start;
		js->pos = end + 1;
		return 0;
	}
	if (js->s[end] == '\\') {
		char *h = NULL;
		size_t hlen = 0;
		if (jread_string_unesc(js, start, end, &h, &hlen) != 0) return -1;
		*out_heap = h;
		*out_ptr = h;
		*out_len = hlen;
		return 0;
	}
	return -1;
}

static int jread_bool(jscan *js, int *out) {
	jskip_ws(js);
	if (js->pos + 4 <= js->len && memcmp(js->s + js->pos, "true", 4) == 0) {
		js->pos += 4;
		*out = 1;
		return 0;
	}
	if (js->pos + 5 <= js->len && memcmp(js->s + js->pos, "false", 5) == 0) {
		js->pos += 5;
		*out = 0;
		return 0;
	}
	return -1;
}

static int jread_u32(jscan *js, uint32_t *out) {
	jskip_ws(js);
	if (js->pos >= js->len || js->s[js->pos] < '0' || js->s[js->pos] > '9') return -1;
	uint64_t val = 0;
	while (js->pos < js->len && js->s[js->pos] >= '0' && js->s[js->pos] <= '9') {
		val = val * 10u + (uint64_t)(js->s[js->pos++] - '0');
		if (val > 0xffffffffu) return -1;
	}
	*out = (uint32_t)val;
	return 0;
}

static int jskip_value(jscan *js, int depth) {
	if (depth > 64) return -1;
	const char *s = js->s;
	size_t len = js->len;
	size_t pos = js->pos;
	while (pos < len && (unsigned char)s[pos] <= ' ' &&
	       (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
		pos++;
	}
	if (pos >= len) return -1;
	char c = s[pos];
	if (c == '"') {
		js->pos = pos;
		return jskip_string(js);
	}
	if (c == '{' || c == '[') {
		/* Iterative container skip: avoids recursion and struct reloads on big dependency trees. */
		char stack[64];
		int sp = 0;
		stack[sp++] = (c == '{') ? '}' : ']';
		pos++;
		while (sp > 0) {
			while (pos < len) {
				unsigned char ch = (unsigned char)s[pos];
				if (ch == '"') {
					pos++;
					while (pos < len) {
						pos = json_scan_plain_str(s, len, pos);
						if (pos >= len) return -1;
						unsigned char sc = (unsigned char)s[pos++];
						if (sc == '"') break;
						if (sc == '\\') {
							if (pos >= len) return -1;
							char esc = s[pos++];
							if (esc == 'u') {
								if (pos + 4 > len) return -1;
								pos += 4;
							} else if (esc != '"' && esc != '\\' && esc != '/' && esc != 'b' && esc != 'f' &&
							           esc != 'n' && esc != 'r' && esc != 't') {
								return -1;
							}
						} else {
							return -1;
						}
					}
					continue;
				}
				if (ch == '{') {
					if (depth + sp >= 64) return -1;
					stack[sp++] = '}';
					pos++;
					continue;
				}
				if (ch == '[') {
					if (depth + sp >= 64) return -1;
					stack[sp++] = ']';
					pos++;
					continue;
				}
				if (ch == '}' || ch == ']') {
					if (stack[--sp] != (char)ch) return -1;
					pos++;
					if (sp == 0) break;
					continue;
				}
				pos++;
			}
			if (sp > 0) return -1;
		}
		js->pos = pos;
		return 0;
	}
	if (pos + 4 <= len && memcmp(s + pos, "true", 4) == 0) {
		js->pos = pos + 4;
		return 0;
	}
	if (pos + 5 <= len && memcmp(s + pos, "false", 5) == 0) {
		js->pos = pos + 5;
		return 0;
	}
	if (pos + 4 <= len && memcmp(s + pos, "null", 4) == 0) {
		js->pos = pos + 4;
		return 0;
	}
	if (c == '-' || (c >= '0' && c <= '9')) {
		if (c == '-') pos++;
		if (pos >= len || s[pos] < '0' || s[pos] > '9') return -1;
		while (pos < len) {
			char d = s[pos];
			if ((d >= '0' && d <= '9') || d == '.' || d == 'e' || d == 'E' || d == '+' || d == '-') {
				pos++;
			} else {
				break;
			}
		}
		js->pos = pos;
		return 0;
	}
	return -1;
}

static const char *hnlk_host_os(void) {
#if defined(_WIN32)
	return "win32";
#elif defined(__APPLE__)
	return "darwin";
#else
	return "linux";
#endif
}

static const char *hnlk_host_cpu(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
	return "arm64";
#elif defined(__i386__) || defined(_M_IX86)
	return "ia32";
#else
	return "x64";
#endif
}

static int jscan_platform_array(jscan *js, const char *host_val, size_t host_len, int *matched_out) {
	*matched_out = 1;
	jskip_ws(js);
	if (js->pos >= js->len || js->s[js->pos] != '[') {
		return jskip_value(js, 1);
	}
	js->pos++;
	jskip_ws(js);
	if (js->pos < js->len && js->s[js->pos] == ']') {
		js->pos++;
		return 0;
	}
	int has_pos = 0;
	int pos_hit = 0;
	int neg_hit = 0;
	for (;;) {
		jskip_ws(js);
		if (js->pos < js->len && js->s[js->pos] == '"') {
			const char *val = NULL;
			size_t vlen = 0;
			char *vheap = NULL;
			if (jread_str_slice(js, &val, &vlen, &vheap) != 0) return -1;
			if (vlen > 0 && val[0] == '!') {
				if (vlen - 1 == host_len && memcmp(val + 1, host_val, host_len) == 0) neg_hit = 1;
			} else if (vlen > 0) {
				has_pos = 1;
				if (vlen == host_len && memcmp(val, host_val, host_len) == 0) pos_hit = 1;
			}
			free(vheap);
		} else {
			if (jskip_value(js, 2) != 0) return -1;
		}
		jskip_ws(js);
		if (js->pos >= js->len) return -1;
		if (js->s[js->pos] == ',') {
			js->pos++;
			continue;
		}
		if (js->s[js->pos] == ']') {
			js->pos++;
			break;
		}
		return -1;
	}
	if (neg_hit || (has_pos && !pos_hit)) {
		*matched_out = 0;
	}
	return 0;
}

static int jscan_package_obj(jscan *js, hw_hnpm_lock_entry *e) {
	jskip_ws(js);
	if (js->pos >= js->len || js->s[js->pos] != '{') return -1;
	js->pos++;
	jskip_ws(js);
	if (js->pos < js->len && js->s[js->pos] == '}') {
		js->pos++;
		return 0;
	}
	const char *host_os = hnlk_host_os();
	const size_t host_os_len = strlen(host_os);
	const char *host_cpu = hnlk_host_cpu();
	const size_t host_cpu_len = strlen(host_cpu);
	for (;;) {
		const char *k = NULL;
		size_t klen = 0;
		char *kheap = NULL;
		if (jread_str_slice(js, &k, &klen, &kheap) != 0) return -1;
		jskip_ws(js);
		if (js->pos >= js->len || js->s[js->pos] != ':') {
			free(kheap);
			return -1;
		}
		js->pos++;
		int rc = 0;
		switch (klen) {
		case 2:
			if (memcmp(k, "os", 2) == 0) {
				int matched = 1;
				rc = jscan_platform_array(js, host_os, host_os_len, &matched);
				if (rc == 0 && !matched) e->flags |= HNLK_FLAG_PLATFORM_SKIP;
			} else {
				rc = jskip_value(js, 1);
			}
			break;
		case 3:
			if (memcmp(k, "dev", 3) == 0) {
				int b = 0;
				rc = jread_bool(js, &b);
				if (rc == 0 && b) e->flags |= HNLK_FLAG_DEV;
			} else if (memcmp(k, "cpu", 3) == 0) {
				int matched = 1;
				rc = jscan_platform_array(js, host_cpu, host_cpu_len, &matched);
				if (rc == 0 && !matched) e->flags |= HNLK_FLAG_PLATFORM_SKIP;
			} else {
				rc = jskip_value(js, 1);
			}
			break;
		case 4:
			if (memcmp(k, "name", 4) == 0) {
				free(e->name);
				e->name = NULL;
				rc = jread_string(js, &e->name, NULL);
			} else if (memcmp(k, "peer", 4) == 0) {
				int b = 0;
				rc = jread_bool(js, &b);
				if (rc == 0 && b) e->flags |= HNLK_FLAG_PEER;
			} else if (memcmp(k, "link", 4) == 0) {
				int b = 0;
				rc = jread_bool(js, &b);
				if (rc == 0 && b) e->flags |= HNLK_FLAG_LINK;
			} else {
				rc = jskip_value(js, 1);
			}
			break;
		case 7:
			if (memcmp(k, "version", 7) == 0) {
				free(e->version);
				e->version = NULL;
				rc = jread_string(js, &e->version, NULL);
			} else {
				rc = jskip_value(js, 1);
			}
			break;
		case 8:
			if (memcmp(k, "resolved", 8) == 0) {
				free(e->resolved);
				e->resolved = NULL;
				rc = jread_string(js, &e->resolved, NULL);
			} else if (memcmp(k, "optional", 8) == 0) {
				int b = 0;
				rc = jread_bool(js, &b);
				if (rc == 0 && b) e->flags |= HNLK_FLAG_OPTIONAL;
			} else {
				rc = jskip_value(js, 1);
			}
			break;
		case 9:
			if (memcmp(k, "integrity", 9) == 0) {
				free(e->integrity);
				e->integrity = NULL;
				rc = jread_string(js, &e->integrity, NULL);
			} else {
				rc = jskip_value(js, 1);
			}
			break;
		case 16:
			if (memcmp(k, "hasInstallScript", 16) == 0) {
				int b = 0;
				rc = jread_bool(js, &b);
				if (rc == 0 && b) e->flags |= HNLK_FLAG_HAS_SCRIPT;
			} else {
				rc = jskip_value(js, 1);
			}
			break;
		default:
			rc = jskip_value(js, 1);
			break;
		}
		free(kheap);
		if (rc != 0) return -1;
		jskip_ws(js);
		if (js->pos >= js->len) return -1;
		if (js->s[js->pos] == ',') {
			js->pos++;
			continue;
		}
		if (js->s[js->pos] == '}') {
			js->pos++;
			return 0;
		}
		return -1;
	}
}

static int lock_scan_buf_impl(const char *json, size_t len, const uint8_t *precomputed_sha, hw_hnpm_lock *out) {
	if (!json || !out) return -1;
	memset(out, 0, sizeof(*out));
	if (precomputed_sha) {
		memcpy(out->lock_sha256, precomputed_sha, HW_SHA256_LEN);
	} else {
		hw_sha256(json, len, out->lock_sha256);
	}

	jscan js = {json, len, 0};
	jskip_ws(&js);
	if (js.pos >= js.len || js.s[js.pos] != '{') return -1;
	js.pos++;
	jskip_ws(&js);
	if (js.pos < js.len && js.s[js.pos] == '}') return 0;

	for (;;) {
		const char *k = NULL;
		size_t klen = 0;
		char *kheap = NULL;
		if (jread_str_slice(&js, &k, &klen, &kheap) != 0) goto fail;
		jskip_ws(&js);
		if (js.pos >= js.len || js.s[js.pos] != ':') {
			free(kheap);
			goto fail;
		}
		js.pos++;

		if (klen == 4 && memcmp(k, "name", 4) == 0) {
			free(out->root_name);
			out->root_name = NULL;
			if (jread_string(&js, &out->root_name, NULL) != 0) {
				free(kheap);
				goto fail;
			}
		} else if (klen == 7 && memcmp(k, "version", 7) == 0) {
			free(out->root_version);
			out->root_version = NULL;
			if (jread_string(&js, &out->root_version, NULL) != 0) {
				free(kheap);
				goto fail;
			}
		} else if (klen == 15 && memcmp(k, "lockfileVersion", 15) == 0) {
			if (jread_u32(&js, &out->lockfile_version) != 0) {
				free(kheap);
				goto fail;
			}
		} else if (klen == 8 && memcmp(k, "packages", 8) == 0) {
			jskip_ws(&js);
			if (js.pos >= js.len || js.s[js.pos] != '{') {
				free(kheap);
				goto fail;
			}
			js.pos++;
			jskip_ws(&js);
			if (js.pos < js.len && js.s[js.pos] == '}') {
				js.pos++;
			} else {
				for (;;) {
					char *pkg_path = NULL;
					size_t pkg_path_len = 0;
					if (jread_string(&js, &pkg_path, &pkg_path_len) != 0) {
						free(kheap);
						goto fail;
					}
					jskip_ws(&js);
					if (js.pos >= js.len || js.s[js.pos] != ':') {
						free(pkg_path);
						free(kheap);
						goto fail;
					}
					js.pos++;

					hw_hnpm_lock_entry e;
					memset(&e, 0, sizeof(e));
					e.path = pkg_path;
					if (jscan_package_obj(&js, &e) != 0) {
						free(e.path);
						free(e.name);
						free(e.version);
						free(e.resolved);
						free(e.integrity);
						free(kheap);
						goto fail;
					}
					if (pkg_path_len > 0) {
						if (!e.name) {
							size_t nlen = 0;
							const char *inferred = infer_name_from_path_n(e.path, pkg_path_len, &nlen);
							e.name = xstrdup_n(inferred, nlen);
						}
						if (!e.name) e.name = xstrdup_n("", 0);
						if (!e.version) e.version = xstrdup_n("", 0);
						if (!e.resolved) e.resolved = xstrdup_n("", 0);
						if (!e.integrity) e.integrity = xstrdup_n("", 0);
						if (lock_push_entry(out, &e) != 0) {
							free(e.path);
							free(e.name);
							free(e.version);
							free(e.resolved);
							free(e.integrity);
							free(kheap);
							goto fail;
						}
					} else {
						free(e.path);
						free(e.name);
						free(e.version);
						free(e.resolved);
						free(e.integrity);
					}
					jskip_ws(&js);
					if (js.pos >= js.len) {
						free(kheap);
						goto fail;
					}
					if (js.s[js.pos] == ',') {
						js.pos++;
						continue;
					}
					if (js.s[js.pos] == '}') {
						js.pos++;
						break;
					}
					free(kheap);
					goto fail;
				}
			}
		} else {
			if (jskip_value(&js, 1) != 0) {
				free(kheap);
				goto fail;
			}
		}
		free(kheap);
		jskip_ws(&js);
		if (js.pos >= js.len) goto fail;
		if (js.s[js.pos] == ',') {
			js.pos++;
			continue;
		}
		if (js.s[js.pos] == '}') {
			js.pos++;
			return 0;
		}
		goto fail;
	}

fail:
	hw_hnpm_lock_free(out);
	return -1;
}

int hw_hnpm_lock_scan_buf(const char *json, size_t len, hw_hnpm_lock *out) {
	return lock_scan_buf_impl(json, len, NULL, out);
}

int hw_hnpm_lock_scan_file(const char *lock_path, const char *pkg_path, hw_hnpm_lock *out) {
	if (!lock_path || !out) return -1;
	size_t len = 0;
	uint8_t *buf = read_entire_file(lock_path, &len);
	if (!buf) return -1;
	int rc = lock_scan_buf_impl((const char *)buf, len, NULL, out);
	free(buf);
	if (rc != 0) return -1;
	(void)sha256_file_or_empty(pkg_path, out->pkg_sha256);
	return 0;
}

/* ---- Binary hnpm.lock.bin cache ---- */

static int write_all(int fd, const void *buf, size_t len) {
	const uint8_t *p = (const uint8_t *)buf;
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, p + off, len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		off += (size_t)w;
	}
	return 0;
}

static uint8_t *pack_str_field(uint8_t *dst, const char *s, size_t n) {
	wr_le32(dst, (uint32_t)n);
	dst += 4;
	if (n > 0) {
		memcpy(dst, s, n);
		dst += n;
	}
	return dst;
}

int hw_hnpm_lock_write_bin(const char *bin_path, const hw_hnpm_lock *lk) {
	if (!bin_path || !lk) return -1;
	if (lk->count > 0xffffffffu) return -1;

	/* Compute exact serialized size so we allocate once and issue a single write(). */
	size_t rn_len = lk->root_name ? strlen(lk->root_name) : 0;
	size_t rv_len = lk->root_version ? strlen(lk->root_version) : 0;
	if (rn_len > 0xffffffffu || rv_len > 0xffffffffu) return -1;

	size_t total = HNLK_HDR_LEN + 16 + 4 + rn_len + 4 + rv_len;
	size_t *lens = NULL;
	if (lk->count > 0) {
		if (lk->count > SIZE_MAX / (5 * sizeof(size_t))) return -1;
		lens = malloc(lk->count * 5 * sizeof(size_t));
		if (!lens) return -1;
		for (size_t i = 0; i < lk->count; i++) {
			const hw_hnpm_lock_entry *e = &lk->entries[i];
			size_t l0 = e->path ? strlen(e->path) : 0;
			size_t l1 = e->name ? strlen(e->name) : 0;
			size_t l2 = e->version ? strlen(e->version) : 0;
			size_t l3 = e->resolved ? strlen(e->resolved) : 0;
			size_t l4 = e->integrity ? strlen(e->integrity) : 0;
			if ((l0 | l1 | l2 | l3 | l4) > 0xffffffffu) {
				free(lens);
				return -1;
			}
			lens[i * 5 + 0] = l0;
			lens[i * 5 + 1] = l1;
			lens[i * 5 + 2] = l2;
			lens[i * 5 + 3] = l3;
			lens[i * 5 + 4] = l4;
			size_t add = 24 + l0 + l1 + l2 + l3 + l4;
			if (total > SIZE_MAX - add) {
				free(lens);
				return -1;
			}
			total += add;
		}
	}

	uint8_t *buf = malloc(total);
	if (!buf) {
		free(lens);
		return -1;
	}
	uint8_t *p = buf;
	memcpy(p, lk->lock_sha256, HW_SHA256_LEN);
	p += HW_SHA256_LEN;
	memcpy(p, lk->pkg_sha256, HW_SHA256_LEN);
	p += HW_SHA256_LEN;

	memcpy(p, HNLK_MAGIC, 4);
	wr_le32(p + 4, HNLK_VERSION);
	wr_le32(p + 8, (uint32_t)lk->count);
	wr_le32(p + 12, lk->lockfile_version);
	p += 16;

	p = pack_str_field(p, lk->root_name, rn_len);
	p = pack_str_field(p, lk->root_version, rv_len);

	for (size_t i = 0; i < lk->count; i++) {
		const hw_hnpm_lock_entry *e = &lk->entries[i];
		wr_le32(p, e->flags);
		p += 4;
		p = pack_str_field(p, e->path, lens[i * 5 + 0]);
		p = pack_str_field(p, e->name, lens[i * 5 + 1]);
		p = pack_str_field(p, e->version, lens[i * 5 + 2]);
		p = pack_str_field(p, e->resolved, lens[i * 5 + 3]);
		p = pack_str_field(p, e->integrity, lens[i * 5 + 4]);
	}
	free(lens);

	char tmp[1024];
	int tn = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", bin_path, (long)getpid());
	if (tn < 0 || (size_t)tn >= sizeof(tmp)) {
		free(buf);
		return -1;
	}

	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) {
		free(buf);
		return -1;
	}
	int rc = write_all(fd, buf, total);
	free(buf);
	if (rc != 0 || fsync(fd) != 0) {
		close(fd);
		unlink(tmp);
		return -1;
	}
	if (close(fd) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, bin_path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int read_str_field(const uint8_t *buf, size_t len, size_t *off, char **out) {
	if (*off > len || len - *off < 4) return -1;
	uint32_t slen = rd_le32(buf + *off);
	*off += 4;
	if (slen > len - *off) return -1;
	char *s = xstrdup_n((const char *)(buf + *off), slen);
	if (!s) return -1;
	*off += slen;
	*out = s;
	return 0;
}

int hw_hnpm_lock_read_bin(const char *bin_path, const uint8_t lock_sha[HW_SHA256_LEN],
                          const uint8_t pkg_sha[HW_SHA256_LEN], hw_hnpm_lock *out) {
	if (!bin_path || !lock_sha || !pkg_sha || !out) return -1;
	memset(out, 0, sizeof(*out));
	size_t len = 0;
	uint8_t *buf = read_entire_file(bin_path, &len);
	if (!buf) return -1;
	if (len < HNLK_HDR_LEN + 16) goto fail;

	/* Verify 64-byte header hashes (auto-invalidate on any byte drift). */
	uint64_t diff = 0;
	for (size_t i = 0; i < HW_SHA256_LEN; i += 8) {
		uint64_t a, b, c, d;
		memcpy(&a, buf + i, 8);
		memcpy(&b, lock_sha + i, 8);
		memcpy(&c, buf + HW_SHA256_LEN + i, 8);
		memcpy(&d, pkg_sha + i, 8);
		diff |= (a ^ b) | (c ^ d);
	}
	if (diff != 0) goto fail;

	memcpy(out->lock_sha256, buf, HW_SHA256_LEN);
	memcpy(out->pkg_sha256, buf + HW_SHA256_LEN, HW_SHA256_LEN);

	size_t off = HNLK_HDR_LEN;
	if (memcmp(buf + off, HNLK_MAGIC, 4) != 0) goto fail;
	if (rd_le32(buf + off + 4) != HNLK_VERSION) goto fail;
	uint32_t count = rd_le32(buf + off + 8);
	out->lockfile_version = rd_le32(buf + off + 12);
	off += 16;

	if (read_str_field(buf, len, &off, &out->root_name) != 0) goto fail;
	if (read_str_field(buf, len, &off, &out->root_version) != 0) goto fail;

	if (count > 0) {
		if ((size_t)count > (len - off) / 24) goto fail;
		out->entries = calloc(count, sizeof(*out->entries));
		if (!out->entries) goto fail;
		out->cap = count;
	}

	for (uint32_t i = 0; i < count; i++) {
		if (off > len || len - off < 4) goto fail;
		hw_hnpm_lock_entry *e = &out->entries[i];
		e->flags = rd_le32(buf + off);
		off += 4;
		if (read_str_field(buf, len, &off, &e->path) != 0 || read_str_field(buf, len, &off, &e->name) != 0 ||
		    read_str_field(buf, len, &off, &e->version) != 0 || read_str_field(buf, len, &off, &e->resolved) != 0 ||
		    read_str_field(buf, len, &off, &e->integrity) != 0) {
			out->count = i + 1;
			goto fail;
		}
		out->count = i + 1;
	}

	free(buf);
	return 0;

fail:
	free(buf);
	hw_hnpm_lock_free(out);
	return -1;
}

int hw_hnpm_lock_load_cached(const char *lock_path, const char *pkg_path, const char *bin_path, hw_hnpm_lock *out,
                             int *out_cache_hit) {
	if (out_cache_hit) *out_cache_hit = 0;
	if (!lock_path || !out) return -1;

	/* Read and hash package-lock.json once; reuse buffer + SHA on cache miss. */
	size_t lock_len = 0;
	uint8_t *lock_buf = read_entire_file(lock_path, &lock_len);
	if (!lock_buf) return -1;

	uint8_t lock_sha[HW_SHA256_LEN];
	uint8_t pkg_sha[HW_SHA256_LEN];
	hw_sha256(lock_buf, lock_len, lock_sha);
	(void)sha256_file_or_empty(pkg_path, pkg_sha);

	if (bin_path && hw_hnpm_lock_read_bin(bin_path, lock_sha, pkg_sha, out) == 0) {
		free(lock_buf);
		if (out_cache_hit) *out_cache_hit = 1;
		return 0;
	}
	int rc = lock_scan_buf_impl((const char *)lock_buf, lock_len, lock_sha, out);
	free(lock_buf);
	if (rc != 0) return -1;
	memcpy(out->pkg_sha256, pkg_sha, HW_SHA256_LEN);
	if (bin_path) (void)hw_hnpm_lock_write_bin(bin_path, out);
	return 0;
}

/* ---- Canonical package-lock.json v3 writer ---- */

typedef struct {
	char *data;
	size_t len;
	size_t cap;
	int err;
} v3_buf;

static int v3_reserve(v3_buf *b, size_t add) {
	if (b->err) return -1;
	if (add > SIZE_MAX - b->len - 1) {
		b->err = 1;
		return -1;
	}
	size_t need = b->len + add + 1;
	if (need <= b->cap) return 0;
	size_t ncap = b->cap ? b->cap * 2 : 4096;
	while (ncap < need) {
		if (ncap > SIZE_MAX / 2) {
			ncap = need;
			break;
		}
		ncap *= 2;
	}
	char *p = realloc(b->data, ncap);
	if (!p) {
		b->err = 1;
		return -1;
	}
	b->data = p;
	b->cap = ncap;
	return 0;
}

static inline void v3_append(v3_buf *b, const char *s, size_t n) {
	if (v3_reserve(b, n) != 0) return;
	memcpy(b->data + b->len, s, n);
	b->len += n;
}

static void v3_json_escaped(v3_buf *b, const char *s) {
	if (!s || !s[0]) {
		v3_append(b, "\"\"", 2);
		return;
	}
	size_t slen = strlen(s);
	/* Fast path: reserve assuming no escapes + quotes, scan plain runs with SWAR. */
	if (v3_reserve(b, slen + 2) != 0) return;
	b->data[b->len++] = '"';
	size_t i = 0;
	while (i < slen) {
		size_t start = i;
		i = json_scan_plain_str(s, slen, i);
		if (i > start) {
			size_t run = i - start;
			if (v3_reserve(b, run + 1) != 0) return;
			memcpy(b->data + b->len, s + start, run);
			b->len += run;
		}
		if (i >= slen) break;
		unsigned char c = (unsigned char)s[i++];
		switch (c) {
		case '"':
			v3_append(b, "\\\"", 2);
			break;
		case '\\':
			v3_append(b, "\\\\", 2);
			break;
		case '\b':
			v3_append(b, "\\b", 2);
			break;
		case '\f':
			v3_append(b, "\\f", 2);
			break;
		case '\n':
			v3_append(b, "\\n", 2);
			break;
		case '\r':
			v3_append(b, "\\r", 2);
			break;
		case '\t':
			v3_append(b, "\\t", 2);
			break;
		default: {
			static const char hex[] = "0123456789abcdef";
			char esc[6] = {'\\', 'u', '0', '0', hex[(c >> 4) & 0xfu], hex[c & 0xfu]};
			v3_append(b, esc, 6);
			break;
		}
		}
	}
	v3_append(b, "\"", 1);
}

static int cmp_entry_ptr_path(const void *a, const void *b) {
	const hw_hnpm_lock_entry *ea = *(const hw_hnpm_lock_entry *const *)a;
	const hw_hnpm_lock_entry *eb = *(const hw_hnpm_lock_entry *const *)b;
	return strcmp(ea->path ? ea->path : "", eb->path ? eb->path : "");
}

int hw_hnpm_lock_write_v3(const char *lock_path, const hw_hnpm_lock *lk) {
	if (!lock_path || !lk) return -1;
	const hw_hnpm_lock_entry **sorted = NULL;
	if (lk->count > 0) {
		sorted = malloc(lk->count * sizeof(*sorted));
		if (!sorted) return -1;
		for (size_t i = 0; i < lk->count; i++) sorted[i] = &lk->entries[i];
		qsort(sorted, lk->count, sizeof(*sorted), cmp_entry_ptr_path);
	}

	v3_buf b = {0};
	size_t est = 256 + lk->count * 256;
	(void)v3_reserve(&b, est);

	const char *rname = lk->root_name ? lk->root_name : "";
	const char *rver = lk->root_version ? lk->root_version : "0.0.0";

	v3_append(&b, "{\n  \"name\": ", 12);
	v3_json_escaped(&b, rname);
	v3_append(&b, ",\n  \"version\": ", 15);
	v3_json_escaped(&b, rver);
	v3_append(&b, ",\n  \"lockfileVersion\": 3,\n  \"requires\": true,\n  \"packages\": {\n    \"\": {\n      \"name\": ",
	          85);
	v3_json_escaped(&b, rname);
	v3_append(&b, ",\n      \"version\": ", 19);
	v3_json_escaped(&b, rver);
	if (lk->count > 0) {
		v3_append(&b, "\n    },\n", 8);
	} else {
		v3_append(&b, "\n    }\n", 7);
	}

	for (size_t i = 0; i < lk->count; i++) {
		const hw_hnpm_lock_entry *e = sorted[i];
		v3_append(&b, "    ", 4);
		v3_json_escaped(&b, e->path);
		v3_append(&b, ": {\n      \"version\": ", 21);
		v3_json_escaped(&b, e->version ? e->version : "");
		if (e->resolved && e->resolved[0]) {
			v3_append(&b, ",\n      \"resolved\": ", 20);
			v3_json_escaped(&b, e->resolved);
		}
		if (e->integrity && e->integrity[0]) {
			v3_append(&b, ",\n      \"integrity\": ", 21);
			v3_json_escaped(&b, e->integrity);
		}
		if (e->flags & HNLK_FLAG_DEV) v3_append(&b, ",\n      \"dev\": true", 19);
		if (e->flags & HNLK_FLAG_OPTIONAL) v3_append(&b, ",\n      \"optional\": true", 24);
		if (e->flags & HNLK_FLAG_PEER) v3_append(&b, ",\n      \"peer\": true", 20);
		if (e->flags & HNLK_FLAG_HAS_SCRIPT) v3_append(&b, ",\n      \"hasInstallScript\": true", 32);
		if (i + 1 < lk->count) {
			v3_append(&b, "\n    },\n", 8);
		} else {
			v3_append(&b, "\n    }\n", 7);
		}
	}

	v3_append(&b, "  }\n}\n", 6);
	free(sorted);

	if (b.err) {
		free(b.data);
		return -1;
	}

	char tmp[1024];
	int tn = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", lock_path, (long)getpid());
	if (tn < 0 || (size_t)tn >= sizeof(tmp)) {
		free(b.data);
		return -1;
	}
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) {
		free(b.data);
		return -1;
	}
	int rc = write_all(fd, b.data, b.len);
	free(b.data);
	if (rc != 0 || close(fd) != 0) {
		if (rc != 0) close(fd);
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, lock_path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}
