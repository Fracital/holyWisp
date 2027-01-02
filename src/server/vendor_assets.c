/*
 * server/vendor_assets.h implementation: first-party vendored proxy runtime asset store
 * (scramjet, epoxy, bare-mux, libcurl), lock-free refcounted lookup table, precompressed
 * sidecar negotiation, safe path containment, one-command updater, and JSON status output.
 */
#include "vendor_assets.h"

#include <stdio.h>

#if defined(__linux__) || defined(__APPLE__)

#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"

#include "bake.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define VENDOR_JSON_READ_MAX 65536
#define VENDOR_ENC_ZSTD      (1u << 0)
#define VENDOR_ENC_BR        (1u << 1)
#define VENDOR_ENC_GZIP      (1u << 2)

typedef struct vendor_pkg_spec {
	const char *name;
	size_t name_len;
	const char *npm_package;
	size_t npm_len;
	const char *default_mount;
	size_t mount_len;
} vendor_pkg_spec;

#define VSPEC(n, p, m) {n, sizeof(n) - 1u, p, sizeof(p) - 1u, m, sizeof(m) - 1u}

static const vendor_pkg_spec VENDOR_SPECS[HW_VENDOR_PKG_COUNT] = {
    VSPEC("scramjet", "@mercuryworkshop/scramjet", "/scram/"),
    VSPEC("epoxy", "@mercuryworkshop/epoxy-transport", "/epoxy/"),
    VSPEC("bare-mux", "@mercuryworkshop/bare-mux", "/baremux/"),
    VSPEC("libcurl", "@mercuryworkshop/libcurl-transport", "/libcurl/"),
};

typedef struct vendor_pkg_state {
	int64_t updated_at;
	int installed;
	uint32_t file_count;
	size_t root_real_len;
	char version[64];
	char root_real[PATH_MAX];
} vendor_pkg_state;

// Immutable after load; workers read without locks and release via atomic refcount.
struct hw_vendor_store {
	_Atomic int refs;
	size_t base_dir_len;
	char base_dir[PATH_MAX];
	vendor_pkg_state pkgs[HW_VENDOR_PKG_COUNT];
};

static const unsigned char VENDOR_LOWER[256] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
    0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e, 0x2f,
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
    0x40, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
    0x60, 'a',  'b',  'c',  'd',  'e',  'f',  'g',  'h',  'i',  'j',  'k',  'l',  'm',  'n',  'o',
    'p',  'q',  'r',  's',  't',  'u',  'v',  'w',  'x',  'y',  'z',  0x7b, 0x7c, 0x7d, 0x7e, 0x7f,
    0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f,
    0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f,
    0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf,
    0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf,
    0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf,
    0xd0, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf,
    0xe0, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xeb, 0xec, 0xed, 0xee, 0xef,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff,
};

static const int8_t VENDOR_HEX[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  -1, -1, -1, -1, -1, -1,
    -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static void set_err(char *err, size_t cap, const char *fmt, ...) {
	if (!err || cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, cap, fmt, ap);
	va_end(ap);
}

static inline int has_ext_ci_len(const char *path, size_t plen, const char *ext_low, size_t elen) {
	if (plen < elen) return 0;
	const char *tail = path + plen - elen;
	for (size_t i = 0; i < elen; i++) {
		if (VENDOR_LOWER[(unsigned char)tail[i]] != (unsigned char)ext_low[i]) return 0;
	}
	return 1;
}

static inline int has_ext_ci(const char *path, const char *ext_low) {
	return has_ext_ci_len(path, strlen(path), ext_low, strlen(ext_low));
}

static inline int eq_ci_len(const char *a, size_t alen, const char *lit_low, size_t llen) {
	if (alen != llen) return 0;
	for (size_t i = 0; i < llen; i++) {
		if (VENDOR_LOWER[(unsigned char)a[i]] != (unsigned char)lit_low[i]) return 0;
	}
	return 1;
}

static int is_sidecar_ext(const char *name) {
	size_t nlen = strlen(name);
	return has_ext_ci_len(name, nlen, ".zst", 4) || has_ext_ci_len(name, nlen, ".br", 3) ||
	       has_ext_ci_len(name, nlen, ".gz", 3);
}

static int is_compressible(const char *path) {
	size_t plen = strlen(path);
	return has_ext_ci_len(path, plen, ".html", 5) || has_ext_ci_len(path, plen, ".js", 3) ||
	       has_ext_ci_len(path, plen, ".mjs", 4) || has_ext_ci_len(path, plen, ".cjs", 4) ||
	       has_ext_ci_len(path, plen, ".css", 4) || has_ext_ci_len(path, plen, ".wasm", 5) ||
	       has_ext_ci_len(path, plen, ".svg", 4) || has_ext_ci_len(path, plen, ".json", 5) ||
	       has_ext_ci_len(path, plen, ".map", 4);
}

static int is_service_worker_path_len(const char *rel_path, size_t rel_len) {
	// All service worker names end in ".js" or ".mjs", so reject other extensions in one check.
	if (rel_len < 5 || VENDOR_LOWER[(unsigned char)rel_path[rel_len - 1]] != 's') return 0;
	const char *base = rel_path;
	for (size_t i = rel_len; i > 0; i--) {
		if (rel_path[i - 1] == '/') {
			base = rel_path + i;
			break;
		}
	}
	size_t blen = rel_len - (size_t)(base - rel_path);
	if (eq_ci_len(base, blen, "sw.js", 5) || eq_ci_len(base, blen, "sw.mjs", 6)) return 1;
	if (eq_ci_len(base, blen, "worker.js", 9) || eq_ci_len(base, blen, "worker.mjs", 10)) return 1;
	if (eq_ci_len(base, blen, "service-worker.js", 17) || eq_ci_len(base, blen, "serviceworker.js", 16)) return 1;
	if (has_ext_ci_len(base, blen, ".worker.js", 10) || has_ext_ci_len(base, blen, ".worker.mjs", 11)) return 1;
	if (has_ext_ci_len(base, blen, ".sw.js", 6) || has_ext_ci_len(base, blen, ".sw.mjs", 7)) return 1;
	return 0;
}

static uint32_t count_dir_files(const char *dir) {
	DIR *d = opendir(dir);
	if (!d) return 0;
	uint32_t count = 0;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
		char child[PATH_MAX];
		int n = snprintf(child, sizeof(child), "%s/%s", dir, ent->d_name);
		if (n <= 0 || (size_t)n >= sizeof(child)) continue;
		struct stat st;
		if (lstat(child, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			count += count_dir_files(child);
		} else if (S_ISREG(st.st_mode) && !is_sidecar_ext(ent->d_name)) {
			count++;
		}
	}
	closedir(d);
	return count;
}

// Read a small file into a NUL-terminated heap buffer (capped at max_bytes).
static char *read_small_file(const char *path, size_t max_bytes) {
	int fd = open(path, O_RDONLY);
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (size_t)st.st_size > max_bytes) {
		close(fd);
		return NULL;
	}
	size_t sz = (size_t)st.st_size;
	char *buf = malloc(sz + 1);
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
	return buf;
}

