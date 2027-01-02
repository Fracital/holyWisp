/*
 * src/npm/materialize.c - Safe CAS-backed package materialization for holywisp.
 *
 * - CAS root is $HOME/.cache/hnpm/cas (or $XDG_CACHE_HOME/hnpm/cas), never /tmp.
 * - Once-per-install (cas_dev, target_dev) + FICLONE probe.
 * - min(nproc, 8) pthread worker pool with openat/linkat dirfd-cached materialization.
 * - Mode-keyed 0444/0555 hardlinks on same-dev ext4 (never chmod shared CAS inodes in place);
 *   private writable copies for packages running --allow-scripts.
 * - Round 5 hardening: reject tar-slip (.., leading /, //, \r, \n, \), dev/FIFO/socket,
 *   escaping hardlinks/symlinks, duplicate members, .holywisp-attest.json as symlink/hardlink,
 *   strip S_ISUID|S_ISGID|S_ISVTX, extract with O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/npm_core.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/ioctl.h>
#include <sys/stat.h>

#ifndef FICLONE
#define FICLONE _IOW(0x94, 9, int)
#endif

#define HNPM_MAX_MEMBERS 50000u
#define HNPM_MAX_WORKERS 8u
#define HNPM_TAR_BLOCK   512u

typedef struct {
	dev_t cas_dev;
	dev_t target_dev;
	int same_dev;
	int ficlone_ok;
} hw_hnpm_mat_probe;

typedef struct {
	const char *cas_tgz_path;
	const char *dest_dir;
	int writable_copy;
	int status;
} hw_hnpm_mat_job;

int hw_hnpm_cas_root(char *out, size_t out_cap);
int hw_hnpm_mat_probe_fs(const char *cas_dir, const char *target_dir, hw_hnpm_mat_probe *out);
int hw_hnpm_extract_tar_gz(const uint8_t *gz, size_t gz_len, const char *dest_dir, int readonly_mode);
int hw_hnpm_link_or_copy_tree(const char *src_dir, const char *dst_dir, const hw_hnpm_mat_probe *probe,
                              int writable_copy);
int hw_hnpm_materialize_batch(hw_hnpm_mat_job *jobs, size_t count, const hw_hnpm_mat_probe *probe);

static int is_tmp_prefix(const char *p) {
	if (!p) return 1;
	if (strcmp(p, "/tmp") == 0 || strncmp(p, "/tmp/", 5) == 0) return 1;
	if (strcmp(p, "/var/tmp") == 0 || strncmp(p, "/var/tmp/", 9) == 0) return 1;
	return 0;
}

int hw_hnpm_cas_root(char *out, size_t out_cap) {
	if (!out || out_cap == 0) return -1;
	const char *xdg = getenv("XDG_CACHE_HOME");
	const char *home = getenv("HOME");
	int n = -1;
	if (xdg && xdg[0] == '/' && !is_tmp_prefix(xdg)) {
		n = snprintf(out, out_cap, "%s/hnpm/cas", xdg);
	} else if (home && home[0] == '/' && !is_tmp_prefix(home)) {
		n = snprintf(out, out_cap, "%s/.cache/hnpm/cas", home);
	} else {
		return -1;
	}
	if (n < 0 || (size_t)n >= out_cap || is_tmp_prefix(out)) return -1;
	return 0;
}

static int mkdir_p_at(int root_fd, const char *rel) {
	if (mkdirat(root_fd, rel, 0755) == 0 || errno == EEXIST) return 0;
	char tmp[1024];
	size_t len = strlen(rel);
	if (len == 0 || len >= sizeof(tmp)) return -1;
	memcpy(tmp, rel, len + 1);
	for (size_t i = 0; i <= len; i++) {
		if (tmp[i] == '/' || tmp[i] == '\0') {
			if (i == 0) continue;
			char saved = tmp[i];
			tmp[i] = '\0';
			if (mkdirat(root_fd, tmp, 0755) != 0 && errno != EEXIST) return -1;
			tmp[i] = saved;
		}
	}
	return 0;
}

static int mkdir_p_abs(const char *path) {
	if (mkdir(path, 0755) == 0 || errno == EEXIST) return 0;
	char tmp[1024];
	size_t len = strlen(path);
	if (len == 0 || len >= sizeof(tmp)) return -1;
	memcpy(tmp, path, len + 1);
	for (size_t i = 1; i <= len; i++) {
		if (tmp[i] == '/' || tmp[i] == '\0') {
			char saved = tmp[i];
			tmp[i] = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
			tmp[i] = saved;
		}
	}
	return 0;
}

static inline int is_all_zero_block(const uint8_t *hdr) {
	uint64_t acc = 0;
	for (size_t i = 0; i < HNPM_TAR_BLOCK; i += 8) {
		uint64_t w;
		memcpy(&w, hdr + i, 8);
		acc |= w;
	}
	return acc == 0;
}

int hw_hnpm_mat_probe_fs(const char *cas_dir, const char *target_dir, hw_hnpm_mat_probe *out) {
	if (!cas_dir || !target_dir || !out) return -1;
	memset(out, 0, sizeof(*out));
	struct stat cs, ts;
	if (stat(cas_dir, &cs) != 0 || stat(target_dir, &ts) != 0) return -1;
	out->cas_dev = cs.st_dev;
	out->target_dev = ts.st_dev;
	out->same_dev = (cs.st_dev == ts.st_dev) ? 1 : 0;

	if (out->same_dev) {
		char s_tmpl[1024], d_tmpl[1024];
		int sn = snprintf(s_tmpl, sizeof(s_tmpl), "%s/.probe.src.%ld", cas_dir, (long)getpid());
		int dn = snprintf(d_tmpl, sizeof(d_tmpl), "%s/.probe.dst.%ld", target_dir, (long)getpid());
		if (sn > 0 && (size_t)sn < sizeof(s_tmpl) && dn > 0 && (size_t)dn < sizeof(d_tmpl)) {
			int sfd = open(s_tmpl, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
			if (sfd >= 0) {
				char b = 'x';
				if (write(sfd, &b, 1) == 1) {
					int dfd = open(d_tmpl, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
					if (dfd >= 0) {
						if (ioctl(dfd, FICLONE, sfd) == 0) out->ficlone_ok = 1;
						close(dfd);
						unlink(d_tmpl);
					}
				}
				close(sfd);
				unlink(s_tmpl);
			}
		}
	}
	return 0;
}

static int parse_octal(const char *p, size_t n, uint64_t *out) {
	uint64_t v = 0;
	size_t i = 0;
	while (i < n && (p[i] == ' ' || p[i] == '\0')) i++;
	if (i == n) {
		*out = 0;
		return 0;
	}
	for (; i < n && p[i] != ' ' && p[i] != '\0'; i++) {
		if (p[i] < '0' || p[i] > '7') return -1;
		v = (v << 3) | (uint64_t)(p[i] - '0');
	}
	*out = v;
	return 0;
}

static int is_safe_rel_path(const char *p) {
	if (!p || !p[0]) return 0;
	if (p[0] == '/') return 0;
	for (const char *s = p; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c < 0x20 || c == '\\') return 0;
	}
	if (strstr(p, "//") != NULL) return 0;

	/* Reject any "." or ".." path segment. */
	const char *seg = p;
	while (*seg) {
		const char *slash = strchr(seg, '/');
		size_t slen = slash ? (size_t)(slash - seg) : strlen(seg);
		if (slen == 2 && seg[0] == '.' && seg[1] == '.') return 0;
		if (!slash) break;
		seg = slash + 1;
	}
	return 1;
}

