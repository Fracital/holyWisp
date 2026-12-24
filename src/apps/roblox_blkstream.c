/*
 * apps/roblox_blkstream.c - In-process binary WebSocket block server for macOS XNU-WASM bundles.
 *
 * Serves 2 MiB SHA-256 content-addressed blocks from `<bundle_dir>/manifest.json` +
 * `<bundle_dir>/<chunkDir>/<sha256>.bin.br` directly over `/macos-studio/blk` inside holyWisp.
 * Uses runtime hw_sys_dlopen() for libbrotlidec.so.1 and libz.so.1 (no hard link dependencies).
 *
 * Wire format:
 *   Request (binary WS frame): one or more packed uint32_t LE words:
 *     bit 31:    1 = allow deflate-raw response if smaller than raw
 *     bits 0-30: block index
 *   Response (binary WS frame):
 *     bytes 0-3: uint32_t LE block index
 *     byte 4:    flags (0 = raw, 1 = deflate-raw, 2 = sparse zero)
 *     bytes 5+:  payload
 */
#include "roblox_blkstream.h"

#include "holywisp/log.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#define BLK_FLAG_RAW     0u
#define BLK_FLAG_DEFLATE 1u
#define BLK_FLAG_ZERO    2u
#define BLK_WANT_DEFLATE 0x80000000u
#define BLK_IDX_MASK     0x7fffffffu
#define BLK_HDR_LEN      5u

#define BLK_DEFAULT_BUNDLE_DIR "/home/dev/src/xnu-metal-unkernel/work/os-bundle"
#define BLK_DEFAULT_MOUNT_PATH "/macos-studio/blk"
#define BLK_MAX_MANIFEST_BYTES (64L * 1024L * 1024L)
#define BLK_Z_OK               0
#define BLK_Z_STREAM_END       1
#define BLK_Z_BEST_SPEED       1
#define BLK_Z_DEFLATED         8
#define BLK_Z_DEFAULT_STRATEGY 0
#define BLK_Z_FINISH           4

// Matches zlib's z_stream layout on LP64 and LLP64 without requiring zlib.h.
typedef struct blk_z_stream {
	const uint8_t *next_in;
	unsigned int avail_in;
	unsigned long total_in;
	uint8_t *next_out;
	unsigned int avail_out;
	unsigned long total_out;
	const char *msg;
	void *state;
	void *(*zalloc)(void *, unsigned int, unsigned int);
	void (*zfree)(void *, void *);
	void *opaque;
	int data_type;
	unsigned long adler;
	unsigned long reserved;
} blk_z_stream;

typedef int (*brotli_decompress_fn)(size_t encoded_size, const uint8_t *encoded_buffer, size_t *decoded_size,
                                    uint8_t *decoded_buffer);
typedef const char *(*zlib_version_fn)(void);
typedef int (*zlib_deflate_init2_fn)(blk_z_stream *strm, int level, int method, int window_bits, int mem_level,
                                     int strategy, const char *version, int stream_size);
typedef int (*zlib_deflate_fn)(blk_z_stream *strm, int flush);
typedef int (*zlib_deflate_reset_fn)(blk_z_stream *strm);
typedef int (*zlib_deflate_end_fn)(blk_z_stream *strm);

typedef struct blk_codec_api {
	void *brotli_dl;
	void *zlib_dl;
	brotli_decompress_fn brotli_decompress;
	zlib_version_fn zlib_version;
	zlib_deflate_init2_fn deflate_init2;
	zlib_deflate_fn deflate;
	zlib_deflate_reset_fn deflate_reset;
	zlib_deflate_end_fn deflate_end;
	int brotli_ready;
	int zlib_ready;
} blk_codec_api;

static pthread_once_t g_codec_once = PTHREAD_ONCE_INIT;
static blk_codec_api g_codec;

static int load_sym(void *dl, const char *name, void *fn_out) {
	void *sym = hw_sys_dlsym(dl, name);
	if (!sym) return -1;
	memcpy(fn_out, &sym, sizeof(sym));
	return 0;
}