static const char *skip_json_ws(const char *p) {
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	return p;
}

// Parse a JSON string starting at `"`, advancing `*pp` past the closing `"`.
static int parse_json_string(const char **pp, char *out, size_t cap) {
	const char *p = *pp;
	if (*p != '"') return -1;
	p++;
	size_t o = 0;
	while (*p && *p != '"') {
		char ch = *p++;
		if (ch == '\\') {
			if (!*p) return -1;
			ch = *p++;
			if (ch == 'n') {
				ch = '\n';
			} else if (ch == 'r') {
				ch = '\r';
			} else if (ch == 't') {
				ch = '\t';
			}
		}
		if (out && cap > 0 && o + 1 < cap) out[o++] = ch;
	}
	if (*p != '"') return -1;
	if (out && cap > 0) out[o] = '\0';
	*pp = p + 1;
	return 0;
}

// Find `"key"` followed by `:` inside `[start, end)` and return a pointer to the value start.
static const char *find_json_key(const char *start, const char *end, const char *key) {
	size_t klen = strlen(key);
	const char *p = start;
	int depth = 0;
	while (p < end && *p) {
		if (*p == '{' || *p == '[') {
			depth++;
			p++;
		} else if (*p == '}' || *p == ']') {
			if (depth > 0) depth--;
			p++;
		} else if (*p == '"') {
			const char *q = p;
			char name[128];
			if (parse_json_string(&q, name, sizeof(name)) != 0) return NULL;
			const char *after = skip_json_ws(q);
			if (depth == 1 && after < end && *after == ':' && strlen(name) == klen && strcmp(name, key) == 0) {
				return skip_json_ws(after + 1);
			}
			p = q;
		} else {
			p++;
		}
	}
	return NULL;
}

// Find the matching `}` for an object starting at `{`, respecting nested strings and braces.
static const char *find_json_obj_end(const char *start) {
	if (*start != '{') return NULL;
	int depth = 0;
	const char *p = start;
	while (*p) {
		if (*p == '"') {
			if (parse_json_string(&p, NULL, 0) != 0) return NULL;
			continue;
		}
		if (*p == '{') {
			depth++;
		} else if (*p == '}') {
			depth--;
			if (depth == 0) return p + 1;
		}
		p++;
	}
	return NULL;
}

static void parse_versions_json(const char *json, vendor_pkg_state pkgs[HW_VENDOR_PKG_COUNT]) {
	if (!json) return;
	const char *end = json + strlen(json);
	for (int i = 0; i < HW_VENDOR_PKG_COUNT; i++) {
		const char *val = find_json_key(json, end, VENDOR_SPECS[i].name);
		if (!val) continue;
		if (*val == '"') {
			parse_json_string(&val, pkgs[i].version, sizeof(pkgs[i].version));
		} else if (*val == '{') {
			const char *oend = find_json_obj_end(val);
			if (!oend) continue;
			const char *v = find_json_key(val, oend, "version");
			if (v && *v == '"') parse_json_string(&v, pkgs[i].version, sizeof(pkgs[i].version));
			const char *u = find_json_key(val, oend, "updated_at");
			if (u && (isdigit((unsigned char)*u) || *u == '-')) {
				pkgs[i].updated_at = (int64_t)strtoll(u, NULL, 10);
			}
		}
	}
}

hw_vendor_store *hw_vendor_store_load(const char *base_dir, char *err, size_t err_cap) {
	const char *dir = (base_dir && *base_dir) ? base_dir : HW_VENDOR_DEFAULT_DIR;
	size_t dir_len = strlen(dir);
	if (dir_len >= PATH_MAX) {
		set_err(err, err_cap, "vendor base_dir too long");
		return NULL;
	}

	hw_vendor_store *vs = calloc(1, sizeof(*vs));
	if (!vs) {
		set_err(err, err_cap, "out of memory");
		return NULL;
	}
	atomic_init(&vs->refs, 1);

	struct stat bst;
	if (stat(dir, &bst) != 0) {
		if (errno == ENOENT) {
			memcpy(vs->base_dir, dir, dir_len + 1);
			vs->base_dir_len = dir_len;
			return vs;
		}
		set_err(err, err_cap, "stat(%s) failed: %s", dir, strerror(errno));
		free(vs);
		return NULL;
	}
	if (!S_ISDIR(bst.st_mode)) {
		set_err(err, err_cap, "vendor base_dir '%s' is not a directory", dir);
		free(vs);
		return NULL;
	}
	if (!hw_sys_realpath(dir, vs->base_dir, sizeof(vs->base_dir))) {
		set_err(err, err_cap, "realpath(%s) failed: %s", dir, strerror(errno));
		free(vs);
		return NULL;
	}
	vs->base_dir_len = strlen(vs->base_dir);

	char ver_path[PATH_MAX];
	int vn = snprintf(ver_path, sizeof(ver_path), "%s/versions.json", vs->base_dir);
	if (vn > 0 && (size_t)vn < sizeof(ver_path)) {
		char *json = read_small_file(ver_path, VENDOR_JSON_READ_MAX);
		if (json) {
			parse_versions_json(json, vs->pkgs);
			free(json);
		}
	}

	for (int i = 0; i < HW_VENDOR_PKG_COUNT; i++) {
		char pdir[PATH_MAX];
		int pn = snprintf(pdir, sizeof(pdir), "%s/%s", vs->base_dir, VENDOR_SPECS[i].name);
		if (pn <= 0 || (size_t)pn >= sizeof(pdir)) continue;
		struct stat pst;
		if (stat(pdir, &pst) != 0 || !S_ISDIR(pst.st_mode)) continue;
		if (!hw_sys_realpath(pdir, vs->pkgs[i].root_real, sizeof(vs->pkgs[i].root_real))) continue;
		vs->pkgs[i].root_real_len = strlen(vs->pkgs[i].root_real);
		vs->pkgs[i].installed = 1;
		vs->pkgs[i].file_count = count_dir_files(vs->pkgs[i].root_real);
		if (vs->pkgs[i].updated_at == 0) vs->pkgs[i].updated_at = (int64_t)pst.st_mtime;
	}

	return vs;
}

hw_vendor_store *hw_vendor_store_ref(hw_vendor_store *vs) {
	if (vs) atomic_fetch_add_explicit(&vs->refs, 1, memory_order_relaxed);
	return vs;
}

void hw_vendor_store_unref(hw_vendor_store *vs) {
	if (!vs) return;
	if (atomic_fetch_sub_explicit(&vs->refs, 1, memory_order_acq_rel) == 1) free(vs);
}