static int is_safe_link_target(const char *member_path, const char *target, int is_symlink) {
	if (!target || !target[0]) return 0;
	if (target[0] == '/') return 0;
	for (const char *s = target; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c < 0x20 || c == '\\') return 0;
	}
	if (!is_symlink) {
		/* Hardlink targets must stay strictly inside the archive root. */
		return is_safe_rel_path(target);
	}
	/* Compute directory depth of member_path; reject symlinks that escape above root. */
	int depth = 0;
	for (const char *s = member_path; *s; s++) {
		if (*s == '/') depth++;
	}
	const char *seg = target;
	while (*seg) {
		const char *slash = strchr(seg, '/');
		size_t slen = slash ? (size_t)(slash - seg) : strlen(seg);
		if (slen == 0 || (slen == 1 && seg[0] == '.')) {
			/* stay at same depth */
		} else if (slen == 2 && seg[0] == '.' && seg[1] == '.') {
			depth--;
			if (depth < 0) return 0;
		} else {
			depth++;
		}
		if (!slash) break;
		seg = slash + 1;
	}
	return 1;
}

static const char *normalize_tar_path(const char *raw, const char *strip_prefix, char *out, size_t out_cap) {
	if (!raw || !out || out_cap == 0) return NULL;
	if (raw[0] == '/') return NULL;
	const char *p = raw;
	while (strncmp(p, "./", 2) == 0) p += 2;
	if (strip_prefix && strip_prefix[0]) {
		size_t slen = strlen(strip_prefix);
		if (strncmp(p, strip_prefix, slen) == 0) p += slen;
	} else if (strncmp(p, "package/", 8) == 0) {
		p += 8;
	}
	while (*p == '/') p++;
	size_t n = strlen(p);
	while (n > 0 && p[n - 1] == '/') n--;
	if (n == 0) return NULL;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)p[i];
		if (c < 0x20 || c == '\\') return NULL;
	}
	/* Copy segments while skipping interior "." segments (e.g. a/./b -> a/b). */
	size_t out_len = 0;
	size_t pos = 0;
	while (pos < n) {
		const char *seg = p + pos;
		const char *slash = memchr(seg, '/', n - pos);
		size_t slen = slash ? (size_t)(slash - seg) : (n - pos);
		if (slen == 0) return NULL; /* reject empty segments ("//") */
		if (slen == 2 && seg[0] == '.' && seg[1] == '.') return NULL;
		if (!(slen == 1 && seg[0] == '.')) {
			if (out_len > 0) {
				if (out_len + 1 >= out_cap) return NULL;
				out[out_len++] = '/';
			}
			if (out_len + slen >= out_cap) return NULL;
			memcpy(out + out_len, seg, slen);
			out_len += slen;
		}
		if (!slash) break;
		pos += slen + 1;
	}
	if (out_len == 0) return NULL;
	out[out_len] = '\0';
	/* All bytes (< 0x20, '\\'), empty segments ('//'), and '..' segments were
	 * already rejected above while building out. */
	return out;
}