static void init_codecs_once(void) {
	void *bdl = hw_sys_dlopen("libbrotlidec.so.1");
	if (!bdl) bdl = hw_sys_dlopen("libbrotlidec.so");
	if (bdl) {
		if (load_sym(bdl, "BrotliDecoderDecompress", &g_codec.brotli_decompress) == 0) {
			g_codec.brotli_dl = bdl;
			g_codec.brotli_ready = 1;
		} else {
			hw_sys_dlclose(bdl);
		}
	}

	void *zdl = hw_sys_dlopen("libz.so.1");
	if (!zdl) zdl = hw_sys_dlopen("libz.so");
	if (zdl) {
		if (load_sym(zdl, "zlibVersion", &g_codec.zlib_version) == 0 &&
		    load_sym(zdl, "deflateInit2_", &g_codec.deflate_init2) == 0 &&
		    load_sym(zdl, "deflate", &g_codec.deflate) == 0 && load_sym(zdl, "deflateEnd", &g_codec.deflate_end) == 0) {
			(void)load_sym(zdl, "deflateReset", &g_codec.deflate_reset);
			g_codec.zlib_dl = zdl;
			g_codec.zlib_ready = 1;
		} else {
			hw_sys_dlclose(zdl);
		}
	}
}

#define BLK_DEFAULT_CACHE_MB 512u
#define BLK_MAX_CACHE_MB     2048u
#define BLK_LRU_BUCKETS      2048u

typedef struct blk_lru_entry {
	char hash[65];
	uint8_t want_deflate;
	uint8_t flags;
	uint8_t evicted;
	uint32_t refs;
	uint8_t *payload;
	size_t payload_len;
	struct blk_lru_entry *hnext;
	struct blk_lru_entry *prev;
	struct blk_lru_entry *next;
} blk_lru_entry;

typedef struct blk_state {
	pthread_rwlock_t lock;
	pthread_mutex_t cache_mu;
	blk_lru_entry *buckets[BLK_LRU_BUCKETS];
	blk_lru_entry *lru_head;
	blk_lru_entry *lru_tail;
	size_t cache_bytes;
	size_t cache_max_bytes;
	uint64_t cache_hits;
	uint64_t cache_misses;
	char bundle_dir[PATH_MAX];
	char chunk_dir[128];
	char mount_path[256];
	uint64_t virtual_size;
	uint32_t chunk_size;
	uint32_t total_blocks;
	char **hashes; // NULL for sparse zero blocks
} blk_state;

// Per-connection scratch buffers avoid 2 MiB mmap/munmap churn and lock contention on hot reads.
// Reuse a single initialized zlib deflate stream per connection to avoid ~256 KiB table alloc/free per block.
typedef struct blk_conn_ctx {
	uint8_t *br_buf;
	size_t br_cap;
	uint8_t *raw_buf; // BLK_HDR_LEN + chunk_size
	size_t raw_cap;
	uint8_t *def_buf; // BLK_HDR_LEN + chunk_size + 65536
	size_t def_cap;
	blk_z_stream z_strm;
	int z_inited;
} blk_conn_ctx;

static int is_valid_hex_hash(const char *s, size_t len) {
	if (len == 0 || len > 128) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return 0;
	}
	return 1;
}

static const char *find_json_key(const char *s, const char *key) {
	char needle[128];
	int n = snprintf(needle, sizeof(needle), "\"%s\"", key);
	if (n <= 0 || (size_t)n >= sizeof(needle)) return NULL;
	const char *p = strstr(s, needle);
	if (!p) return NULL;
	p += (size_t)n;
	while (*p && isspace((unsigned char)*p)) p++;
	if (*p != ':') return NULL;
	p++;
	while (*p && isspace((unsigned char)*p)) p++;
	return p;
}

static void free_hashes(blk_state *st) {
	if (!st || !st->hashes) return;
	for (uint32_t i = 0; i < st->total_blocks; i++) free(st->hashes[i]);
	free(st->hashes);
	st->hashes = NULL;
	st->total_blocks = 0;
}