// Single-pass percent-decoder + traversal/dot-segment/control-char validator.
static int decode_clean_path(const char *target, char *out, size_t cap, size_t *out_len) {
	if (!target || target[0] != '/') return -1;
	size_t o = 0;
	size_t seg_len = 0;
	size_t seg_dots = 0;
	for (const char *p = target;; p++) {
		unsigned char ch = (unsigned char)*p;
		if (ch == '\0' || ch == '?' || ch == '#') {
			if ((seg_len == 1 && seg_dots == 1) || (seg_len == 2 && seg_dots == 2)) return -1;
			break;
		}
		if (ch == '%') {
			int hi = p[1] ? VENDOR_HEX[(unsigned char)p[1]] : -1;
			int lo = (hi >= 0 && p[2]) ? VENDOR_HEX[(unsigned char)p[2]] : -1;
			if (hi < 0 || lo < 0) return -1;
			ch = (unsigned char)((hi << 4) | lo);
			p += 2;
		}
		if (ch == '\0' || ch == '\\' || ch < 0x20 || ch == 0x7f) return -1;
		if (ch == '/') {
			if ((seg_len == 1 && seg_dots == 1) || (seg_len == 2 && seg_dots == 2)) return -1;
			seg_len = 0;
			seg_dots = 0;
			if (o > 0 && out[o - 1] == '/') continue;
		} else {
			seg_len++;
			if (ch == '.') seg_dots++;
		}
		if (o + 1 >= cap) return -1;
		out[o++] = (char)ch;
	}
	out[o] = '\0';
	*out_len = o;
	return 0;
}

// Single-pass Accept-Encoding parser returning a bitmask of accepted encodings (q > 0).
static unsigned parse_accept_encodings(const char *ae) {
	unsigned mask = 0;
	const char *p = ae;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',' && *p != ';') p++;
		const char *end = p;
		while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
		size_t tlen = (size_t)(end - start);

		unsigned bit = 0;
		if (tlen == 2 && VENDOR_LOWER[(unsigned char)start[0]] == 'b' &&
		    VENDOR_LOWER[(unsigned char)start[1]] == 'r') {
			bit = VENDOR_ENC_BR;
		} else if (tlen == 4) {
			unsigned char c0 = VENDOR_LOWER[(unsigned char)start[0]];
			if (c0 == 'z' && VENDOR_LOWER[(unsigned char)start[1]] == 's' &&
			    VENDOR_LOWER[(unsigned char)start[2]] == 't' && VENDOR_LOWER[(unsigned char)start[3]] == 'd') {
				bit = VENDOR_ENC_ZSTD;
			} else if (c0 == 'g' && VENDOR_LOWER[(unsigned char)start[1]] == 'z' &&
			           VENDOR_LOWER[(unsigned char)start[2]] == 'i' &&
			           VENDOR_LOWER[(unsigned char)start[3]] == 'p') {
				bit = VENDOR_ENC_GZIP;
			}
		}

		int qzero = 0;
		if (*p == ';') {
			const char *comma = strchr(p, ',');
			if (bit != 0) {
				const char *q = strstr(p, "q=");
				if (q && (!comma || q < comma)) {
					const char *d = q + 2;
					if (*d == '0') {
						d++;
						int any_nz = 0;
						if (*d == '.') {
							d++;
							while (*d >= '0' && *d <= '9') {
								if (*d != '0') any_nz = 1;
								d++;
							}
						}
						if (!any_nz) {
							if (*d == 'e' || *d == 'E') {
								if (strtod(q + 2, NULL) <= 0.0) qzero = 1;
							} else {
								qzero = 1;
							}
						}
					} else if (*d != '1' && (*d < '0' || *d > '9')) {
						if (strtod(q + 2, NULL) <= 0.0) qzero = 1;
					}
				}
			}
			p = comma ? comma : p + strlen(p);
		}
		if (bit != 0 && !qzero) mask |= bit;
		if (mask == (VENDOR_ENC_ZSTD | VENDOR_ENC_BR | VENDOR_ENC_GZIP)) break;
	}
	return mask;
}

// Verify `candidate` resolves strictly inside `pkg_root` and open it with O_NOFOLLOW | O_NONBLOCK
// | O_CLOEXEC. Returns: fd >= 0 on success, -2 if missing or non-regular, -1 on symlink escape or
// containment violation.
static int open_contained_vendor_file(const char *pkg_root, size_t rlen, const char *candidate, struct stat *st_out) {
	char real_file[PATH_MAX];
	if (!hw_sys_realpath(candidate, real_file, sizeof(real_file))) {
		int saved = errno;
		struct stat lst;
		if (lstat(candidate, &lst) == 0 && S_ISLNK(lst.st_mode)) return -1;
		if (saved == ENOENT || saved == ENOTDIR) return -2;
		return -1;
	}

	if (strncmp(real_file, pkg_root, rlen) != 0) return -1;
	if (rlen > 1 && real_file[rlen] != '/' && real_file[rlen] != '\0') return -1;

	int flags = O_RDONLY;
#ifdef O_NOFOLLOW
	flags |= O_NOFOLLOW;
#endif
#ifdef O_NONBLOCK
	flags |= O_NONBLOCK;
#endif
#ifdef O_CLOEXEC
	flags |= O_CLOEXEC;
#endif
	int fd = open(real_file, flags);
	if (fd < 0) {
		if (errno == ENOENT || errno == ENOTDIR) return -2;
		return -1;
	}
	if (fstat(fd, st_out) != 0 || !S_ISREG(st_out->st_mode)) {
		close(fd);
		return -2;
	}
	return fd;
}

static inline int match_sub_pkg(const char *s, size_t rem, int *pkg_idx, size_t *off_add) {
	if (rem < 7) return 0;
	switch (s[0]) {
	case 's':
		if (rem >= 9 && memcmp(s, "scramjet/", 9) == 0) {
			*pkg_idx = 0;
			*off_add = 9;
			return 1;
		}
		return 0;
	case 'e':
		if (rem >= 6 && memcmp(s, "epoxy/", 6) == 0) {
			*pkg_idx = 1;
			*off_add = 6;
			return 1;
		}
		return 0;
	case 'b':
		if (rem >= 9 && memcmp(s, "bare-mux/", 9) == 0) {
			*pkg_idx = 2;
			*off_add = 9;
			return 1;
		}
		if (rem >= 8 && memcmp(s, "baremux/", 8) == 0) {
			*pkg_idx = 2;
			*off_add = 8;
			return 1;
		}
		return 0;
	case 'l':
		if (rem >= 8 && memcmp(s, "libcurl/", 8) == 0) {
			*pkg_idx = 3;
			*off_add = 8;
			return 1;
		}
		return 0;
	default:
		return 0;
	}
}