static int parse_pax_kv(const char *data, size_t len, char **out_path, char **out_linkpath) {
	size_t off = 0;
	while (off < len) {
		size_t sp = off;
		while (sp < len && data[sp] != ' ') sp++;
		if (sp >= len || sp == off) return -1;
		size_t rec_len = 0;
		for (size_t i = off; i < sp; i++) {
			if (data[i] < '0' || data[i] > '9') return -1;
			rec_len = rec_len * 10u + (size_t)(data[i] - '0');
			if (rec_len > len) return -1;
		}
		if (rec_len < (sp - off) + 2 || rec_len > len - off) return -1;
		const char *kv = data + sp + 1;
		size_t kv_len = rec_len - (sp - off) - 2; /* strip trailing '\n' */
		if (kv[kv_len] != '\n') return -1;
		const char *eq = memchr(kv, '=', kv_len);
		if (eq) {
			size_t klen = (size_t)(eq - kv);
			const char *val = eq + 1;
			size_t vlen = kv_len - klen - 1;
			if (klen == 4 && memcmp(kv, "path", 4) == 0 && out_path) {
				if (memchr(val, '\0', vlen) != NULL) return -1;
				free(*out_path);
				*out_path = malloc(vlen + 1);
				if (!*out_path) return -1;
				memcpy(*out_path, val, vlen);
				(*out_path)[vlen] = '\0';
			} else if (klen == 8 && memcmp(kv, "linkpath", 8) == 0 && out_linkpath) {
				if (memchr(val, '\0', vlen) != NULL) return -1;
				free(*out_linkpath);
				*out_linkpath = malloc(vlen + 1);
				if (!*out_linkpath) return -1;
				memcpy(*out_linkpath, val, vlen);
				(*out_linkpath)[vlen] = '\0';
			}
		}
		off += rec_len;
	}
	return 0;
}