static int load_manifest(blk_state *st, char *err, size_t err_cap) {
	char man_path[PATH_MAX + 32];
	int mn = snprintf(man_path, sizeof(man_path), "%s/manifest.json", st->bundle_dir);
	if (mn <= 0 || (size_t)mn >= sizeof(man_path)) {
		if (err && err_cap) snprintf(err, err_cap, "manifest path too long");
		return -1;
	}
	FILE *fp = fopen(man_path, "rb");
	if (!fp) {
		if (err && err_cap) snprintf(err, err_cap, "open %s: %s", man_path, strerror(errno));
		return -1;
	}
	if (fseek(fp, 0, SEEK_END) != 0) {
		fclose(fp);
		if (err && err_cap) snprintf(err, err_cap, "fseek %s failed", man_path);
		return -1;
	}
	long sz = ftell(fp);
	if (sz <= 0 || sz > BLK_MAX_MANIFEST_BYTES || fseek(fp, 0, SEEK_SET) != 0) {
		fclose(fp);
		if (err && err_cap) snprintf(err, err_cap, "invalid manifest size in %s", man_path);
		return -1;
	}
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(fp);
		if (err && err_cap) snprintf(err, err_cap, "out of memory reading manifest");
		return -1;
	}
	if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
		free(buf);
		fclose(fp);
		if (err && err_cap) snprintf(err, err_cap, "short read on %s", man_path);
		return -1;
	}
	buf[sz] = '\0';
	fclose(fp);

	snprintf(st->chunk_dir, sizeof(st->chunk_dir), "chunks");
	const char *p = find_json_key(buf, "virtualSize");
	if (p) st->virtual_size = strtoull(p, NULL, 10);
	p = find_json_key(buf, "chunkSize");
	if (p) st->chunk_size = (uint32_t)strtoul(p, NULL, 10);
	p = find_json_key(buf, "chunkDir");
	if (p && *p == '"') {
		p++;
		size_t i = 0;
		while (*p && *p != '"' && i + 1 < sizeof(st->chunk_dir)) {
			if (*p == '/' || *p == '\\') {
				free(buf);
				if (err && err_cap) snprintf(err, err_cap, "invalid chunkDir in manifest");
				return -1;
			}
			st->chunk_dir[i++] = *p++;
		}
		st->chunk_dir[i] = '\0';
	}
	if (st->chunk_size == 0 || st->virtual_size == 0) {
		free(buf);
		if (err && err_cap) snprintf(err, err_cap, "manifest missing virtualSize or chunkSize");
		return -1;
	}

	p = find_json_key(buf, "blocks");
	if (!p || *p != '[') {
		free(buf);
		if (err && err_cap) snprintf(err, err_cap, "manifest missing blocks array");
		return -1;
	}
	p++;

	size_t cap = (size_t)((st->virtual_size + st->chunk_size - 1) / st->chunk_size) + 16;
	st->hashes = calloc(cap, sizeof(char *));
	if (!st->hashes) {
		free(buf);
		if (err && err_cap) snprintf(err, err_cap, "out of memory allocating block table");
		return -1;
	}

	uint32_t count = 0;
	while (*p) {
		while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
		if (*p == ']' || *p == '\0') break;
		if (count >= cap) break;
		if (strncmp(p, "null", 4) == 0) {
			st->hashes[count++] = NULL;
			p += 4;
		} else if (*p == '"') {
			p++;
			const char *start = p;
			while (*p && *p != '"') p++;
			size_t hlen = (size_t)(p - start);
			if (*p == '"') p++;
			if (!is_valid_hex_hash(start, hlen)) {
				free_hashes(st);
				free(buf);
				if (err && err_cap) snprintf(err, err_cap, "invalid hash in manifest at block %u", count);
				return -1;
			}
			char *h = malloc(hlen + 1);
			if (!h) {
				free_hashes(st);
				free(buf);
				if (err && err_cap) snprintf(err, err_cap, "out of memory storing block hash");
				return -1;
			}
			memcpy(h, start, hlen);
			h[hlen] = '\0';
			st->hashes[count++] = h;
		} else {
			free_hashes(st);
			free(buf);
			if (err && err_cap) snprintf(err, err_cap, "unexpected token in blocks array at %u", count);
			return -1;
		}
	}
	st->total_blocks = count;
	free(buf);
	return 0;
}