// First-character dispatch over all 16 mount aliases (rejects non-vendor paths in 1 branch).
static inline int match_pkg_alias(const char *clean_path, size_t clen, int *pkg_idx, const char **rel_out,
                                  size_t *rel_len_out) {
	if (clen < 7) return 0;
	size_t plen = 0;
	switch (clean_path[1]) {
	case 's':
		if (clen >= 7 && memcmp(clean_path + 1, "scram/", 6) == 0) {
			*pkg_idx = 0;
			plen = 7;
		} else if (clen >= 10 && memcmp(clean_path + 1, "scramjet/", 9) == 0) {
			*pkg_idx = 0;
			plen = 10;
		} else {
			return 0;
		}
		break;
	case 'e':
		if (clen >= 7 && memcmp(clean_path + 1, "epoxy/", 6) == 0) {
			*pkg_idx = 1;
			plen = 7;
		} else {
			return 0;
		}
		break;
	case 'b':
		if (clen >= 9 && memcmp(clean_path + 1, "baremux/", 8) == 0) {
			*pkg_idx = 2;
			plen = 9;
		} else if (clen >= 10 && memcmp(clean_path + 1, "bare-mux/", 9) == 0) {
			*pkg_idx = 2;
			plen = 10;
		} else {
			return 0;
		}
		break;
	case 'l':
		if (clen >= 9 && memcmp(clean_path + 1, "libcurl/", 8) == 0) {
			*pkg_idx = 3;
			plen = 9;
		} else if (clen >= 12 && memcmp(clean_path + 1, "libs/", 5) == 0) {
			size_t add = 0;
			if (!match_sub_pkg(clean_path + 6, clen - 6, pkg_idx, &add)) return 0;
			plen = 6 + add;
		} else {
			return 0;
		}
		break;
	case 'v':
		if (clen >= 14 && memcmp(clean_path + 1, "vendor/", 7) == 0) {
			size_t add = 0;
			if (!match_sub_pkg(clean_path + 8, clen - 8, pkg_idx, &add)) return 0;
			plen = 8 + add;
		} else {
			return 0;
		}
		break;
	default:
		return 0;
	}
	*rel_out = clean_path + plen;
	*rel_len_out = clen - plen;
	return 1;
}

static size_t format_hex_u64(char *dst, uint64_t v) {
	static const char HEX[] = "0123456789abcdef";
	char tmp[16];
	size_t n = 0;
	do {
		tmp[n++] = HEX[v & 0x0fu];
		v >>= 4;
	} while (v != 0);
	for (size_t i = 0; i < n; i++) dst[i] = tmp[n - 1u - i];
	return n;
}

static void format_weak_etag(char *out, uint64_t size, uint64_t mtime) {
	out[0] = 'W';
	out[1] = '/';
	out[2] = '"';
	size_t pos = 3;
	pos += format_hex_u64(out + pos, size);
	out[pos++] = '-';
	pos += format_hex_u64(out + pos, mtime);
	out[pos++] = '"';
	out[pos] = '\0';
}

int hw_vendor_match_path(const hw_vendor_store *vs, const char *req_path, const char *accept_encoding,
                         hw_static_target *out) {
	if (!out) return -1;
	memset(out, 0, sizeof(*out));
	out->fd = -1;
	out->status = 404;
	if (!vs || !req_path) return -1;

	char clean[512];
	size_t clean_len = 0;
	if (decode_clean_path(req_path, clean, sizeof(clean), &clean_len) != 0) return -1;

	int pkg_idx = -1;
	const char *rel = NULL;
	size_t rel_len = 0;
	if (!match_pkg_alias(clean, clean_len, &pkg_idx, &rel, &rel_len)) return 0;

	if (rel_len == 0 || rel[rel_len - 1] == '/') return 0;

	const vendor_pkg_state *pkg = &vs->pkgs[pkg_idx];
	if (!pkg->installed || pkg->root_real_len == 0) return 0;

	size_t rlen = pkg->root_real_len;
	size_t base_len = rlen + 1u + rel_len;
	if (base_len + 1u > PATH_MAX) return -1;

	char base_file[PATH_MAX];
	memcpy(base_file, pkg->root_real, rlen);
	base_file[rlen] = '/';
	memcpy(base_file + rlen + 1u, rel, rel_len + 1u);

	struct stat st;
	int fd = -2;
	const char *chosen_enc = NULL;

	if (accept_encoding && *accept_encoding) {
		unsigned ae_mask = parse_accept_encodings(accept_encoding);
		if (ae_mask != 0) {
			static const struct {
				unsigned bit;
				const char *ext;
				size_t ext_len;
				const char *enc;
			} encs[] = {
			    {VENDOR_ENC_ZSTD, ".zst", 4, "zstd"},
			    {VENDOR_ENC_BR, ".br", 3, "br"},
			    {VENDOR_ENC_GZIP, ".gz", 3, "gzip"},
			};
			char sidecar[PATH_MAX];
			memcpy(sidecar, base_file, base_len);
			for (size_t i = 0; i < HW_ARRAY_LEN(encs); i++) {
				if ((ae_mask & encs[i].bit) == 0) continue;
				if (base_len + encs[i].ext_len + 1u > sizeof(sidecar)) continue;
				memcpy(sidecar + base_len, encs[i].ext, encs[i].ext_len + 1u);
				int rc = open_contained_vendor_file(pkg->root_real, rlen, sidecar, &st);
				if (rc == -1) return -1;
				if (rc >= 0) {
					fd = rc;
					chosen_enc = encs[i].enc;
					break;
				}
			}
		}
	}

	if (fd < 0) {
		int rc = open_contained_vendor_file(pkg->root_real, rlen, base_file, &st);
		if (rc == -1) return -1;
		if (rc == -2) return 0;
		fd = rc;
	}

	out->status = 200;
	out->fd = fd;
	out->size = (uint64_t)st.st_size;
	out->mtime = (int64_t)st.st_mtime;
	format_weak_etag(out->etag, out->size, (uint64_t)out->mtime);
	out->content_type = hw_mime_type(rel);
	out->content_encoding = chosen_enc;
	out->cache_control = is_service_worker_path_len(rel, rel_len) ? "public, max-age=300, must-revalidate"
	                                                              : "public, max-age=31536000, immutable";
	out->vary_encoding = 1;
	return 1;
}

static inline int json_append_lit(char *buf, size_t cap, size_t *off, const char *lit, size_t len) {
	if (*off + len >= cap) return -1;
	memcpy(buf + *off, lit, len);
	*off += len;
	buf[*off] = '\0';
	return 0;
}

static int json_append_u64(char *buf, size_t cap, size_t *off, uint64_t v) {
	char tmp[24];
	size_t n = 0;
	do {
		tmp[n++] = (char)('0' + (v % 10u));
		v /= 10u;
	} while (v != 0);
	if (*off + n >= cap) return -1;
	for (size_t i = 0; i < n; i++) buf[(*off)++] = tmp[n - 1u - i];
	buf[*off] = '\0';
	return 0;
}

static int json_append_i64(char *buf, size_t cap, size_t *off, int64_t v) {
	if (v < 0) {
		if (*off + 1 >= cap) return -1;
		buf[(*off)++] = '-';
		uint64_t mag = (uint64_t)(-(v + 1)) + 1u;
		return json_append_u64(buf, cap, off, mag);
	}
	return json_append_u64(buf, cap, off, (uint64_t)v);
}

static int json_append_str(char *buf, size_t cap, size_t *off, const char *s) {
	if (*off + 2 >= cap) return -1;
	buf[(*off)++] = '"';
	for (const char *p = s ? s : ""; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '"' || c == '\\') {
			if (*off + 2 >= cap) return -1;
			buf[(*off)++] = '\\';
			buf[(*off)++] = (char)c;
		} else if (c >= 0x20 && c != 0x7f) {
			if (*off + 1 >= cap) return -1;
			buf[(*off)++] = (char)c;
		}
	}
	if (*off + 1 >= cap) return -1;
	buf[(*off)++] = '"';
	buf[*off] = '\0';
	return 0;
}