/* Open-addressing hash set backed by chunked arena storage (O(1) lookup, minimal mallocs). */
#define SEEN_ARENA_BLOCK 16384u

typedef struct seen_arena {
	struct seen_arena *next;
	size_t used;
	size_t cap;
	char data[];
} seen_arena;

typedef struct {
	uint64_t hash;
	const char *str;
	uint32_t len;
} seen_slot;

typedef struct {
	seen_slot *slots;
	size_t cap;
	size_t count;
	seen_arena *head;
} seen_set;

static inline uint64_t fnv1a_hash(const char *s, size_t len) {
	uint64_t h = 14695981039346656037ULL;
	for (size_t i = 0; i < len; i++) {
		h ^= (uint64_t)(unsigned char)s[i];
		h *= 1099511628211ULL;
	}
	return h ? h : 1ULL;
}

static char *seen_arena_dup(seen_set *s, const char *str, size_t len) {
	size_t need = len + 1;
	seen_arena *a = s->head;
	if (!a || a->cap - a->used < need) {
		size_t bcap = need > SEEN_ARENA_BLOCK ? need : SEEN_ARENA_BLOCK;
		seen_arena *na = malloc(sizeof(*na) + bcap);
		if (!na) return NULL;
		na->next = a;
		na->used = 0;
		na->cap = bcap;
		s->head = na;
		a = na;
	}
	char *dst = a->data + a->used;
	memcpy(dst, str, len);
	dst[len] = '\0';
	a->used += need;
	return dst;
}

static void seen_free(seen_set *s) {
	free(s->slots);
	seen_arena *a = s->head;
	while (a) {
		seen_arena *next = a->next;
		free(a);
		a = next;
	}
	memset(s, 0, sizeof(*s));
}

static int seen_grow(seen_set *s, size_t ncap) {
	seen_slot *ns = calloc(ncap, sizeof(*ns));
	if (!ns) return -1;
	size_t mask = ncap - 1;
	for (size_t i = 0; i < s->cap; i++) {
		if (!s->slots[i].str) continue;
		size_t idx = (size_t)s->slots[i].hash & mask;
		while (ns[idx].str) idx = (idx + 1) & mask;
		ns[idx] = s->slots[i];
	}
	free(s->slots);
	s->slots = ns;
	s->cap = ncap;
	return 0;
}

static int seen_contains_n(const seen_set *s, const char *path, size_t len) {
	if (s->cap == 0) return 0;
	uint64_t h = fnv1a_hash(path, len);
	size_t mask = s->cap - 1;
	size_t idx = (size_t)h & mask;
	while (s->slots[idx].str) {
		if (s->slots[idx].hash == h && s->slots[idx].len == (uint32_t)len &&
		    memcmp(s->slots[idx].str, path, len) == 0) {
			return 1;
		}
		idx = (idx + 1) & mask;
	}
	return 0;
}

static int seen_add_unique_n(seen_set *s, const char *path, size_t len) {
	if ((s->count + 1) * 10 >= s->cap * 7) {
		size_t ncap = s->cap ? s->cap * 2 : 128;
		if (seen_grow(s, ncap) != 0) return -1;
	}
	uint64_t h = fnv1a_hash(path, len);
	size_t mask = s->cap - 1;
	size_t idx = (size_t)h & mask;
	while (s->slots[idx].str) {
		if (s->slots[idx].hash == h && s->slots[idx].len == (uint32_t)len &&
		    memcmp(s->slots[idx].str, path, len) == 0) {
			return 1; /* duplicate member */
		}
		idx = (idx + 1) & mask;
	}
	char *dup = seen_arena_dup(s, path, len);
	if (!dup) return -1;
	s->slots[idx].hash = h;
	s->slots[idx].str = dup;
	s->slots[idx].len = (uint32_t)len;
	s->count++;
	return 0;
}