static void parse_arg(blk_state *st, const char *arg) {
	if (!arg || !arg[0]) return;
	const char *p = arg;
	while (*p) {
		while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
		if (!*p) break;
		const char *eq = p;
		while (*eq && *eq != '=' && !isspace((unsigned char)*eq) && *eq != ',') eq++;
		if (*eq == '=') {
			size_t klen = (size_t)(eq - p);
			const char *val = eq + 1;
			const char *end = val;
			while (*end && !isspace((unsigned char)*end) && *end != ',') end++;
			size_t vlen = (size_t)(end - val);
			if (klen == 10 && strncmp(p, "bundle_dir", 10) == 0 && vlen > 0 && vlen < sizeof(st->bundle_dir)) {
				memcpy(st->bundle_dir, val, vlen);
				st->bundle_dir[vlen] = '\0';
			} else if (klen == 4 && strncmp(p, "path", 4) == 0 && vlen > 0 && vlen < sizeof(st->mount_path)) {
				memcpy(st->mount_path, val, vlen);
				st->mount_path[vlen] = '\0';
			} else if (klen == 8 && strncmp(p, "cache_mb", 8) == 0 && vlen > 0 && vlen < 16) {
				char mb_buf[16];
				memcpy(mb_buf, val, vlen);
				mb_buf[vlen] = '\0';
				char *ep = NULL;
				unsigned long mb = strtoul(mb_buf, &ep, 10);
				if (ep && *ep == '\0' && mb <= BLK_MAX_CACHE_MB) {
					st->cache_max_bytes = (size_t)mb * 1024u * 1024u;
				}
			}
			p = end;
		} else {
			while (*p && !isspace((unsigned char)*p) && *p != ',') p++;
		}
	}
}