static int json_append_str_len(char *buf, size_t cap, size_t *off, const char *s, size_t len) {
	if (*off + len + 2 >= cap) return json_append_str(buf, cap, off, s);
	// Fast path when no escaping/filtering is needed.
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '"' || c == '\\' || c < 0x20 || c == 0x7f) return json_append_str(buf, cap, off, s);
	}
	buf[(*off)++] = '"';
	memcpy(buf + *off, s, len);
	*off += len;
	buf[(*off)++] = '"';
	buf[*off] = '\0';
	return 0;
}

#define JSON_LIT(b, c, o, s) json_append_lit((b), (c), (o), (s), sizeof(s) - 1u)

int hw_vendor_status(const hw_vendor_store *vs, char *out_json, size_t cap) {
	if (!vs || !out_json || cap == 0) return -1;
	size_t off = 0;
	out_json[0] = '\0';

	if (JSON_LIT(out_json, cap, &off, "{\"base_dir\":") != 0) return -1;
	if (json_append_str_len(out_json, cap, &off, vs->base_dir, vs->base_dir_len) != 0) return -1;
	if (JSON_LIT(out_json, cap, &off, ",\"packages\":[") != 0) return -1;

	for (int i = 0; i < HW_VENDOR_PKG_COUNT; i++) {
		const vendor_pkg_spec *sp = &VENDOR_SPECS[i];
		const vendor_pkg_state *st = &vs->pkgs[i];
		if (i > 0 && JSON_LIT(out_json, cap, &off, ",") != 0) return -1;
		if (JSON_LIT(out_json, cap, &off, "{\"name\":") != 0) return -1;
		if (json_append_str_len(out_json, cap, &off, sp->name, sp->name_len) != 0) return -1;
		if (JSON_LIT(out_json, cap, &off, ",\"npm_package\":") != 0) return -1;
		if (json_append_str_len(out_json, cap, &off, sp->npm_package, sp->npm_len) != 0) return -1;
		if (JSON_LIT(out_json, cap, &off, ",\"mount\":") != 0) return -1;
		if (json_append_str_len(out_json, cap, &off, sp->default_mount, sp->mount_len) != 0) return -1;
		if (st->installed) {
			if (JSON_LIT(out_json, cap, &off, ",\"installed\":true,\"version\":") != 0) return -1;
		} else {
			if (JSON_LIT(out_json, cap, &off, ",\"installed\":false,\"version\":") != 0) return -1;
		}
		if (json_append_str(out_json, cap, &off, st->version) != 0) return -1;
		if (JSON_LIT(out_json, cap, &off, ",\"files\":") != 0) return -1;
		if (json_append_u64(out_json, cap, &off, st->file_count) != 0) return -1;
		if (JSON_LIT(out_json, cap, &off, ",\"updated_at\":") != 0) return -1;
		if (json_append_i64(out_json, cap, &off, st->updated_at) != 0) return -1;
		if (JSON_LIT(out_json, cap, &off, "}") != 0) return -1;
	}

	if (JSON_LIT(out_json, cap, &off, "]}") != 0) return -1;
	return (int)off;
}

// ---- Updater helpers (zero shell invocation: fork + execvp only) ----

