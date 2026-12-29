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

static char *xstrdup(const char *s) {
	return xstrdup_n(s ? s : "", s ? strlen(s) : 0);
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

static const char *infer_name_from_path(const char *path) {
	const char *marker = "node_modules/";
	const char *last = NULL;
	const char *p = path;
	while ((p = strstr(p, marker)) != NULL) {
		last = p + strlen(marker);
		p = last;
	}
	return last ? last : path;
}

/* ---- Zero-DOM streaming JSON scanner ---- */

typedef struct {
	const char *s;
	size_t len;
	size_t pos;
} jscan;

static void jskip_ws(jscan *js) {
	while (js->pos < js->len) {
		char c = js->s[js->pos];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
			js->pos++;
		} else {
			break;
		}
	}
}

static int jread_string(jscan *js, char **out, size_t *out_len) {
	jskip_ws(js);
	if (js->pos >= js->len || js->s[js->pos] != '"') return -1;
	js->pos++;
	size_t cap = 64;
	size_t n = 0;
	char *buf = out ? malloc(cap) : NULL;
	if (out && !buf) return -1;

	while (js->pos < js->len) {
		unsigned char c = (unsigned char)js->s[js->pos++];
		if (c == '"') {
			if (out) {
				buf[n] = '\0';
				*out = buf;
			}
			if (out_len) *out_len = n;
			return 0;
		}
		if (c == '\\') {
			if (js->pos >= js->len) {
				free(buf);
				return -1;
			}
			char esc = js->s[js->pos++];
			unsigned char ch = (unsigned char)esc;
			switch (esc) {
			case '"':
				ch = '"';
				break;
			case '\\':
				ch = '\\';
				break;
			case '/':
				ch = '/';
				break;
			case 'b':
				ch = '\b';
				break;
			case 'f':
				ch = '\f';
				break;
			case 'n':
				ch = '\n';
				break;
			case 'r':
				ch = '\r';
				break;
			case 't':
				ch = '\t';
				break;
			case 'u':
				if (js->pos + 4 > js->len) {
					free(buf);
					return -1;
				}
				js->pos += 4;
				ch = '?';
				break;
			default:
				free(buf);
				return -1;
			}
			c = ch;
		} else if (c < 0x20) {
			free(buf);
			return -1;
		}
		if (buf) {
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
	}
	free(buf);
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
	jskip_ws(js);
	if (js->pos >= js->len) return -1;
	char c = js->s[js->pos];
	if (c == '"') return jread_string(js, NULL, NULL);
	if (c == '{' || c == '[') {
		char close = (c == '{') ? '}' : ']';
		js->pos++;
		jskip_ws(js);
		if (js->pos < js->len && js->s[js->pos] == close) {
			js->pos++;
			return 0;
		}
		for (;;) {
			if (c == '{') {
				if (jread_string(js, NULL, NULL) != 0) return -1;
				jskip_ws(js);
				if (js->pos >= js->len || js->s[js->pos] != ':') return -1;
				js->pos++;
			}
			if (jskip_value(js, depth + 1) != 0) return -1;
			jskip_ws(js);
			if (js->pos >= js->len) return -1;
			if (js->s[js->pos] == ',') {
				js->pos++;
				continue;
			}
			if (js->s[js->pos] == close) {
				js->pos++;
				return 0;
			}
			return -1;
		}
	}
	if (js->pos + 4 <= js->len && memcmp(js->s + js->pos, "true", 4) == 0) {
		js->pos += 4;
		return 0;
	}
	if (js->pos + 5 <= js->len && memcmp(js->s + js->pos, "false", 5) == 0) {
		js->pos += 5;
		return 0;
	}
	if (js->pos + 4 <= js->len && memcmp(js->s + js->pos, "null", 4) == 0) {
		js->pos += 4;
		return 0;
	}
	if (c == '-' || (c >= '0' && c <= '9')) {
		if (c == '-') js->pos++;
		if (js->pos >= js->len || js->s[js->pos] < '0' || js->s[js->pos] > '9') return -1;
		while (js->pos < js->len) {
			char d = js->s[js->pos];
			if ((d >= '0' && d <= '9') || d == '.' || d == 'e' || d == 'E' || d == '+' || d == '-') {
				js->pos++;
			} else {
				break;
			}
		}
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

static int jscan_platform_array(jscan *js, const char *host_val, int *matched_out) {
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
			char *val = NULL;
			if (jread_string(js, &val, NULL) != 0) return -1;
			if (val && val[0] == '!') {
				if (strcmp(val + 1, host_val) == 0) neg_hit = 1;
			} else if (val && val[0]) {
				has_pos = 1;
				if (strcmp(val, host_val) == 0) pos_hit = 1;
			}
			free(val);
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
	for (;;) {
		char *k = NULL;
		if (jread_string(js, &k, NULL) != 0) return -1;
		jskip_ws(js);
		if (js->pos >= js->len || js->s[js->pos] != ':') {
			free(k);
			return -1;
		}
		js->pos++;
		if (strcmp(k, "version") == 0) {
			free(e->version);
			e->version = NULL;
			if (jread_string(js, &e->version, NULL) != 0) {
				free(k);
				return -1;
			}
		} else if (strcmp(k, "name") == 0) {
			free(e->name);
			e->name = NULL;
			if (jread_string(js, &e->name, NULL) != 0) {
				free(k);
				return -1;
			}
		} else if (strcmp(k, "resolved") == 0) {
			free(e->resolved);
			e->resolved = NULL;
			if (jread_string(js, &e->resolved, NULL) != 0) {
				free(k);
				return -1;
			}
		} else if (strcmp(k, "integrity") == 0) {
			free(e->integrity);
			e->integrity = NULL;
			if (jread_string(js, &e->integrity, NULL) != 0) {
				free(k);
				return -1;
			}
		} else if (strcmp(k, "dev") == 0) {
			int b = 0;
			if (jread_bool(js, &b) != 0) {
				free(k);
				return -1;
			}
			if (b) e->flags |= HNLK_FLAG_DEV;
		} else if (strcmp(k, "optional") == 0) {
			int b = 0;
			if (jread_bool(js, &b) != 0) {
				free(k);
				return -1;
			}
			if (b) e->flags |= HNLK_FLAG_OPTIONAL;
		} else if (strcmp(k, "peer") == 0) {
			int b = 0;
			if (jread_bool(js, &b) != 0) {
				free(k);
				return -1;
			}
			if (b) e->flags |= HNLK_FLAG_PEER;
		} else if (strcmp(k, "hasInstallScript") == 0) {
			int b = 0;
			if (jread_bool(js, &b) != 0) {
				free(k);
				return -1;
			}
			if (b) e->flags |= HNLK_FLAG_HAS_SCRIPT;
		} else if (strcmp(k, "link") == 0) {
			int b = 0;
			if (jread_bool(js, &b) != 0) {
				free(k);
				return -1;
			}
			if (b) e->flags |= HNLK_FLAG_LINK;
		} else if (strcmp(k, "os") == 0) {
			int matched = 1;
			if (jscan_platform_array(js, hnlk_host_os(), &matched) != 0) {
				free(k);
				return -1;
			}
			if (!matched) e->flags |= HNLK_FLAG_PLATFORM_SKIP;
		} else if (strcmp(k, "cpu") == 0) {
			int matched = 1;
			if (jscan_platform_array(js, hnlk_host_cpu(), &matched) != 0) {
				free(k);
				return -1;
			}
			if (!matched) e->flags |= HNLK_FLAG_PLATFORM_SKIP;
		} else {
			if (jskip_value(js, 1) != 0) {
				free(k);
				return -1;
			}
		}
		free(k);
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

int hw_hnpm_lock_scan_buf(const char *json, size_t len, hw_hnpm_lock *out) {
	if (!json || !out) return -1;
	memset(out, 0, sizeof(*out));
	hw_sha256(json, len, out->lock_sha256);

	jscan js = {json, len, 0};
	jskip_ws(&js);
	if (js.pos >= js.len || js.s[js.pos] != '{') return -1;
	js.pos++;
	jskip_ws(&js);
	if (js.pos < js.len && js.s[js.pos] == '}') return 0;

	for (;;) {
		char *k = NULL;
		if (jread_string(&js, &k, NULL) != 0) goto fail;
		jskip_ws(&js);
		if (js.pos >= js.len || js.s[js.pos] != ':') {
			free(k);
			goto fail;
		}
		js.pos++;

		if (strcmp(k, "name") == 0) {
			free(out->root_name);
			out->root_name = NULL;
			if (jread_string(&js, &out->root_name, NULL) != 0) {
				free(k);
				goto fail;
			}
		} else if (strcmp(k, "version") == 0) {
			free(out->root_version);
			out->root_version = NULL;
			if (jread_string(&js, &out->root_version, NULL) != 0) {
				free(k);
				goto fail;
			}
		} else if (strcmp(k, "lockfileVersion") == 0) {
			if (jread_u32(&js, &out->lockfile_version) != 0) {
				free(k);
				goto fail;
			}
		} else if (strcmp(k, "packages") == 0) {
			jskip_ws(&js);
			if (js.pos >= js.len || js.s[js.pos] != '{') {
				free(k);
				goto fail;
			}
			js.pos++;
			jskip_ws(&js);
			if (js.pos < js.len && js.s[js.pos] == '}') {
				js.pos++;
			} else {
				for (;;) {
					char *pkg_path = NULL;
					if (jread_string(&js, &pkg_path, NULL) != 0) {
						free(k);
						goto fail;
					}
					jskip_ws(&js);
					if (js.pos >= js.len || js.s[js.pos] != ':') {
						free(pkg_path);
						free(k);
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
						free(k);
						goto fail;
					}
					if (!e.name && e.path[0] != '\0') {
						e.name = xstrdup(infer_name_from_path(e.path));
					}
					if (e.path[0] != '\0') {
						if (!e.name) e.name = xstrdup("");
						if (!e.version) e.version = xstrdup("");
						if (!e.resolved) e.resolved = xstrdup("");
						if (!e.integrity) e.integrity = xstrdup("");
						if (lock_push_entry(out, &e) != 0) {
							free(e.path);
							free(e.name);
							free(e.version);
							free(e.resolved);
							free(e.integrity);
							free(k);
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
						free(k);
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
					free(k);
					goto fail;
				}
			}
		} else {
			if (jskip_value(&js, 1) != 0) {
				free(k);
				goto fail;
			}
		}
		free(k);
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

int hw_hnpm_lock_scan_file(const char *lock_path, const char *pkg_path, hw_hnpm_lock *out) {
	if (!lock_path || !out) return -1;
	size_t len = 0;
	uint8_t *buf = read_entire_file(lock_path, &len);
	if (!buf) return -1;
	int rc = hw_hnpm_lock_scan_buf((const char *)buf, len, out);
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

static int write_str_field(int fd, const char *s) {
	size_t n = s ? strlen(s) : 0;
	if (n > 0xffffffffu) return -1;
	uint8_t lenbuf[4];
	wr_le32(lenbuf, (uint32_t)n);
	if (write_all(fd, lenbuf, 4) != 0) return -1;
	if (n > 0 && write_all(fd, s, n) != 0) return -1;
	return 0;
}

int hw_hnpm_lock_write_bin(const char *bin_path, const hw_hnpm_lock *lk) {
	if (!bin_path || !lk) return -1;
	char tmp[1024];
	int tn = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", bin_path, (long)getpid());
	if (tn < 0 || (size_t)tn >= sizeof(tmp)) return -1;

	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -1;

	/* 64-byte header: hw_sha256(package-lock.json) || hw_sha256(package.json) */
	uint8_t hdr[HNLK_HDR_LEN];
	memcpy(hdr, lk->lock_sha256, HW_SHA256_LEN);
	memcpy(hdr + HW_SHA256_LEN, lk->pkg_sha256, HW_SHA256_LEN);
	if (write_all(fd, hdr, sizeof(hdr)) != 0) goto fail;

	uint8_t meta[16];
	memcpy(meta, HNLK_MAGIC, 4);
	wr_le32(meta + 4, HNLK_VERSION);
	wr_le32(meta + 8, (uint32_t)lk->count);
	wr_le32(meta + 12, lk->lockfile_version);
	if (write_all(fd, meta, sizeof(meta)) != 0) goto fail;

	if (write_str_field(fd, lk->root_name) != 0) goto fail;
	if (write_str_field(fd, lk->root_version) != 0) goto fail;

	for (size_t i = 0; i < lk->count; i++) {
		const hw_hnpm_lock_entry *e = &lk->entries[i];
		uint8_t fbuf[4];
		wr_le32(fbuf, e->flags);
		if (write_all(fd, fbuf, 4) != 0) goto fail;
		if (write_str_field(fd, e->path) != 0) goto fail;
		if (write_str_field(fd, e->name) != 0) goto fail;
		if (write_str_field(fd, e->version) != 0) goto fail;
		if (write_str_field(fd, e->resolved) != 0) goto fail;
		if (write_str_field(fd, e->integrity) != 0) goto fail;
	}

	if (fsync(fd) != 0) goto fail;
	if (close(fd) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, bin_path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;

fail:
	close(fd);
	unlink(tmp);
	return -1;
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
	uint8_t diff = 0;
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		diff |= (uint8_t)(buf[i] ^ lock_sha[i]);
		diff |= (uint8_t)(buf[HW_SHA256_LEN + i] ^ pkg_sha[i]);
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

	for (uint32_t i = 0; i < count; i++) {
		if (off > len || len - off < 4) goto fail;
		hw_hnpm_lock_entry e;
		memset(&e, 0, sizeof(e));
		e.flags = rd_le32(buf + off);
		off += 4;
		if (read_str_field(buf, len, &off, &e.path) != 0 || read_str_field(buf, len, &off, &e.name) != 0 ||
		    read_str_field(buf, len, &off, &e.version) != 0 || read_str_field(buf, len, &off, &e.resolved) != 0 ||
		    read_str_field(buf, len, &off, &e.integrity) != 0) {
			free(e.path);
			free(e.name);
			free(e.version);
			free(e.resolved);
			free(e.integrity);
			goto fail;
		}
		if (lock_push_entry(out, &e) != 0) {
			free(e.path);
			free(e.name);
			free(e.version);
			free(e.resolved);
			free(e.integrity);
			goto fail;
		}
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

	uint8_t lock_sha[HW_SHA256_LEN];
	uint8_t pkg_sha[HW_SHA256_LEN];
	if (sha256_file_or_empty(lock_path, lock_sha) != 0) return -1;
	(void)sha256_file_or_empty(pkg_path, pkg_sha);

	if (bin_path && hw_hnpm_lock_read_bin(bin_path, lock_sha, pkg_sha, out) == 0) {
		if (out_cache_hit) *out_cache_hit = 1;
		return 0;
	}
	if (hw_hnpm_lock_scan_file(lock_path, pkg_path, out) != 0) return -1;
	if (bin_path) (void)hw_hnpm_lock_write_bin(bin_path, out);
	return 0;
}

/* ---- Canonical package-lock.json v3 writer ---- */

static void fput_json_escaped(FILE *f, const char *s) {
	fputc('"', f);
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			switch (*p) {
			case '"':
				fputs("\\\"", f);
				break;
			case '\\':
				fputs("\\\\", f);
				break;
			case '\b':
				fputs("\\b", f);
				break;
			case '\f':
				fputs("\\f", f);
				break;
			case '\n':
				fputs("\\n", f);
				break;
			case '\r':
				fputs("\\r", f);
				break;
			case '\t':
				fputs("\\t", f);
				break;
			default:
				if (*p < 0x20) {
					fprintf(f, "\\u%04x", (unsigned)*p);
				} else {
					fputc((int)*p, f);
				}
				break;
			}
		}
	}
	fputc('"', f);
}

static int cmp_entry_path(const void *a, const void *b) {
	const hw_hnpm_lock_entry *ea = (const hw_hnpm_lock_entry *)a;
	const hw_hnpm_lock_entry *eb = (const hw_hnpm_lock_entry *)b;
	return strcmp(ea->path ? ea->path : "", eb->path ? eb->path : "");
}

int hw_hnpm_lock_write_v3(const char *lock_path, const hw_hnpm_lock *lk) {
	if (!lock_path || !lk) return -1;
	const hw_hnpm_lock_entry **sorted = NULL;
	hw_hnpm_lock_entry *copy = NULL;
	if (lk->count > 0) {
		copy = malloc(lk->count * sizeof(*copy));
		if (!copy) return -1;
		memcpy(copy, lk->entries, lk->count * sizeof(*copy));
		qsort(copy, lk->count, sizeof(*copy), cmp_entry_path);
	}
	(void)sorted;

	char tmp[1024];
	int tn = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", lock_path, (long)getpid());
	if (tn < 0 || (size_t)tn >= sizeof(tmp)) {
		free(copy);
		return -1;
	}
	FILE *f = fopen(tmp, "w");
	if (!f) {
		free(copy);
		return -1;
	}

	fputs("{\n", f);
	fputs("  \"name\": ", f);
	fput_json_escaped(f, lk->root_name ? lk->root_name : "");
	fputs(",\n  \"version\": ", f);
	fput_json_escaped(f, lk->root_version ? lk->root_version : "0.0.0");
	fputs(",\n  \"lockfileVersion\": 3,\n  \"requires\": true,\n  \"packages\": {\n", f);

	fputs("    \"\": {\n      \"name\": ", f);
	fput_json_escaped(f, lk->root_name ? lk->root_name : "");
	fputs(",\n      \"version\": ", f);
	fput_json_escaped(f, lk->root_version ? lk->root_version : "0.0.0");
	fprintf(f, "\n    }%s\n", lk->count > 0 ? "," : "");

	for (size_t i = 0; i < lk->count; i++) {
		const hw_hnpm_lock_entry *e = &copy[i];
		fputs("    ", f);
		fput_json_escaped(f, e->path);
		fputs(": {\n", f);
		fputs("      \"version\": ", f);
		fput_json_escaped(f, e->version ? e->version : "");
		if (e->resolved && e->resolved[0]) {
			fputs(",\n      \"resolved\": ", f);
			fput_json_escaped(f, e->resolved);
		}
		if (e->integrity && e->integrity[0]) {
			fputs(",\n      \"integrity\": ", f);
			fput_json_escaped(f, e->integrity);
		}
		if (e->flags & HNLK_FLAG_DEV) fputs(",\n      \"dev\": true", f);
		if (e->flags & HNLK_FLAG_OPTIONAL) fputs(",\n      \"optional\": true", f);
		if (e->flags & HNLK_FLAG_PEER) fputs(",\n      \"peer\": true", f);
		if (e->flags & HNLK_FLAG_HAS_SCRIPT) fputs(",\n      \"hasInstallScript\": true", f);
		fprintf(f, "\n    }%s\n", (i + 1 < lk->count) ? "," : "");
	}

	fputs("  }\n}\n", f);
	free(copy);
	if (fclose(f) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, lock_path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}