static int read_exact_fd(int fd, uint8_t *dst, size_t n) {
	size_t off = 0;
	while (off < n) {
		ssize_t r = read(fd, dst + off, n - off);
		if (r < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (r == 0) return -1;
		off += (size_t)r;
	}
	return 0;
}

static void write_hdr(uint8_t out[BLK_HDR_LEN], uint32_t idx, uint8_t flags) {
	out[0] = (uint8_t)(idx & 0xffu);
	out[1] = (uint8_t)((idx >> 8) & 0xffu);
	out[2] = (uint8_t)((idx >> 16) & 0xffu);
	out[3] = (uint8_t)((idx >> 24) & 0xffu);
	out[4] = flags;
}

static uint32_t lru_bucket(const char *hash, uint8_t want_deflate) {
	uint32_t h = 2166136261u ^ (uint32_t)want_deflate;
	for (const char *p = hash; *p; p++) {
		h ^= (unsigned char)*p;
		h *= 16777619u;
	}
	return h % BLK_LRU_BUCKETS;
}

static void lru_unlink(blk_state *st, blk_lru_entry *e) {
	if (e->prev)
		e->prev->next = e->next;
	else
		st->lru_head = e->next;
	if (e->next)
		e->next->prev = e->prev;
	else
		st->lru_tail = e->prev;
	e->prev = e->next = NULL;
}

static void lru_push_front(blk_state *st, blk_lru_entry *e) {
	e->prev = NULL;
	e->next = st->lru_head;
	if (st->lru_head)
		st->lru_head->prev = e;
	else
		st->lru_tail = e;
	st->lru_head = e;
}

static void lru_remove_hash(blk_state *st, blk_lru_entry *e) {
	uint32_t b = lru_bucket(e->hash, e->want_deflate);
	blk_lru_entry **pp = &st->buckets[b];
	while (*pp) {
		if (*pp == e) {
			*pp = e->hnext;
			e->hnext = NULL;
			return;
		}
		pp = &(*pp)->hnext;
	}
}

static void lru_clear(blk_state *st) {
	pthread_mutex_lock(&st->cache_mu);
	blk_lru_entry *e = st->lru_head;
	while (e) {
		blk_lru_entry *next = e->next;
		free(e->payload);
		free(e);
		e = next;
	}
	memset(st->buckets, 0, sizeof(st->buckets));
	st->lru_head = st->lru_tail = NULL;
	st->cache_bytes = 0;
	pthread_mutex_unlock(&st->cache_mu);
}

static blk_lru_entry *lru_get_ref(blk_state *st, const char *hash, uint8_t want_deflate) {
	if (st->cache_max_bytes == 0 || !hash[0]) return NULL;
	pthread_mutex_lock(&st->cache_mu);
	uint32_t b = lru_bucket(hash, want_deflate);
	for (blk_lru_entry *e = st->buckets[b]; e; e = e->hnext) {
		if (e->want_deflate == want_deflate && strcmp(e->hash, hash) == 0) {
			e->refs++;
			lru_unlink(st, e);
			lru_push_front(st, e);
			st->cache_hits++;
			pthread_mutex_unlock(&st->cache_mu);
			return e;
		}
	}
	st->cache_misses++;
	pthread_mutex_unlock(&st->cache_mu);
	return NULL;
}

static void lru_release(blk_state *st, blk_lru_entry *e) {
	if (!e) return;
	int should_free = 0;
	pthread_mutex_lock(&st->cache_mu);
	if (e->refs > 0) e->refs--;
	if (e->evicted && e->refs == 0) should_free = 1;
	pthread_mutex_unlock(&st->cache_mu);
	if (should_free) {
		free(e->payload);
		free(e);
	}
}

static int lru_get_copy(blk_state *st, const char *hash, uint8_t want_deflate, uint8_t *out_flags, uint8_t *dst,
                        size_t dst_cap, size_t *out_len) {
	blk_lru_entry *e = lru_get_ref(st, hash, want_deflate);
	if (!e) return 0;
	int ok = 0;
	// Copy payload outside cache_mu so 2 MiB memcpy never stalls other worker threads.
	if (e->payload_len <= dst_cap) {
		memcpy(dst, e->payload, e->payload_len);
		*out_flags = e->flags;
		*out_len = e->payload_len;
		ok = 1;
	}
	lru_release(st, e);
	return ok;
}

static void lru_put(blk_state *st, const char *hash, uint8_t want_deflate, uint8_t flags, const uint8_t *payload,
                    size_t len) {
	if (st->cache_max_bytes == 0 || !hash[0] || len == 0 || len > st->cache_max_bytes) return;
	uint8_t *copy = malloc(len);
	if (!copy) return;
	memcpy(copy, payload, len);
	blk_lru_entry *e = calloc(1, sizeof(*e));
	if (!e) {
		free(copy);
		return;
	}
	snprintf(e->hash, sizeof(e->hash), "%s", hash);
	e->want_deflate = want_deflate;
	e->flags = flags;
	e->payload = copy;
	e->payload_len = len;

	pthread_mutex_lock(&st->cache_mu);
	uint32_t b = lru_bucket(hash, want_deflate);
	for (blk_lru_entry *cur = st->buckets[b]; cur; cur = cur->hnext) {
		if (cur->want_deflate == want_deflate && strcmp(cur->hash, hash) == 0) {
			pthread_mutex_unlock(&st->cache_mu);
			free(copy);
			free(e);
			return;
		}
	}
	blk_lru_entry *cand = st->lru_tail;
	while (cand && st->cache_bytes + len > st->cache_max_bytes) {
		blk_lru_entry *prev = cand->prev;
		if (cand->refs == 0) {
			lru_unlink(st, cand);
			lru_remove_hash(st, cand);
			st->cache_bytes -= cand->payload_len;
			cand->evicted = 1;
			free(cand->payload);
			free(cand);
		}
		cand = prev;
	}
	e->hnext = st->buckets[b];
	st->buckets[b] = e;
	lru_push_front(st, e);
	st->cache_bytes += len;
	pthread_mutex_unlock(&st->cache_mu);
}

static void serve_block(blk_state *st, blk_conn_ctx *ctx, hw_app_ws_conn *conn, uint32_t raw_req) {
	int want_deflate = (raw_req & BLK_WANT_DEFLATE) != 0;
	uint32_t idx = raw_req & BLK_IDX_MASK;
	uint8_t zero_hdr[BLK_HDR_LEN];
	char hash[65];
	char path[PATH_MAX + 256];
	uint32_t chunk_size = 0;

	pthread_rwlock_rdlock(&st->lock);
	if (idx >= st->total_blocks || !st->hashes[idx]) {
		pthread_rwlock_unlock(&st->lock);
		write_hdr(zero_hdr, idx, BLK_FLAG_ZERO);
		(void)conn->send(conn, HW_APP_WS_BINARY, zero_hdr, BLK_HDR_LEN);
		return;
	}
	snprintf(hash, sizeof(hash), "%s", st->hashes[idx]);
	int pn = snprintf(path, sizeof(path), "%s/%s/%s.bin.br", st->bundle_dir, st->chunk_dir, hash);
	chunk_size = st->chunk_size;
	pthread_rwlock_unlock(&st->lock);

	if (pn <= 0 || (size_t)pn >= sizeof(path) || ctx->raw_cap < BLK_HDR_LEN + (size_t)chunk_size) {
		write_hdr(zero_hdr, idx, BLK_FLAG_ZERO);
		(void)conn->send(conn, HW_APP_WS_BINARY, zero_hdr, BLK_HDR_LEN);
		return;
	}

	uint8_t hit_flags = 0;
	size_t hit_len = 0;
	if (lru_get_copy(st, hash, (uint8_t)(want_deflate ? 1 : 0), &hit_flags, ctx->def_buf + BLK_HDR_LEN,
	                 ctx->def_cap - BLK_HDR_LEN, &hit_len)) {
		write_hdr(ctx->def_buf, idx, hit_flags);
		(void)conn->send(conn, HW_APP_WS_BINARY, ctx->def_buf, BLK_HDR_LEN + hit_len);
		return;
	}

	int cfd = open(path, O_RDONLY | O_CLOEXEC);
	if (cfd < 0) {
		write_hdr(zero_hdr, idx, BLK_FLAG_ZERO);
		(void)conn->send(conn, HW_APP_WS_BINARY, zero_hdr, BLK_HDR_LEN);
		return;
	}
	struct stat fst;
	if (fstat(cfd, &fst) != 0 || fst.st_size <= 0 || (size_t)fst.st_size > ctx->br_cap) {
		close(cfd);
		write_hdr(zero_hdr, idx, BLK_FLAG_ZERO);
		(void)conn->send(conn, HW_APP_WS_BINARY, zero_hdr, BLK_HDR_LEN);
		return;
	}
	size_t br_len = (size_t)fst.st_size;
	if (read_exact_fd(cfd, ctx->br_buf, br_len) != 0) {
		close(cfd);
		write_hdr(zero_hdr, idx, BLK_FLAG_ZERO);
		(void)conn->send(conn, HW_APP_WS_BINARY, zero_hdr, BLK_HDR_LEN);
		return;
	}
	close(cfd);

	size_t dec_len = chunk_size;
	int brc = g_codec.brotli_decompress(br_len, ctx->br_buf, &dec_len, ctx->raw_buf + BLK_HDR_LEN);
	if (brc != 1) {
		write_hdr(zero_hdr, idx, BLK_FLAG_ZERO);
		(void)conn->send(conn, HW_APP_WS_BINARY, zero_hdr, BLK_HDR_LEN);
		return;
	}

	if (want_deflate && g_codec.zlib_ready && dec_len <= UINT_MAX) {
		int z_ready = 0;
		if (g_codec.deflate_reset) {
			if (!ctx->z_inited) {
				memset(&ctx->z_strm, 0, sizeof(ctx->z_strm));
				const char *zver = g_codec.zlib_version();
				if (g_codec.deflate_init2(&ctx->z_strm, BLK_Z_BEST_SPEED, BLK_Z_DEFLATED, -15, 8,
				                          BLK_Z_DEFAULT_STRATEGY, zver, (int)sizeof(ctx->z_strm)) == BLK_Z_OK) {
					ctx->z_inited = 1;
					z_ready = 1;
				}
			} else if (g_codec.deflate_reset(&ctx->z_strm) == BLK_Z_OK) {
				z_ready = 1;
			}
			if (z_ready) {
				ctx->z_strm.next_in = ctx->raw_buf + BLK_HDR_LEN;
				ctx->z_strm.avail_in = (unsigned int)dec_len;
				ctx->z_strm.next_out = ctx->def_buf + BLK_HDR_LEN;
				ctx->z_strm.avail_out = (unsigned int)(ctx->def_cap - BLK_HDR_LEN);
				int drc = g_codec.deflate(&ctx->z_strm, BLK_Z_FINISH);
				size_t out_len = (size_t)ctx->z_strm.total_out;
				if (drc == BLK_Z_STREAM_END && out_len < dec_len) {
					lru_put(st, hash, 1, BLK_FLAG_DEFLATE, ctx->def_buf + BLK_HDR_LEN, out_len);
					write_hdr(ctx->def_buf, idx, BLK_FLAG_DEFLATE);
					(void)conn->send(conn, HW_APP_WS_BINARY, ctx->def_buf, BLK_HDR_LEN + out_len);
					return;
				}
			}
		} else {
			blk_z_stream zs;
			memset(&zs, 0, sizeof(zs));
			const char *zver = g_codec.zlib_version();
			if (g_codec.deflate_init2(&zs, BLK_Z_BEST_SPEED, BLK_Z_DEFLATED, -15, 8, BLK_Z_DEFAULT_STRATEGY, zver,
			                          (int)sizeof(zs)) == BLK_Z_OK) {
				zs.next_in = ctx->raw_buf + BLK_HDR_LEN;
				zs.avail_in = (unsigned int)dec_len;
				zs.next_out = ctx->def_buf + BLK_HDR_LEN;
				zs.avail_out = (unsigned int)(ctx->def_cap - BLK_HDR_LEN);
				int drc = g_codec.deflate(&zs, BLK_Z_FINISH);
				size_t out_len = (size_t)zs.total_out;
				(void)g_codec.deflate_end(&zs);
				if (drc == BLK_Z_STREAM_END && out_len < dec_len) {
					lru_put(st, hash, 1, BLK_FLAG_DEFLATE, ctx->def_buf + BLK_HDR_LEN, out_len);
					write_hdr(ctx->def_buf, idx, BLK_FLAG_DEFLATE);
					(void)conn->send(conn, HW_APP_WS_BINARY, ctx->def_buf, BLK_HDR_LEN + out_len);
					return;
				}
			}
		}
	}

	lru_put(st, hash, (uint8_t)(want_deflate ? 1 : 0), BLK_FLAG_RAW, ctx->raw_buf + BLK_HDR_LEN, dec_len);
	write_hdr(ctx->raw_buf, idx, BLK_FLAG_RAW);
	(void)conn->send(conn, HW_APP_WS_BINARY, ctx->raw_buf, BLK_HDR_LEN + dec_len);
}

static void blk_conn_free(blk_conn_ctx *ctx) {
	if (!ctx) return;
	if (ctx->z_inited && g_codec.deflate_end) {
		(void)g_codec.deflate_end(&ctx->z_strm);
		ctx->z_inited = 0;
	}
	free(ctx->br_buf);
	free(ctx->raw_buf);
	free(ctx->def_buf);
	free(ctx);
}

static blk_conn_ctx *blk_conn_new(uint32_t chunk_size) {
	blk_conn_ctx *ctx = calloc(1, sizeof(*ctx));
	if (!ctx) return NULL;
	ctx->br_cap = (size_t)chunk_size + 65536u;
	ctx->raw_cap = BLK_HDR_LEN + (size_t)chunk_size;
	ctx->def_cap = BLK_HDR_LEN + (size_t)chunk_size + 65536u;
	ctx->br_buf = malloc(ctx->br_cap);
	ctx->raw_buf = malloc(ctx->raw_cap);
	ctx->def_buf = malloc(ctx->def_cap);
	if (!ctx->br_buf || !ctx->raw_buf || !ctx->def_buf) {
		blk_conn_free(ctx);
		return NULL;
	}
	return ctx;
}

static void *blk_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	pthread_once(&g_codec_once, init_codecs_once);
	if (!g_codec.brotli_ready) {
		if (err && err_cap) snprintf(err, err_cap, "libbrotlidec.so.1 unavailable via dlopen");
		return NULL;
	}
	blk_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	if (pthread_rwlock_init(&st->lock, NULL) != 0) {
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "pthread_rwlock_init failed");
		return NULL;
	}
	if (pthread_mutex_init(&st->cache_mu, NULL) != 0) {
		pthread_rwlock_destroy(&st->lock);
		free(st);
		if (err && err_cap) snprintf(err, err_cap, "pthread_mutex_init failed");
		return NULL;
	}
	st->cache_max_bytes = (size_t)BLK_DEFAULT_CACHE_MB * 1024u * 1024u;
	snprintf(st->bundle_dir, sizeof(st->bundle_dir), "%s", BLK_DEFAULT_BUNDLE_DIR);
	snprintf(st->mount_path, sizeof(st->mount_path), "%s", BLK_DEFAULT_MOUNT_PATH);
	if (host && host->arg) parse_arg(st, host->arg);
	if (load_manifest(st, err, err_cap) != 0) {
		pthread_mutex_destroy(&st->cache_mu);
		pthread_rwlock_destroy(&st->lock);
		free(st);
		return NULL;
	}
	HW_INFO("blkstream", "loaded %u blocks (chunk=%u B, virtual=%llu B, cache=%zu MiB, zlib=%s) from %s at %s",
	        st->total_blocks, st->chunk_size, (unsigned long long)st->virtual_size,
	        st->cache_max_bytes / (1024u * 1024u), g_codec.zlib_ready ? "on" : "off", st->bundle_dir, st->mount_path);
	return st;
}