static int mkdir_p(const char *dir) {
	char tmp[PATH_MAX];
	size_t len = strlen(dir);
	if (len == 0 || len >= sizeof(tmp)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(tmp, dir, len + 1);
	while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int rm_rf(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
	if (!S_ISDIR(st.st_mode)) return unlink(path);

	DIR *d = opendir(path);
	if (!d) return -1;
	struct dirent *ent;
	int rc = 0;
	while ((ent = readdir(d)) != NULL) {
		if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
		char child[PATH_MAX];
		int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
		if (n <= 0 || (size_t)n >= sizeof(child)) {
			rc = -1;
			continue;
		}
		if (rm_rf(child) != 0) rc = -1;
	}
	closedir(d);
	if (rmdir(path) != 0) rc = -1;
	return rc;
}

static int run_exec(const char *cwd, const char *stdout_path, char *const argv[], char *err, size_t err_cap) {
	pid_t pid = fork();
	if (pid < 0) {
		set_err(err, err_cap, "fork failed for %s: %s", argv[0], strerror(errno));
		return -1;
	}
	if (pid == 0) {
		if (cwd && *cwd && chdir(cwd) != 0) _exit(126);
		if (stdout_path && *stdout_path) {
			int out_fd = open(stdout_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
			if (out_fd < 0) _exit(126);
			if (dup2(out_fd, STDOUT_FILENO) < 0) _exit(126);
			close(out_fd);
		}
		execvp(argv[0], argv);
		_exit(127);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0) {
		if (errno == EINTR) continue;
		set_err(err, err_cap, "waitpid failed for %s: %s", argv[0], strerror(errno));
		return -1;
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		if (WIFEXITED(status)) {
			set_err(err, err_cap, "command '%s' exited with status %d", argv[0], WEXITSTATUS(status));
		} else if (WIFSIGNALED(status)) {
			set_err(err, err_cap, "command '%s' killed by signal %d", argv[0], WTERMSIG(status));
		} else {
			set_err(err, err_cap, "command '%s' failed", argv[0]);
		}
		return -1;
	}
	return 0;
}

static int copy_regular_file(const char *src, const char *dst, mode_t mode) {
	int in_fd = open(src, O_RDONLY);
	if (in_fd < 0) return -1;
	int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode & 0644);
	if (out_fd < 0) {
		close(in_fd);
		return -1;
	}
	uint8_t buf[32768];
	int rc = 0;
	for (;;) {
		ssize_t r = read(in_fd, buf, sizeof(buf));
		if (r < 0) {
			if (errno == EINTR) continue;
			rc = -1;
			break;
		}
		if (r == 0) break;
		size_t off = 0;
		while (off < (size_t)r) {
			ssize_t w = write(out_fd, buf + off, (size_t)r - off);
			if (w < 0) {
				if (errno == EINTR) continue;
				rc = -1;
				break;
			}
			off += (size_t)w;
		}
		if (rc != 0) break;
	}
	if (close(out_fd) != 0) rc = -1;
	close(in_fd);
	return rc;
}

// Copy only regular files and directories (ignoring symlinks and special files) from `src` to `dst`.
static int copy_regular_tree(const char *src, const char *dst, uint32_t *file_count) {
	struct stat st;
	if (lstat(src, &st) != 0) return -1;
	if (S_ISREG(st.st_mode)) {
		if (copy_regular_file(src, dst, st.st_mode) != 0) return -1;
		(*file_count)++;
		return 0;
	}
	if (!S_ISDIR(st.st_mode)) return 0;
	if (mkdir(dst, 0755) != 0 && errno != EEXIST) return -1;

	DIR *d = opendir(src);
	if (!d) return -1;
	struct dirent *ent;
	int rc = 0;
	while ((ent = readdir(d)) != NULL) {
		if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
		char s_child[PATH_MAX];
		char d_child[PATH_MAX];
		int sn = snprintf(s_child, sizeof(s_child), "%s/%s", src, ent->d_name);
		int dn = snprintf(d_child, sizeof(d_child), "%s/%s", dst, ent->d_name);
		if (sn <= 0 || (size_t)sn >= sizeof(s_child) || dn <= 0 || (size_t)dn >= sizeof(d_child)) {
			rc = -1;
			break;
		}
		if (copy_regular_tree(s_child, d_child, file_count) != 0) {
			rc = -1;
			break;
		}
	}
	closedir(d);
	return rc;
}

struct vendor_compress_ctx {
	int has_zstd;
	int has_brotli;
	int has_gzip;
	char zstd_bin[PATH_MAX];
	char brotli_bin[PATH_MAX];
	char gzip_bin[PATH_MAX];
};

static int compress_tree(const char *dir, const struct vendor_compress_ctx *ctx, char *err, size_t err_cap) {
	DIR *d = opendir(dir);
	if (!d) {
		set_err(err, err_cap, "opendir(%s) failed: %s", dir, strerror(errno));
		return -1;
	}
	struct dirent *ent;
	int rc = 0;
	while ((ent = readdir(d)) != NULL) {
		if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..")) continue;
		char child[PATH_MAX];
		int n = snprintf(child, sizeof(child), "%s/%s", dir, ent->d_name);
		if (n <= 0 || (size_t)n >= sizeof(child)) continue;
		struct stat st;
		if (lstat(child, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			if (compress_tree(child, ctx, err, err_cap) != 0) {
				rc = -1;
				break;
			}
			continue;
		}
		if (!S_ISREG(st.st_mode) || st.st_size == 0 || !is_compressible(child)) continue;

		char path_copy[PATH_MAX];
		snprintf(path_copy, sizeof(path_copy), "%s", child);

		if (ctx->has_zstd) {
			char out[PATH_MAX];
			int on = snprintf(out, sizeof(out), "%s.zst", child);
			if (on > 0 && (size_t)on < sizeof(out)) {
				char bin[PATH_MAX];
				char f1[] = "-q";
				char f2[] = "-f";
				char f3[] = "-11";
				char f4[] = "-o";
				char sep[] = "--";
				snprintf(bin, sizeof(bin), "%s", ctx->zstd_bin);
				char *argv[] = {bin, f1, f2, f3, f4, out, sep, path_copy, NULL};
				if (run_exec(NULL, NULL, argv, err, err_cap) != 0) {
					rc = -1;
					break;
				}
			}
		}
		if (ctx->has_brotli) {
			char out[PATH_MAX];
			int on = snprintf(out, sizeof(out), "%s.br", child);
			if (on > 0 && (size_t)on < sizeof(out)) {
				char bin[PATH_MAX];
				char f1[] = "-f";
				char f2[] = "-q";
				char f3[] = "9";
				char f4[] = "-o";
				char sep[] = "--";
				snprintf(bin, sizeof(bin), "%s", ctx->brotli_bin);
				char *argv[] = {bin, f1, f2, f3, f4, out, sep, path_copy, NULL};
				if (run_exec(NULL, NULL, argv, err, err_cap) != 0) {
					rc = -1;
					break;
				}
			}
		}
		if (ctx->has_gzip) {
			char out[PATH_MAX];
			int on = snprintf(out, sizeof(out), "%s.gz", child);
			if (on > 0 && (size_t)on < sizeof(out)) {
				char bin[PATH_MAX];
				char f1[] = "-9";
				char f2[] = "-c";
				char sep[] = "--";
				snprintf(bin, sizeof(bin), "%s", ctx->gzip_bin);
				char *argv[] = {bin, f1, f2, sep, path_copy, NULL};
				if (run_exec(NULL, out, argv, err, err_cap) != 0) {
					unlink(out);
					rc = -1;
					break;
				}
			}
		}
	}
	closedir(d);
	return rc;
}

static int find_first_tgz(const char *dir, char *out, size_t cap) {
	DIR *d = opendir(dir);
	if (!d) return -1;
	struct dirent *ent;
	int found = -1;
	while ((ent = readdir(d)) != NULL) {
		if (has_ext_ci(ent->d_name, ".tgz")) {
			int n = snprintf(out, cap, "%s/%s", dir, ent->d_name);
			if (n > 0 && (size_t)n < cap) found = 0;
			break;
		}
	}
	closedir(d);
	return found;
}

static int fetch_pkg_tarball(const vendor_pkg_spec *sp, const char *stage_dir, char *tgz_out, size_t tgz_cap,
                             char *ver_out, size_t ver_cap, char *err, size_t err_cap) {
	char npm_bin[PATH_MAX];
	char curl_bin[PATH_MAX];
	if (hw_bake_find_in_path("npm", npm_bin, sizeof(npm_bin))) {
		char sub[] = "pack";
		char spec[256];
		snprintf(spec, sizeof(spec), "%s@latest", sp->npm_package);
		char *argv[] = {npm_bin, sub, spec, NULL};
		if (run_exec(stage_dir, NULL, argv, err, err_cap) != 0) return -1;
		if (find_first_tgz(stage_dir, tgz_out, tgz_cap) != 0) {
			set_err(err, err_cap, "npm pack produced no .tgz for %s", sp->npm_package);
			return -1;
		}
		return 0;
	}

	if (hw_bake_find_in_path("curl", curl_bin, sizeof(curl_bin))) {
		char meta_path[PATH_MAX];
		int mn = snprintf(meta_path, sizeof(meta_path), "%s/meta.json", stage_dir);
		if (mn <= 0 || (size_t)mn >= sizeof(meta_path)) {
			set_err(err, err_cap, "staging path too long");
			return -1;
		}
		char url[512];
		snprintf(url, sizeof(url), "https://registry.npmjs.org/%s/latest", sp->npm_package);
		char f1[] = "-fsSL";
		char f_proto[] = "--proto";
		char f_https[] = "=https";
		char f_redir[] = "--proto-redir";
		char f_glob[] = "--globoff";
		char f2[] = "-o";
		char sep[] = "--";
		char *argv1[] = {curl_bin, f1, f_proto, f_https, f_redir, f_https, f_glob, f2, meta_path, sep, url, NULL};
		if (run_exec(NULL, NULL, argv1, err, err_cap) != 0) return -1;

		char *meta = read_small_file(meta_path, VENDOR_JSON_READ_MAX * 4);
		if (!meta) {
			set_err(err, err_cap, "failed to read npm registry metadata for %s", sp->npm_package);
			return -1;
		}
		const char *end = meta + strlen(meta);
		const char *v = find_json_key(meta, end, "version");
		if (v && *v == '"') parse_json_string(&v, ver_out, ver_cap);

		char tarball_url[1024] = {0};
		const char *dist = find_json_key(meta, end, "dist");
		if (dist && *dist == '{') {
			const char *dend = find_json_obj_end(dist);
			if (dend) {
				const char *tb = find_json_key(dist, dend, "tarball");
				if (tb && *tb == '"') parse_json_string(&tb, tarball_url, sizeof(tarball_url));
			}
		}
		free(meta);

		int url_ok = (strncmp(tarball_url, "https://registry.npmjs.org/", 27) == 0);
		for (const char *u = tarball_url; url_ok && *u; u++) {
			if ((unsigned char)*u <= 0x20 || (unsigned char)*u >= 0x7f) url_ok = 0;
		}
		if (!url_ok) {
			set_err(err, err_cap, "npm registry metadata has disallowed tarball URL for %s", sp->npm_package);
			return -1;
		}
		int tn = snprintf(tgz_out, tgz_cap, "%s/%s.tgz", stage_dir, sp->name);
		if (tn <= 0 || (size_t)tn >= tgz_cap) {
			set_err(err, err_cap, "tarball path too long");
			return -1;
		}
		char *argv2[] = {curl_bin, f1, f_proto, f_https, f_redir, f_https, f_glob, f2, tgz_out, sep, tarball_url, NULL};
		if (run_exec(NULL, NULL, argv2, err, err_cap) != 0) return -1;
		return 0;
	}

	set_err(err, err_cap, "neither npm nor curl found on PATH");
	return -1;
}

static int write_versions_json(const char *base_dir, const vendor_pkg_state pkgs[HW_VENDOR_PKG_COUNT], char *err,
                               size_t err_cap) {
	char tmp_path[PATH_MAX];
	char dst_path[PATH_MAX];
	int tn = snprintf(tmp_path, sizeof(tmp_path), "%s/.versions.%ld.tmp", base_dir, (long)getpid());
	int dn = snprintf(dst_path, sizeof(dst_path), "%s/versions.json", base_dir);
	if (tn <= 0 || (size_t)tn >= sizeof(tmp_path) || dn <= 0 || (size_t)dn >= sizeof(dst_path)) {
		set_err(err, err_cap, "versions.json path too long");
		return -1;
	}

	char buf[4096];
	size_t off = 0;
	if (JSON_LIT(buf, sizeof(buf), &off, "{") != 0) {
		set_err(err, err_cap, "versions.json buffer overflow");
		return -1;
	}
	int wrote = 0;
	for (int i = 0; i < HW_VENDOR_PKG_COUNT; i++) {
		if (!pkgs[i].version[0] && pkgs[i].updated_at == 0) continue;
		if (wrote > 0 && JSON_LIT(buf, sizeof(buf), &off, ",") != 0) return -1;
		if (json_append_str_len(buf, sizeof(buf), &off, VENDOR_SPECS[i].name, VENDOR_SPECS[i].name_len) != 0) return -1;
		if (JSON_LIT(buf, sizeof(buf), &off, ":{\"version\":") != 0) return -1;
		if (json_append_str(buf, sizeof(buf), &off, pkgs[i].version) != 0) return -1;
		if (JSON_LIT(buf, sizeof(buf), &off, ",\"updated_at\":") != 0) return -1;
		if (json_append_i64(buf, sizeof(buf), &off, pkgs[i].updated_at) != 0) return -1;
		if (JSON_LIT(buf, sizeof(buf), &off, "}") != 0) return -1;
		wrote++;
	}
	if (JSON_LIT(buf, sizeof(buf), &off, "}\n") != 0) return -1;

	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		set_err(err, err_cap, "open(%s) failed: %s", tmp_path, strerror(errno));
		return -1;
	}
	size_t written = 0;
	while (written < off) {
		ssize_t w = write(fd, buf + written, off - written);
		if (w < 0) {
			if (errno == EINTR) continue;
			set_err(err, err_cap, "write(%s) failed: %s", tmp_path, strerror(errno));
			close(fd);
			unlink(tmp_path);
			return -1;
		}
		written += (size_t)w;
	}
	if (close(fd) != 0) {
		set_err(err, err_cap, "close(%s) failed: %s", tmp_path, strerror(errno));
		unlink(tmp_path);
		return -1;
	}
	if (rename(tmp_path, dst_path) != 0) {
		set_err(err, err_cap, "rename(%s -> %s) failed: %s", tmp_path, dst_path, strerror(errno));
		unlink(tmp_path);
		return -1;
	}
	return 0;
}

static int path_within_root(const char *root, const char *path) {
	size_t rlen = strlen(root);
	if (rlen == 0 || strncmp(path, root, rlen) != 0) return 0;
	return path[rlen] == '\0' || path[rlen] == '/';
}

static int update_single_pkg(const char *base_dir, const vendor_pkg_spec *sp, const struct vendor_compress_ctx *cctx,
                             const char *tar_bin, vendor_pkg_state *state, char *err, size_t err_cap) {
	char stage[PATH_MAX];
	char extract[PATH_MAX];
	char ready[PATH_MAX];
	long pid = (long)getpid();
	int sn = snprintf(stage, sizeof(stage), "%s/.staging.%ld", base_dir, pid);
	if (sn <= 0 || (size_t)sn >= sizeof(stage)) {
		set_err(err, err_cap, "staging path too long");
		return -1;
	}
	rm_rf(stage);
	if (mkdir(stage, 0755) != 0) {
		set_err(err, err_cap, "mkdir(%s) failed: %s", stage, strerror(errno));
		return -1;
	}

	int rc = -1;
	int en = snprintf(extract, sizeof(extract), "%s/extract", stage);
	int rn = snprintf(ready, sizeof(ready), "%s/ready", stage);
	if (en <= 0 || (size_t)en >= sizeof(extract) || rn <= 0 || (size_t)rn >= sizeof(ready)) {
		set_err(err, err_cap, "staging subpath too long");
		goto fail;
	}
	if (mkdir(extract, 0755) != 0 || mkdir(ready, 0755) != 0) {
		set_err(err, err_cap, "mkdir staging subdirs failed: %s", strerror(errno));
		goto fail;
	}

	char tgz[PATH_MAX];
	char version[64];
	version[0] = '\0';
	if (fetch_pkg_tarball(sp, stage, tgz, sizeof(tgz), version, sizeof(version), err, err_cap) != 0) goto fail;

	char tar_copy[PATH_MAX];
	char f_xzf[] = "-xzf";
	char f_dir[] = "-C";
	char f_no_owner[] = "--no-same-owner";
	char f_no_perm[] = "--no-same-permissions";
	char f_local[] = "--force-local";
	snprintf(tar_copy, sizeof(tar_copy), "%s", tar_bin);
	char *tar_argv[] = {tar_copy, f_local, f_no_owner, f_no_perm, f_xzf, tgz, f_dir, extract, NULL};
	if (run_exec(NULL, NULL, tar_argv, err, err_cap) != 0) goto fail;

	char extract_real[PATH_MAX];
	if (!hw_sys_realpath(extract, extract_real, sizeof(extract_real))) {
		set_err(err, err_cap, "failed to resolve extract directory");
		goto fail;
	}
	char pkg_dir[PATH_MAX];
	int pn = snprintf(pkg_dir, sizeof(pkg_dir), "%s/package", extract_real);
	struct stat pkg_st;
	if (pn <= 0 || (size_t)pn >= sizeof(pkg_dir) || lstat(pkg_dir, &pkg_st) != 0 || !S_ISDIR(pkg_st.st_mode)) {
		set_err(err, err_cap, "extracted archive for %s has no real package directory", sp->name);
		goto fail;
	}

	char pkg_json_path[PATH_MAX];
	char pkg_json_real[PATH_MAX];
	int jn = snprintf(pkg_json_path, sizeof(pkg_json_path), "%s/package.json", pkg_dir);
	if (jn > 0 && (size_t)jn < sizeof(pkg_json_path) &&
	    hw_sys_realpath(pkg_json_path, pkg_json_real, sizeof(pkg_json_real)) &&
	    path_within_root(extract_real, pkg_json_real)) {
		char *pjson = read_small_file(pkg_json_real, VENDOR_JSON_READ_MAX);
		if (pjson) {
			const char *v = find_json_key(pjson, pjson + strlen(pjson), "version");
			if (v && *v == '"') parse_json_string(&v, version, sizeof(version));
			free(pjson);
		}
	}

	char src_root[PATH_MAX];
	char src_real[PATH_MAX];
	int dn = snprintf(src_root, sizeof(src_root), "%s/dist", pkg_dir);
	struct stat dst_st;
	if (dn <= 0 || (size_t)dn >= sizeof(src_root) || lstat(src_root, &dst_st) != 0 || !S_ISDIR(dst_st.st_mode) ||
	    !hw_sys_realpath(src_root, src_real, sizeof(src_real)) || !path_within_root(extract_real, src_real)) {
		snprintf(src_root, sizeof(src_root), "%s", pkg_dir);
		if (!hw_sys_realpath(src_root, src_real, sizeof(src_real)) || !path_within_root(extract_real, src_real)) {
			set_err(err, err_cap, "extracted archive for %s escaped staging directory", sp->name);
			goto fail;
		}
	}

	uint32_t files = 0;
	if (copy_regular_tree(src_real, ready, &files) != 0 || files == 0) {
		set_err(err, err_cap, "failed to copy regular asset files for %s (count=%u)", sp->name, files);
		goto fail;
	}

	if (compress_tree(ready, cctx, err, err_cap) != 0) goto fail;

	char target[PATH_MAX];
	char backup[PATH_MAX];
	int tn = snprintf(target, sizeof(target), "%s/%s", base_dir, sp->name);
	int bn = snprintf(backup, sizeof(backup), "%s/.old.%s.%ld", base_dir, sp->name, pid);
	if (tn <= 0 || (size_t)tn >= sizeof(target) || bn <= 0 || (size_t)bn >= sizeof(backup)) {
		set_err(err, err_cap, "target path too long");
		goto fail;
	}

	int had_old = 0;
	struct stat tst;
	if (lstat(target, &tst) == 0) {
		rm_rf(backup);
		if (rename(target, backup) != 0) {
			set_err(err, err_cap, "rename(%s -> %s) failed: %s", target, backup, strerror(errno));
			goto fail;
		}
		had_old = 1;
	}
	if (rename(ready, target) != 0) {
		set_err(err, err_cap, "rename(%s -> %s) failed: %s", ready, target, strerror(errno));
		if (had_old) rename(backup, target);
		goto fail;
	}
	if (had_old) rm_rf(backup);

	state->installed = 1;
	state->file_count = files;
	state->updated_at = (int64_t)time(NULL);
	snprintf(state->version, sizeof(state->version), "%s", version[0] ? version : "unknown");
	rc = 0;

fail:
	rm_rf(stage);
	return rc;
}

int hw_vendor_update(const char *base_dir, const char *pkg_filter, char *err, size_t err_cap) {
	const char *dir = (base_dir && *base_dir) ? base_dir : HW_VENDOR_DEFAULT_DIR;
	int filter_idx = -1;
	if (pkg_filter && *pkg_filter) {
		for (int i = 0; i < HW_VENDOR_PKG_COUNT; i++) {
			if (strcmp(pkg_filter, VENDOR_SPECS[i].name) == 0) {
				filter_idx = i;
				break;
			}
		}
		if (filter_idx < 0) {
			set_err(err, err_cap, "unknown vendor package '%s' (expected scramjet, epoxy, bare-mux, or libcurl)",
			        pkg_filter);
			return -1;
		}
	}

	char tar_bin[PATH_MAX];
	if (!hw_bake_find_in_path("tar", tar_bin, sizeof(tar_bin))) {
		set_err(err, err_cap, "tar not found on PATH");
		return -1;
	}

	if (mkdir_p(dir) != 0) {
		set_err(err, err_cap, "mkdir(%s) failed: %s", dir, strerror(errno));
		return -1;
	}

	// Preserve existing version metadata for packages not updated in this run.
	vendor_pkg_state states[HW_VENDOR_PKG_COUNT];
	memset(states, 0, sizeof(states));
	char ver_path[PATH_MAX];
	int vn = snprintf(ver_path, sizeof(ver_path), "%s/versions.json", dir);
	if (vn > 0 && (size_t)vn < sizeof(ver_path)) {
		char *json = read_small_file(ver_path, VENDOR_JSON_READ_MAX);
		if (json) {
			parse_versions_json(json, states);
			free(json);
		}
	}

	struct vendor_compress_ctx cctx;
	memset(&cctx, 0, sizeof(cctx));
	cctx.has_zstd = hw_bake_find_in_path("zstd", cctx.zstd_bin, sizeof(cctx.zstd_bin));
	cctx.has_brotli = hw_bake_find_in_path("brotli", cctx.brotli_bin, sizeof(cctx.brotli_bin));
	cctx.has_gzip = hw_bake_find_in_path("gzip", cctx.gzip_bin, sizeof(cctx.gzip_bin));

	for (int i = 0; i < HW_VENDOR_PKG_COUNT; i++) {
		if (filter_idx >= 0 && i != filter_idx) continue;
		if (update_single_pkg(dir, &VENDOR_SPECS[i], &cctx, tar_bin, &states[i], err, err_cap) != 0) return -1;
	}

	return write_versions_json(dir, states, err, err_cap);
}

#else

hw_vendor_store *hw_vendor_store_load(const char *base_dir, char *err, size_t err_cap) {
	(void)base_dir;
	if (err && err_cap > 0) err[0] = '\0';
	return NULL;
}

hw_vendor_store *hw_vendor_store_ref(hw_vendor_store *vs) {
	return vs;
}

void hw_vendor_store_unref(hw_vendor_store *vs) {
	(void)vs;
}

int hw_vendor_match_path(const hw_vendor_store *vs, const char *req_path, const char *accept_encoding,
                         hw_static_target *out) {
	(void)vs;
	(void)req_path;
	(void)accept_encoding;
	(void)out;
	return 0;
}

int hw_vendor_update(const char *base_dir, const char *pkg_filter, char *err, size_t err_cap) {
	(void)base_dir;
	(void)pkg_filter;
	if (err && err_cap > 0) snprintf(err, err_cap, "vendor asset updates are not supported on this platform");
	return -1;
}

int hw_vendor_status(const hw_vendor_store *vs, char *out_json, size_t cap) {
	(void)vs;
	if (!out_json || cap == 0) return -1;
	int n = snprintf(out_json, cap, "{\"packages\":[]}");
	return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

#endif