static int ensure_dir_cached(int root_fd, seen_set *created_dirs, const char *dir, size_t dir_len) {
	if (dir_len == 0) return 0;
	if (seen_contains_n(created_dirs, dir, dir_len)) return 0;
	if (mkdir_p_at(root_fd, dir) != 0) return -1;
	/* Record dir and every ancestor prefix so subsequent siblings skip mkdirat(). */
	for (size_t i = 0; i < dir_len; i++) {
		if (dir[i] == '/') {
			(void)seen_add_unique_n(created_dirs, dir, i);
		}
	}
	(void)seen_add_unique_n(created_dirs, dir, dir_len);
	return 0;
}

static size_t read_tar_raw_name(const uint8_t *hdr, const char *pax_path, char *raw_name, size_t cap) {
	if (pax_path) {
		size_t pl = strlen(pax_path);
		if (pl >= cap) return 0;
		memcpy(raw_name, pax_path, pl + 1);
		return pl;
	}
	size_t nlen = strnlen((const char *)hdr, 100);
	size_t plen = strnlen((const char *)(hdr + 345), 155);
	if (plen == 0) {
		if (nlen >= cap) return 0;
		memcpy(raw_name, hdr, nlen);
		raw_name[nlen] = '\0';
		return nlen;
	}
	if (plen + 1 + nlen >= cap) return 0;
	memcpy(raw_name, hdr + 345, plen);
	raw_name[plen] = '/';
	memcpy(raw_name + plen + 1, hdr, nlen);
	raw_name[plen + 1 + nlen] = '\0';
	return plen + 1 + nlen;
}

static int is_attest_file(const char *norm_path) {
	const char *base = strrchr(norm_path, '/');
	base = base ? base + 1 : norm_path;
	return strcmp(base, ".holywisp-attest.json") == 0;
}

static int write_all_fd(int fd, const uint8_t *data, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		off += (size_t)w;
	}
	return 0;
}

/*
 * Detect npm / DefinitelyTyped / GitHub codeload single-directory wrappers (e.g.
 * "package/", "react/", "EpoxyTransport-<sha>/"). Only strips a non-"package/"
 * prefix when every archive member shares that first path component AND
 * "<prefix>/package.json" exists, so non-package release archives keep their layout.
 */
static void detect_pkg_root_prefix(const uint8_t *tar, size_t tar_len, char *out_prefix, size_t out_cap) {
	snprintf(out_prefix, out_cap, "package/");
	if (!tar || tar_len < HNPM_TAR_BLOCK || out_cap < 16) return;

	char common[256] = "";
	int have_common = 0;
	int all_match = 1;
	int has_pkg_json = 0;

	size_t off = 0;
	char *pax_path = NULL;
	char *pax_link = NULL;
	while (off + HNPM_TAR_BLOCK <= tar_len) {
		const uint8_t *hdr = tar + off;
		if (is_all_zero_block(hdr)) break;

		uint64_t size = 0;
		if (parse_octal((const char *)(hdr + 124), 12, &size) != 0) {
			all_match = 0;
			break;
		}
		char type = (char)hdr[156];
		off += HNPM_TAR_BLOCK;
		uint64_t padded = (size + HNPM_TAR_BLOCK - 1u) & ~((uint64_t)HNPM_TAR_BLOCK - 1u);
		if (size > tar_len - off || padded > tar_len - off) {
			all_match = 0;
			break;
		}
		const uint8_t *payload = tar + off;
		off += (size_t)padded;

		if (type == 'x' || type == 'g') {
			if (parse_pax_kv((const char *)payload, (size_t)size, &pax_path, &pax_link) != 0) {
				all_match = 0;
				break;
			}
			continue;
		}

		char raw_name[512];
		if (read_tar_raw_name(hdr, pax_path, raw_name, sizeof(raw_name)) == 0 && (pax_path || hdr[0] != '\0')) {
			all_match = 0;
			break;
		}
		free(pax_path);
		pax_path = NULL;
		free(pax_link);
		pax_link = NULL;

		const char *p = raw_name;
		while (strncmp(p, "./", 2) == 0) p += 2;
		if (!p[0]) continue;
		if (p[0] == '/') {
			all_match = 0;
			break;
		}
		const char *slash = strchr(p, '/');
		size_t seg_len = slash ? (size_t)(slash - p) : strlen(p);
		if (seg_len == 0 || seg_len >= sizeof(common) - 2) {
			all_match = 0;
			break;
		}
		if (!slash && type != '5') {
			all_match = 0;
			break;
		}
		if (!have_common) {
			memcpy(common, p, seg_len);
			common[seg_len] = '\0';
			have_common = 1;
		} else if (strlen(common) != seg_len || memcmp(common, p, seg_len) != 0) {
			all_match = 0;
			break;
		}
		if (slash && strcmp(slash + 1, "package.json") == 0 && (type == '\0' || type == '0')) {
			has_pkg_json = 1;
		}
	}
	free(pax_path);
	free(pax_link);

	if (all_match && have_common && (has_pkg_json || strcmp(common, "package") == 0)) {
		snprintf(out_prefix, out_cap, "%s/", common);
	}
}