static int blk_on_reload(void *state, char *err, size_t err_cap) {
	blk_state *st = (blk_state *)state;
	if (!st) return 0;
	blk_state tmp;
	memset(&tmp, 0, sizeof(tmp));
	pthread_rwlock_rdlock(&st->lock);
	snprintf(tmp.bundle_dir, sizeof(tmp.bundle_dir), "%s", st->bundle_dir);
	snprintf(tmp.mount_path, sizeof(tmp.mount_path), "%s", st->mount_path);
	pthread_rwlock_unlock(&st->lock);

	char local_err[256] = {0};
	if (load_manifest(&tmp, local_err, sizeof(local_err)) != 0) {
		HW_WARN("blkstream", "reload failed for %s: %s", tmp.bundle_dir, local_err);
		if (err && err_cap) snprintf(err, err_cap, "%s", local_err);
		free_hashes(&tmp);
		return -1;
	}

	pthread_rwlock_wrlock(&st->lock);
	blk_state old;
	old.hashes = st->hashes;
	old.total_blocks = st->total_blocks;
	st->hashes = tmp.hashes;
	st->total_blocks = tmp.total_blocks;
	st->chunk_size = tmp.chunk_size;
	st->virtual_size = tmp.virtual_size;
	snprintf(st->chunk_dir, sizeof(st->chunk_dir), "%s", tmp.chunk_dir);
	pthread_rwlock_unlock(&st->lock);

	free_hashes(&old);
	HW_INFO("blkstream", "reloaded %u blocks (chunk=%u B, virtual=%llu B) from %s", tmp.total_blocks, tmp.chunk_size,
	        (unsigned long long)tmp.virtual_size, tmp.bundle_dir);
	return 0;
}

static int blk_on_ws(void *state, hw_app_ws_conn *conn, const hw_app_ws_frame *frame) {
	blk_state *st = (blk_state *)state;
	if (!st || !conn || !frame) return 0;
	if (!conn->path || strcmp(conn->path, st->mount_path) != 0) return 0;

	if (frame->opcode == HW_APP_WS_OPEN) {
		pthread_rwlock_rdlock(&st->lock);
		uint32_t cs = st->chunk_size;
		pthread_rwlock_unlock(&st->lock);
		blk_conn_ctx *ctx = blk_conn_new(cs);
		if (!ctx) {
			if (conn->close) conn->close(conn, 1011, "out of memory");
			return 1;
		}
		conn->app_ud = ctx;
		return 1;
	}
	if (frame->opcode == HW_APP_WS_CLOSE) {
		blk_conn_ctx *ctx = (blk_conn_ctx *)conn->app_ud;
		conn->app_ud = NULL;
		blk_conn_free(ctx);
		return 1;
	}
	if (frame->opcode != HW_APP_WS_BINARY) return 1;

	blk_conn_ctx *ctx = (blk_conn_ctx *)conn->app_ud;
	if (!ctx || !frame->data || frame->len < 4) return 1;

	for (size_t off = 0; off + 4 <= frame->len; off += 4) {
		uint32_t req = (uint32_t)frame->data[off] | ((uint32_t)frame->data[off + 1] << 8) |
		               ((uint32_t)frame->data[off + 2] << 16) | ((uint32_t)frame->data[off + 3] << 24);
		serve_block(st, ctx, conn, req);
	}
	return 1;
}

static void blk_destroy(void *state) {
	blk_state *st = (blk_state *)state;
	if (!st) return;
	lru_clear(st);
	pthread_mutex_destroy(&st->cache_mu);
	pthread_rwlock_wrlock(&st->lock);
	free_hashes(st);
	pthread_rwlock_unlock(&st->lock);
	pthread_rwlock_destroy(&st->lock);
	free(st);
}

static const hw_app_module g_roblox_blkstream_module = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_blkstream",
    .default_mounts = {BLK_DEFAULT_MOUNT_PATH},
    .default_mount_count = 1,
    .init = blk_init,
    .on_http = NULL,
    .on_ws = blk_on_ws,
    .allow_domain = NULL,
    .on_reload = blk_on_reload,
    .destroy = blk_destroy,
};

const hw_app_module *hw_app_roblox_blkstream_v1(void) {
	return &g_roblox_blkstream_module;
}