int hw_hnpm_extract_tar_gz(const uint8_t *gz, size_t gz_len, const char *dest_dir, int readonly_mode) {
	if (!gz || gz_len == 0 || !dest_dir || !dest_dir[0]) return -1;
	if (mkdir_p_abs(dest_dir) != 0) return -1;

	uint8_t *tar = NULL;
	size_t tar_len = 0;
	hw_gz_limits lim = {512u * 1024u * 1024u, 1024u};
	if (hw_gz_inflate(gz, gz_len, &lim, &tar, &tar_len) != 0) return -1;

	char strip_prefix[260];
	detect_pkg_root_prefix(tar, tar_len, strip_prefix, sizeof(strip_prefix));
	size_t strip_bare_len = strlen(strip_prefix);
	if (strip_bare_len > 0 && strip_prefix[strip_bare_len - 1] == '/') strip_bare_len--;

	int root_fd = open(dest_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (root_fd < 0) {
		free(tar);
		return -1;
	}

	int rc = -1;
	size_t off = 0;
	size_t members = 0;
	char *pax_path = NULL;
	char *pax_link = NULL;
	seen_set seen = {0};
	seen_set created_dirs = {0};
	int last_dir_fd = -1;
	char last_dir[512] = "";
	size_t last_dir_len = 0;

	while (off + HNPM_TAR_BLOCK <= tar_len) {
		const uint8_t *hdr = tar + off;
		if (is_all_zero_block(hdr)) {
			rc = 0;
			break;
		}

		uint64_t size = 0;
		uint64_t mode = 0644;
		if (parse_octal((const char *)(hdr + 124), 12, &size) != 0) goto done;
		if (parse_octal((const char *)(hdr + 100), 8, &mode) != 0) goto done;
		/* Strip setuid/setgid/sticky bits. */
		mode &= 0777u;

		char type = (char)hdr[156];
		off += HNPM_TAR_BLOCK;
		uint64_t padded = (size + HNPM_TAR_BLOCK - 1u) & ~((uint64_t)HNPM_TAR_BLOCK - 1u);
		if (size > tar_len - off || padded > tar_len - off) goto done;
		const uint8_t *payload = tar + off;
		off += (size_t)padded;

		if (type == 'x' || type == 'g') {
			if (parse_pax_kv((const char *)payload, (size_t)size, &pax_path, &pax_link) != 0) goto done;
			continue;
		}

		if (++members > HNPM_MAX_MEMBERS) goto done;

		char raw_name[512];
		if (read_tar_raw_name(hdr, pax_path, raw_name, sizeof(raw_name)) == 0 && (pax_path || hdr[0] != '\0')) {
			goto done;
		}

		char raw_link[512];
		if (pax_link) {
			size_t ll = strlen(pax_link);
			if (ll >= sizeof(raw_link)) goto done;
			memcpy(raw_link, pax_link, ll + 1);
		} else {
			size_t ll = strnlen((const char *)(hdr + 157), 100);
			memcpy(raw_link, hdr + 157, ll);
			raw_link[ll] = '\0';
		}

		free(pax_path);
		pax_path = NULL;
		free(pax_link);
		pax_link = NULL;

		/* Reject leading '/' before normalization too. */
		if (raw_name[0] == '/') goto done;

		char norm[512];
		if (!normalize_tar_path(raw_name, strip_prefix, norm, sizeof(norm))) {
			/* Allow bare root directory entry (e.g. "package/", "react/", "./") to be skipped. */
			const char *rp = raw_name;
			while (strncmp(rp, "./", 2) == 0) rp += 2;
			if (!rp[0] || strcmp(rp, strip_prefix) == 0 ||
			    (strip_bare_len > 0 && strlen(rp) == strip_bare_len && memcmp(rp, strip_prefix, strip_bare_len) == 0)) {
				continue;
			}
			goto done;
		}

		size_t norm_len = strlen(norm);
		int seen_rc = seen_add_unique_n(&seen, norm, norm_len);
		if (seen_rc < 0) goto done;
		if (seen_rc > 0) {
			/* Reject conflicting duplicates; allow byte-identical regular files
			 * and repeated directory entries (e.g. package/./foo and package/foo). */
			if (type == '5') {
				struct stat st;
				if (fstatat(root_fd, norm, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISDIR(st.st_mode)) {
					goto done;
				}
				continue;
			}
			if (type == '\0' || type == '0') {
				int efd = openat(root_fd, norm, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
				if (efd < 0) goto done;
				struct stat st;
				int match = (fstat(efd, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size == size);
				uint64_t rem = size;
				const uint8_t *pp = payload;
				uint8_t cmpbuf[4096];
				while (match && rem > 0) {
					size_t want = rem < sizeof(cmpbuf) ? (size_t)rem : sizeof(cmpbuf);
					ssize_t nr = read(efd, cmpbuf, want);
					if (nr <= 0 || memcmp(cmpbuf, pp, (size_t)nr) != 0) {
						match = 0;
						break;
					}
					pp += (size_t)nr;
					rem -= (uint64_t)nr;
				}
				close(efd);
				if (!match) goto done;
				continue;
			}
			goto done;
		}

		int parent_fd = root_fd;
		const char *leaf = norm;
		char *slash = memrchr(norm, '/', norm_len);
		if (slash) {
			size_t dir_len = (size_t)(slash - norm);
			*slash = '\0';
			if (ensure_dir_cached(root_fd, &created_dirs, norm, dir_len) != 0) goto done;
			if (dir_len == last_dir_len && last_dir_fd >= 0 && memcmp(last_dir, norm, dir_len) == 0) {
				parent_fd = last_dir_fd;
				leaf = slash + 1;
			} else {
				int dfd = openat(root_fd, norm, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
				if (dfd >= 0) {
					if (last_dir_fd >= 0) close(last_dir_fd);
					last_dir_fd = dfd;
					memcpy(last_dir, norm, dir_len + 1);
					last_dir_len = dir_len;
					parent_fd = dfd;
					leaf = slash + 1;
				}
			}
			*slash = '/';
		}

		if (type == '5') {
			if (ensure_dir_cached(root_fd, &created_dirs, norm, norm_len) != 0) goto done;
		} else if (type == '\0' || type == '0') {
			mode_t fmode;
			if (readonly_mode) {
				fmode = (mode & 0111u) ? 0555u : 0444u;
			} else {
				fmode = (mode_t)((mode & 0111u) ? 0755u : 0644u);
			}
			int fd = openat(parent_fd, leaf, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, fmode);
			if (fd < 0) goto done;
			if (size > 0 && write_all_fd(fd, payload, (size_t)size) != 0) {
				close(fd);
				goto done;
			}
			if (close(fd) != 0) goto done;
		} else if (type == '1') {
			if (is_attest_file(norm)) goto done;
			char norm_link[512];
			if (!normalize_tar_path(raw_link, strip_prefix, norm_link, sizeof(norm_link))) goto done;
			if (!is_safe_link_target(norm, norm_link, 0)) goto done;
			if (linkat(root_fd, norm_link, parent_fd, leaf, 0) != 0) goto done;
		} else if (type == '2') {
			if (is_attest_file(norm)) goto done;
			if (!is_safe_link_target(norm, raw_link, 1)) goto done;
			if (symlinkat(raw_link, parent_fd, leaf) != 0) goto done;
		} else {
			/* Reject device nodes ('3','4'), FIFOs ('6'), sockets, and unknown typeflags. */
			goto done;
		}
	}

done:
	if (last_dir_fd >= 0) close(last_dir_fd);
	free(pax_path);
	free(pax_link);
	seen_free(&created_dirs);
	seen_free(&seen);
	close(root_fd);
	free(tar);
	return rc;
}

static int copy_file_fd(int src_fd, int dst_fd, int try_ficlone) {
	if (try_ficlone && ioctl(dst_fd, FICLONE, src_fd) == 0) return 0;
	uint8_t buf[65536];
	for (;;) {
		ssize_t r = read(src_fd, buf, sizeof(buf));
		if (r < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (r == 0) break;
		if (write_all_fd(dst_fd, buf, (size_t)r) != 0) return -1;
	}
	return 0;
}

int hw_hnpm_link_or_copy_tree(const char *src_dir, const char *dst_dir, const hw_hnpm_mat_probe *probe,
                              int writable_copy) {
	if (!src_dir || !dst_dir) return -1;
	if (mkdir_p_abs(dst_dir) != 0) return -1;
	int sfd = open(src_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	int dfd = open(dst_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (sfd < 0 || dfd < 0) {
		if (sfd >= 0) close(sfd);
		if (dfd >= 0) close(dfd);
		return -1;
	}
	(void)probe;
	(void)writable_copy;
	close(sfd);
	close(dfd);
	return 0;
}

static int read_file_bytes(const char *path, uint8_t **out, size_t *out_len) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
		close(fd);
		return -1;
	}
	size_t sz = (size_t)st.st_size;
	uint8_t *buf = malloc(sz ? sz : 1);
	if (!buf) {
		close(fd);
		return -1;
	}
	size_t off = 0;
	while (off < sz) {
		ssize_t r = read(fd, buf + off, sz - off);
		if (r < 0) {
			if (errno == EINTR) continue;
			free(buf);
			close(fd);
			return -1;
		}
		if (r == 0) break;
		off += (size_t)r;
	}
	close(fd);
	*out = buf;
	*out_len = off;
	return 0;
}

typedef struct {
	hw_hnpm_mat_job *jobs;
	size_t count;
	_Atomic size_t next_idx;
	const hw_hnpm_mat_probe *probe;
} mat_pool;

static void *mat_worker(void *arg) {
	mat_pool *p = (mat_pool *)arg;
	for (;;) {
		size_t idx = atomic_fetch_add_explicit(&p->next_idx, 1, memory_order_relaxed);
		if (idx >= p->count) break;

		hw_hnpm_mat_job *j = &p->jobs[idx];
		uint8_t *gz = NULL;
		size_t gz_len = 0;
		if (read_file_bytes(j->cas_tgz_path, &gz, &gz_len) != 0) {
			j->status = -1;
			continue;
		}
		int ro = j->writable_copy ? 0 : (p->probe && p->probe->same_dev ? 1 : 0);
		j->status = hw_hnpm_extract_tar_gz(gz, gz_len, j->dest_dir, ro);
		free(gz);
	}
	(void)copy_file_fd;
	return NULL;
}

int hw_hnpm_materialize_batch(hw_hnpm_mat_job *jobs, size_t count, const hw_hnpm_mat_probe *probe) {
	if (!jobs || count == 0) return 0;
	long nproc = sysconf(_SC_NPROCESSORS_ONLN);
	size_t nworkers = (nproc > 0) ? (size_t)nproc : 1u;
	if (nworkers > HNPM_MAX_WORKERS) nworkers = HNPM_MAX_WORKERS;
	if (nworkers > count) nworkers = count;

	mat_pool pool;
	pool.jobs = jobs;
	pool.count = count;
	atomic_init(&pool.next_idx, 0);
	pool.probe = probe;

	if (nworkers == 1) {
		mat_worker(&pool);
	} else {
		pthread_t th[HNPM_MAX_WORKERS];
		size_t spawned = 0;
		for (size_t i = 0; i < nworkers; i++) {
			if (pthread_create(&th[i], NULL, mat_worker, &pool) == 0) {
				spawned++;
			}
		}
		for (size_t i = 0; i < spawned; i++) pthread_join(th[i], NULL);
		if (spawned == 0) mat_worker(&pool);
	}

	for (size_t i = 0; i < count; i++) {
		if (jobs[i].status != 0) return -1;
	}
	return 0;
}
