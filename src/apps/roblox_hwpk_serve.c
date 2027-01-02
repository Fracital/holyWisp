/*
 * apps/roblox_hwpk_serve.c - First-party HWPK pack & place serving app (`roblox_hwpk`).
 *
 * Serves places, deduplicated assets, and raw `.hwpk` packs from local mmap'd packs and/or
 * a private loopback `rclone serve http` upstream using HTTP Range requests, backed by a
 * bounded local NVMe LRU cache (default 512 MiB) and mandatory SHA-256 verification.
 */
#include "roblox_hwpk_serve.h"

#include "holywisp/base64.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netdb.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>

// ---- HWPK v1 wire format constants (pinned to src/engine/hwpk.h) ------------------------------

#define HWPK_MAGIC_BYTES        "HWPK\x01\x00\r\n"
#define HWPK_MAGIC_LEN          8u
#define HWPK_FOOTER_MAGIC_BYTES "HWPKEND\x01"
#define HWPK_FOOTER_MAGIC_LEN   8u

#define HWPK_VERSION         1u
#define HWPK_HEADER_SIZE     80u
#define HWPK_FOOTER_SIZE     80u
#define HWPK_CAS_RECORD_SIZE 64u
#define HWPK_TOC_RECORD_SIZE 112u
#define HWPK_STR_NONE        0xFFFFFFFFu

#define HWPK_FLAG_HAS_DICT      (1u << 0)
#define HWPK_FLAG_STRTAB_ZSTD   (1u << 2)
#define HWPK_FLAG_TOC_SORTED_ID (1u << 3)

#define HWPK_CODEC_RAW       0u
#define HWPK_CODEC_ZSTD      1u
#define HWPK_CODEC_ZSTD_DICT 2u

#define HWPK_ENTRY_PLACE 1u
#define HWPK_ENTRY_ASSET 2u

#define HWPK_MAX_PACKS       256u
#define HWPK_MAX_CIDRS       32u
#define HWPK_MAX_PAYLOAD_LEN (128u * 1024u * 1024u)
#define HWPK_MAX_PACK_SLICE  (64u * 1024u * 1024u)
#define HWPK_HTTP_TIMEOUT_S  15

// ---- Wire structs -----------------------------------------------------------------------------

typedef struct hwpk_hdr {
	uint16_t version;
	uint16_t header_size;
	uint32_t flags;
	uint64_t strtab_offset;
	uint32_t strtab_comp_len;
	uint32_t strtab_raw_len;
	uint64_t dict_offset;
	uint32_t dict_len;
	uint32_t strtab_count;
	uint64_t cas_index_offset;
	uint32_t cas_count;
	uint32_t toc_count;
	uint64_t toc_offset;
	uint64_t file_size;
} hwpk_hdr;

typedef struct hwpk_ftr {
	uint64_t cas_index_offset;
	uint32_t cas_count;
	uint32_t toc_count;
	uint64_t toc_offset;
	uint64_t strtab_offset;
	uint32_t strtab_comp_len;
	uint32_t strtab_raw_len;
	uint8_t index_sha256[HW_SHA256_LEN];
} hwpk_ftr;

typedef struct hwpk_cas_rec {
	uint8_t sha256[HW_SHA256_LEN];
	uint64_t offset;
	uint32_t comp_len;
	uint32_t raw_len;
	uint8_t codec;
	uint8_t kind;
	uint32_t ref_count;
} hwpk_cas_rec;

typedef struct hwpk_toc_rec {
	uint64_t place_id;
	uint64_t offset;
	uint32_t comp_len;
	uint32_t raw_len;
	uint8_t kind;
	uint8_t codec;
	uint16_t flags;
	uint32_t name_str_id;
	uint8_t block_sha256[HW_SHA256_LEN];
	uint8_t content_sha256[HW_SHA256_LEN];
	uint32_t meta0;
	uint32_t meta1;
	uint32_t meta2;
	uint32_t meta3;
} hwpk_toc_rec;

// ---- Lazy libzstd loader ----------------------------------------------------------------------

typedef unsigned (*zstd_is_error_fn)(size_t code);
typedef size_t (*zstd_decompress_fn)(void *dst, size_t dst_cap, const void *src, size_t src_size);
typedef void *(*zstd_create_dctx_fn)(void);
typedef size_t (*zstd_free_dctx_fn)(void *dctx);
typedef void *(*zstd_create_ddict_fn)(const void *dict_buf, size_t dict_size);
typedef size_t (*zstd_free_ddict_fn)(void *ddict);
typedef size_t (*zstd_decompress_ddict_fn)(void *dctx, void *dst, size_t dst_cap, const void *src, size_t src_size,
                                           const void *ddict);

typedef struct zstd_api {
	int available;
	zstd_is_error_fn is_error;
	zstd_decompress_fn decompress;
	zstd_create_dctx_fn create_dctx;
	zstd_free_dctx_fn free_dctx;
	zstd_create_ddict_fn create_ddict;
	zstd_free_ddict_fn free_ddict;
	zstd_decompress_ddict_fn decompress_ddict;
} zstd_api;

static pthread_once_t g_zstd_once = PTHREAD_ONCE_INIT;
static zstd_api g_zstd;

static void zstd_init_once(void) {
	void *h = hw_sys_dlopen("libzstd.so.1");
	if (!h) h = hw_sys_dlopen("libzstd.so");
	if (!h) return;

	// ISO C forbids direct void* -> function pointer casts; memcpy preserves pointer representation.
	void *s_is_err = hw_sys_dlsym(h, "ZSTD_isError");
	void *s_decomp = hw_sys_dlsym(h, "ZSTD_decompress");
	void *s_mk_dctx = hw_sys_dlsym(h, "ZSTD_createDCtx");
	void *s_rm_dctx = hw_sys_dlsym(h, "ZSTD_freeDCtx");
	void *s_mk_ddict = hw_sys_dlsym(h, "ZSTD_createDDict");
	void *s_rm_ddict = hw_sys_dlsym(h, "ZSTD_freeDDict");
	void *s_decomp_d = hw_sys_dlsym(h, "ZSTD_decompress_usingDDict");
	if (!s_is_err || !s_decomp || !s_mk_dctx || !s_rm_dctx || !s_mk_ddict || !s_rm_ddict || !s_decomp_d) return;

	memcpy(&g_zstd.is_error, &s_is_err, sizeof(s_is_err));
	memcpy(&g_zstd.decompress, &s_decomp, sizeof(s_decomp));
	memcpy(&g_zstd.create_dctx, &s_mk_dctx, sizeof(s_mk_dctx));
	memcpy(&g_zstd.free_dctx, &s_rm_dctx, sizeof(s_rm_dctx));
	memcpy(&g_zstd.create_ddict, &s_mk_ddict, sizeof(s_mk_ddict));
	memcpy(&g_zstd.free_ddict, &s_rm_ddict, sizeof(s_rm_ddict));
	memcpy(&g_zstd.decompress_ddict, &s_decomp_d, sizeof(s_decomp_d));
	g_zstd.available = 1;
}

static const zstd_api *zstd_get(void) {
	pthread_once(&g_zstd_once, zstd_init_once);
	return &g_zstd;
}

// ---- Little-endian & hex helpers --------------------------------------------------------------

static uint16_t rd_u16_le(const uint8_t *p) {
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32_le(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd_u64_le(const uint8_t *p) {
	return (uint64_t)rd_u32_le(p) | ((uint64_t)rd_u32_le(p + 4) << 32);
}

static void hex_encode(const uint8_t *in, size_t len, char *out) {
	static const char HEX[16] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
	for (size_t i = 0; i < len; i++) {
		out[i * 2] = HEX[(in[i] >> 4) & 0x0Fu];
		out[i * 2 + 1] = HEX[in[i] & 0x0Fu];
	}
	out[len * 2] = '\0';
}

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int hex_decode_sha256(const char *s, uint8_t out[HW_SHA256_LEN]) {
	if (!s || strlen(s) != 64) return -1;
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		int hi = hex_val(s[i * 2]);
		int lo = hex_val(s[i * 2 + 1]);
		if (hi < 0 || lo < 0) return -1;
		out[i] = (uint8_t)((hi << 4) | lo);
	}
	return 0;
}

static int ct_memeq(const uint8_t *a, const uint8_t *b, size_t len) {
	uint8_t diff = 0;
	for (size_t i = 0; i < len; i++) diff |= (uint8_t)(a[i] ^ b[i]);
	return diff == 0;
}

// ---- HWPK wire decoders -----------------------------------------------------------------------

static int hwpk_decode_hdr(const uint8_t buf[HWPK_HEADER_SIZE], hwpk_hdr *out) {
	if (memcmp(buf, HWPK_MAGIC_BYTES, HWPK_MAGIC_LEN) != 0) return -1;
	out->version = rd_u16_le(buf + 8);
	out->header_size = rd_u16_le(buf + 10);
	if (out->version != HWPK_VERSION || out->header_size != HWPK_HEADER_SIZE) return -1;
	out->flags = rd_u32_le(buf + 12);
	out->strtab_offset = rd_u64_le(buf + 16);
	out->strtab_comp_len = rd_u32_le(buf + 24);
	out->strtab_raw_len = rd_u32_le(buf + 28);
	out->dict_offset = rd_u64_le(buf + 32);
	out->dict_len = rd_u32_le(buf + 40);
	out->strtab_count = rd_u32_le(buf + 44);
	out->cas_index_offset = rd_u64_le(buf + 48);
	out->cas_count = rd_u32_le(buf + 56);
	out->toc_count = rd_u32_le(buf + 60);
	out->toc_offset = rd_u64_le(buf + 64);
	out->file_size = rd_u64_le(buf + 72);
	return 0;
}

static int hwpk_decode_ftr(const uint8_t buf[HWPK_FOOTER_SIZE], hwpk_ftr *out) {
	if (memcmp(buf, HWPK_FOOTER_MAGIC_BYTES, HWPK_FOOTER_MAGIC_LEN) != 0) return -1;
	out->cas_index_offset = rd_u64_le(buf + 8);
	out->cas_count = rd_u32_le(buf + 16);
	out->toc_count = rd_u32_le(buf + 20);
	out->toc_offset = rd_u64_le(buf + 24);
	out->strtab_offset = rd_u64_le(buf + 32);
	out->strtab_comp_len = rd_u32_le(buf + 40);
	out->strtab_raw_len = rd_u32_le(buf + 44);
	memcpy(out->index_sha256, buf + 48, HW_SHA256_LEN);
	return 0;
}

static void hwpk_decode_cas(const uint8_t buf[HWPK_CAS_RECORD_SIZE], hwpk_cas_rec *out) {
	memcpy(out->sha256, buf, HW_SHA256_LEN);
	out->offset = rd_u64_le(buf + 32);
	out->comp_len = rd_u32_le(buf + 40);
	out->raw_len = rd_u32_le(buf + 44);
	out->codec = buf[48];
	out->kind = buf[49];
	out->ref_count = rd_u32_le(buf + 52);
}

static void hwpk_decode_toc(const uint8_t buf[HWPK_TOC_RECORD_SIZE], hwpk_toc_rec *out) {
	out->place_id = rd_u64_le(buf);
	out->offset = rd_u64_le(buf + 8);
	out->comp_len = rd_u32_le(buf + 16);
	out->raw_len = rd_u32_le(buf + 20);
	out->kind = buf[24];
	out->codec = buf[25];
	out->flags = rd_u16_le(buf + 26);
	out->name_str_id = rd_u32_le(buf + 28);
	memcpy(out->block_sha256, buf + 32, HW_SHA256_LEN);
	memcpy(out->content_sha256, buf + 64, HW_SHA256_LEN);
	out->meta0 = rd_u32_le(buf + 96);
	out->meta1 = rd_u32_le(buf + 100);
	out->meta2 = rd_u32_le(buf + 104);
	out->meta3 = rd_u32_le(buf + 108);
}

static int hwpk_bounds_ok(uint64_t offset, uint64_t len, uint64_t file_size) {
	if (offset > file_size) return 0;
	if (len > file_size - offset) return 0;
	return 1;
}

// ---- CIDR allowlist ---------------------------------------------------------------------------

typedef struct hwpk_cidr {
	int family; // AF_INET or AF_INET6
	uint8_t addr[16];
	uint8_t prefix;
} hwpk_cidr;

static int parse_cidr(const char *spec, hwpk_cidr *out) {
	if (!spec || !spec[0]) return -1;
	char buf[128];
	size_t n = strlen(spec);
	if (n >= sizeof(buf)) return -1;
	memcpy(buf, spec, n + 1);

	char *slash = strchr(buf, '/');
	int has_prefix = 0;
	unsigned long prefix_ul = 0;
	if (slash) {
		*slash++ = '\0';
		if (!slash[0]) return -1;
		char *end = NULL;
		prefix_ul = strtoul(slash, &end, 10);
		if (!end || *end != '\0') return -1;
		has_prefix = 1;
	}

	memset(out, 0, sizeof(*out));
	if (inet_pton(AF_INET, buf, out->addr) == 1) {
		out->family = AF_INET;
		if (has_prefix && prefix_ul > 32) return -1;
		out->prefix = has_prefix ? (uint8_t)prefix_ul : 32u;
		return 0;
	}
	if (inet_pton(AF_INET6, buf, out->addr) == 1) {
		out->family = AF_INET6;
		if (has_prefix && prefix_ul > 128) return -1;
		out->prefix = has_prefix ? (uint8_t)prefix_ul : 128u;
		return 0;
	}
	return -1;
}

static int cidr_match_bytes(const uint8_t *a, const uint8_t *b, uint8_t prefix) {
	size_t full_bytes = prefix / 8u;
	uint8_t rem_bits = (uint8_t)(prefix % 8u);
	if (full_bytes > 0 && memcmp(a, b, full_bytes) != 0) return 0;
	if (rem_bits > 0) {
		uint8_t mask = (uint8_t)(0xFFu << (8u - rem_bits));
		if ((a[full_bytes] & mask) != (b[full_bytes] & mask)) return 0;
	}
	return 1;
}

static int ip_matches_cidrs(const char *ip_str, const hwpk_cidr *cidrs, size_t count) {
	if (!ip_str || !ip_str[0] || count == 0) return 0;

	uint8_t ip4[4];
	uint8_t ip6[16];
	int is4 = (inet_pton(AF_INET, ip_str, ip4) == 1);
	int is6 = (!is4 && inet_pton(AF_INET6, ip_str, ip6) == 1);
	if (!is4 && !is6) return 0;

	// Normalize IPv4-mapped IPv6 ::ffff:a.b.c.d to IPv4 as well.
	static const uint8_t V4_MAPPED_PREFIX[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
	int has_v4 = is4;
	if (is6 && memcmp(ip6, V4_MAPPED_PREFIX, 12) == 0) {
		memcpy(ip4, ip6 + 12, 4);
		has_v4 = 1;
	}

	for (size_t i = 0; i < count; i++) {
		if (cidrs[i].family == AF_INET && has_v4) {
			if (cidr_match_bytes(ip4, cidrs[i].addr, cidrs[i].prefix)) return 1;
		} else if (cidrs[i].family == AF_INET6 && is6) {
			if (cidr_match_bytes(ip6, cidrs[i].addr, cidrs[i].prefix)) return 1;
		}
	}
	return 0;
}

// ---- Loopback HTTP/1.1 client for rclone serve http -------------------------------------------

typedef struct hwpk_remote_cfg {
	int enabled;
	char host[64];
	uint16_t port;
	char base_path[256];
	char auth_header[640]; // Pre-encoded "Basic <b64>" or empty; never logged/returned
} hwpk_remote_cfg;

typedef struct hwpk_http_res {
	int status;
	uint64_t content_length;
	uint64_t total_size; // From Content-Range: bytes X-Y/TOTAL when present
	uint8_t *body;
	size_t body_len;
} hwpk_http_res;

static int is_loopback_host(const char *host) {
	return strcmp(host, "127.0.0.1") == 0 || strcmp(host, "::1") == 0 || strcmp(host, "localhost") == 0;
}

static int parse_remote_url(const char *url, hwpk_remote_cfg *out) {
	memset(out, 0, sizeof(*out));
	if (!url || !url[0]) return 0;
	if (strncmp(url, "http://", 7) != 0) return -1;
	const char *p = url + 7;

	// Parse host (handle bracketed IPv6 [::1]).
	size_t hlen = 0;
	if (*p == '[') {
		p++;
		const char *end = strchr(p, ']');
		if (!end) return -1;
		hlen = (size_t)(end - p);
		if (hlen == 0 || hlen >= sizeof(out->host)) return -1;
		memcpy(out->host, p, hlen);
		out->host[hlen] = '\0';
		p = end + 1;
	} else {
		const char *end = p;
		while (*end && *end != ':' && *end != '/') end++;
		hlen = (size_t)(end - p);
		if (hlen == 0 || hlen >= sizeof(out->host)) return -1;
		memcpy(out->host, p, hlen);
		out->host[hlen] = '\0';
		p = end;
	}

	if (!is_loopback_host(out->host)) return -1;

	if (*p == ':') {
		p++;
		char *end = NULL;
		unsigned long port = strtoul(p, &end, 10);
		if (!end || end == p || port == 0 || port > 65535) return -1;
		out->port = (uint16_t)port;
		p = end;
	} else {
		out->port = 80;
	}

	if (*p == '\0') {
		snprintf(out->base_path, sizeof(out->base_path), "/");
	} else if (*p == '/') {
		size_t plen = strlen(p);
		if (plen >= sizeof(out->base_path)) return -1;
		memcpy(out->base_path, p, plen + 1);
		while (plen > 1 && out->base_path[plen - 1] == '/') {
			out->base_path[--plen] = '\0';
		}
	} else {
		return -1;
	}

	out->enabled = 1;
	return 0;
}

static int connect_loopback(const hwpk_remote_cfg *rc) {
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_family = AF_UNSPEC;

	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%u", (unsigned)rc->port);

	struct addrinfo *res = NULL;
	if (getaddrinfo(rc->host, port_str, &hints, &res) != 0 || !res) return -1;

	int fd = -1;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (fd < 0) continue;
		struct timeval tv;
		tv.tv_sec = HWPK_HTTP_TIMEOUT_S;
		tv.tv_usec = 0;
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
		if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	return fd;
}

static int send_all(int fd, const void *buf, size_t len) {
	const uint8_t *p = (const uint8_t *)buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (n == 0) return -1;
		off += (size_t)n;
	}
	return 0;
}

static int decode_chunked(const uint8_t *in, size_t in_len, uint8_t **out_buf, size_t *out_len) {
	uint8_t *dst = malloc(in_len + 1);
	if (!dst) return -1;
	size_t pos = 0;
	size_t dlen = 0;
	while (pos < in_len) {
		size_t line_end = pos;
		while (line_end + 1 < in_len && !(in[line_end] == '\r' && in[line_end + 1] == '\n')) line_end++;
		if (line_end + 1 >= in_len) {
			free(dst);
			return -1;
		}
		char hex_buf[32];
		size_t hlen = line_end - pos;
		if (hlen == 0 || hlen >= sizeof(hex_buf)) {
			free(dst);
			return -1;
		}
		memcpy(hex_buf, in + pos, hlen);
		hex_buf[hlen] = '\0';
		char *semi = strchr(hex_buf, ';');
		if (semi) *semi = '\0';
		char *end = NULL;
		unsigned long chunk_sz = strtoul(hex_buf, &end, 16);
		if (!end || end == hex_buf) {
			free(dst);
			return -1;
		}
		pos = line_end + 2;
		if (chunk_sz == 0) break;
		if (chunk_sz > in_len - pos) {
			free(dst);
			return -1;
		}
		memcpy(dst + dlen, in + pos, chunk_sz);
		dlen += chunk_sz;
		pos += chunk_sz;
		if (pos + 2 <= in_len && in[pos] == '\r' && in[pos + 1] == '\n') pos += 2;
	}
	dst[dlen] = '\0';
	*out_buf = dst;
	*out_len = dlen;
	return 0;
}

static int http_fetch(const hwpk_remote_cfg *rc, const char *method, const char *rel_path, int has_range,
                      uint64_t range_start, uint64_t range_end, size_t max_body, hwpk_http_res *out) {
	memset(out, 0, sizeof(*out));
	if (!rc->enabled) return -1;

	int fd = connect_loopback(rc);
	if (fd < 0) return -1;

	char full_path[512];
	if (strcmp(rc->base_path, "/") == 0) {
		snprintf(full_path, sizeof(full_path), "/%s", rel_path[0] == '/' ? rel_path + 1 : rel_path);
	} else {
		snprintf(full_path, sizeof(full_path), "%s/%s", rc->base_path, rel_path[0] == '/' ? rel_path + 1 : rel_path);
	}

	char host_hdr[80];
	if (strchr(rc->host, ':') != NULL) {
		snprintf(host_hdr, sizeof(host_hdr), "[%s]:%u", rc->host, (unsigned)rc->port);
	} else {
		snprintf(host_hdr, sizeof(host_hdr), "%s:%u", rc->host, (unsigned)rc->port);
	}

	char req_buf[1536];
	int req_len = 0;
	if (has_range) {
		req_len = snprintf(req_buf, sizeof(req_buf),
		                   "%s %s HTTP/1.1\r\n"
		                   "Host: %s\r\n"
		                   "Connection: close\r\n"
		                   "Range: bytes=%" PRIu64 "-%" PRIu64 "\r\n"
		                   "%s%s%s"
		                   "\r\n",
		                   method, full_path, host_hdr, range_start, range_end,
		                   rc->auth_header[0] ? "Authorization: " : "", rc->auth_header,
		                   rc->auth_header[0] ? "\r\n" : "");
	} else {
		req_len = snprintf(req_buf, sizeof(req_buf),
		                   "%s %s HTTP/1.1\r\n"
		                   "Host: %s\r\n"
		                   "Connection: close\r\n"
		                   "%s%s%s"
		                   "\r\n",
		                   method, full_path, host_hdr, rc->auth_header[0] ? "Authorization: " : "", rc->auth_header,
		                   rc->auth_header[0] ? "\r\n" : "");
	}
	if (req_len <= 0 || (size_t)req_len >= sizeof(req_buf)) {
		close(fd);
		return -1;
	}

	if (send_all(fd, req_buf, (size_t)req_len) != 0) {
		close(fd);
		return -1;
	}

	size_t cap = 4096;
	size_t len = 0;
	size_t max_total = max_body + 16384u;
	uint8_t *buf = malloc(cap);
	if (!buf) {
		close(fd);
		return -1;
	}

	for (;;) {
		if (len == cap) {
			if (cap >= max_total) {
				free(buf);
				close(fd);
				return -1;
			}
			size_t ncap = cap * 2;
			if (ncap > max_total) ncap = max_total;
			uint8_t *nb = realloc(buf, ncap);
			if (!nb) {
				free(buf);
				close(fd);
				return -1;
			}
			buf = nb;
			cap = ncap;
		}
		ssize_t n = recv(fd, buf + len, cap - len, 0);
		if (n < 0) {
			if (errno == EINTR) continue;
			free(buf);
			close(fd);
			return -1;
		}
		if (n == 0) break;
		len += (size_t)n;
	}
	close(fd);

	// Locate end of HTTP headers.
	size_t hdr_end = 0;
	int found_hdr = 0;
	for (size_t i = 0; i + 3 < len; i++) {
		if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
			hdr_end = i + 4;
			found_hdr = 1;
			break;
		}
	}
	if (!found_hdr || hdr_end < 12) {
		free(buf);
		return -1;
	}

	// Parse status line: HTTP/1.x NNN ...
	size_t sl_end = 0;
	while (sl_end + 1 < hdr_end && !(buf[sl_end] == '\r' && buf[sl_end + 1] == '\n')) sl_end++;
	char status_line[128];
	size_t slen = sl_end < sizeof(status_line) - 1 ? sl_end : sizeof(status_line) - 1;
	memcpy(status_line, buf, slen);
	status_line[slen] = '\0';
	const char *sp = strchr(status_line, ' ');
	if (!sp) {
		free(buf);
		return -1;
	}
	out->status = atoi(sp + 1);

	int is_chunked = 0;
	size_t line_start = sl_end + 2;
	while (line_start < hdr_end - 2) {
		size_t le = line_start;
		while (le + 1 < hdr_end && !(buf[le] == '\r' && buf[le + 1] == '\n')) le++;
		char hline[512];
		size_t hl = le - line_start;
		if (hl >= sizeof(hline)) hl = sizeof(hline) - 1;
		memcpy(hline, buf + line_start, hl);
		hline[hl] = '\0';

		if (strncasecmp(hline, "Content-Length:", 15) == 0) {
			out->content_length = strtoull(hline + 15, NULL, 10);
		} else if (strncasecmp(hline, "Content-Range:", 14) == 0) {
			const char *slash = strchr(hline + 14, '/');
			if (slash && slash[1] != '*') out->total_size = strtoull(slash + 1, NULL, 10);
		} else if (strncasecmp(hline, "Transfer-Encoding:", 18) == 0) {
			const char *tv = hline + 18;
			for (size_t k = 0; tv[k]; k++) {
				if (strncasecmp(tv + k, "chunked", 7) == 0) {
					is_chunked = 1;
					break;
				}
			}
		}
		line_start = le + 2;
	}

	if (strcmp(method, "HEAD") == 0) {
		free(buf);
		return 0;
	}

	size_t raw_body_len = len - hdr_end;
	if (is_chunked) {
		if (decode_chunked(buf + hdr_end, raw_body_len, &out->body, &out->body_len) != 0) {
			free(buf);
			return -1;
		}
		free(buf);
		return 0;
	}

	if (raw_body_len > max_body) {
		free(buf);
		return -1;
	}
	out->body = malloc(raw_body_len + 1);
	if (!out->body) {
		free(buf);
		return -1;
	}
	if (raw_body_len > 0) memcpy(out->body, buf + hdr_end, raw_body_len);
	out->body[raw_body_len] = '\0';
	out->body_len = raw_body_len;
	free(buf);
	return 0;
}

// ---- Bounded local NVMe LRU cache -------------------------------------------------------------

typedef struct lru_node {
	char key[65]; // 64-char hex SHA-256
	uint64_t size;
	struct lru_node *prev;
	struct lru_node *next;
} lru_node;

typedef struct nvme_cache {
	pthread_mutex_t mu;
	int enabled;
	char dir[512];
	uint64_t max_bytes;
	uint64_t used_bytes;
	uint64_t entry_count;
	uint64_t hits;
	uint64_t misses;
	uint64_t evictions;
	uint64_t tmp_seq;
	lru_node *head; // MRU
	lru_node *tail; // LRU
} nvme_cache;

static void lru_detach(nvme_cache *c, lru_node *n) {
	if (n->prev) n->prev->next = n->next;
	if (n->next) n->next->prev = n->prev;
	if (c->head == n) c->head = n->next;
	if (c->tail == n) c->tail = n->prev;
	n->prev = NULL;
	n->next = NULL;
}

static void lru_push_front(nvme_cache *c, lru_node *n) {
	n->prev = NULL;
	n->next = c->head;
	if (c->head) c->head->prev = n;
	c->head = n;
	if (!c->tail) c->tail = n;
}

static lru_node *lru_find_locked(nvme_cache *c, const char *key) {
	for (lru_node *n = c->head; n; n = n->next) {
		if (strcmp(n->key, key) == 0) return n;
	}
	return NULL;
}

static void lru_evict_to_budget_locked(nvme_cache *c, uint64_t incoming) {
	while (c->tail && (c->used_bytes + incoming > c->max_bytes)) {
		lru_node *vic = c->tail;
		lru_detach(c, vic);
		char p[640];
		snprintf(p, sizeof(p), "%s/%s.bin", c->dir, vic->key);
		unlink(p);
		if (c->used_bytes >= vic->size) {
			c->used_bytes -= vic->size;
		} else {
			c->used_bytes = 0;
		}
		if (c->entry_count > 0) c->entry_count--;
		c->evictions++;
		free(vic);
	}
}

static void nvme_cache_init(nvme_cache *c, const char *dir, uint64_t max_bytes) {
	memset(c, 0, sizeof(*c));
	pthread_mutex_init(&c->mu, NULL);
	c->max_bytes = max_bytes;
	if (!dir || !dir[0] || max_bytes == 0) return;

	if (mkdir(dir, 0700) != 0 && errno != EEXIST) return;
	snprintf(c->dir, sizeof(c->dir), "%s", dir);
	c->enabled = 1;

	// Adopt existing valid <64-hex>.bin files so restarts respect the NVMe budget,
	// and reap orphaned .tmp.* files left behind by crashed runs.
	DIR *d = opendir(c->dir);
	if (!d) return;
	time_t now = time(NULL);
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (strncmp(de->d_name, ".tmp.", 5) == 0) {
			char tmp_full[1024];
			snprintf(tmp_full, sizeof(tmp_full), "%s/%s", c->dir, de->d_name);
			struct stat tst;
			if (stat(tmp_full, &tst) == 0 && S_ISREG(tst.st_mode) && now > tst.st_mtime && (now - tst.st_mtime) > 300) {
				unlink(tmp_full);
			}
			continue;
		}
		size_t nl = strlen(de->d_name);
		if (nl != 68 || strcmp(de->d_name + 64, ".bin") != 0) continue;
		char key[65];
		memcpy(key, de->d_name, 64);
		key[64] = '\0';
		uint8_t dummy[HW_SHA256_LEN];
		if (hex_decode_sha256(key, dummy) != 0) continue;

		char full[1024];
		snprintf(full, sizeof(full), "%s/%s", c->dir, de->d_name);
		struct stat st;
		if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;

		lru_node *n = calloc(1, sizeof(*n));
		if (!n) break;
		memcpy(n->key, key, 65);
		n->size = (uint64_t)st.st_size;
		lru_push_front(c, n);
		c->used_bytes += n->size;
		c->entry_count++;
	}
	closedir(d);
	lru_evict_to_budget_locked(c, 0);
}

static void nvme_cache_destroy(nvme_cache *c) {
	pthread_mutex_lock(&c->mu);
	lru_node *n = c->head;
	while (n) {
		lru_node *next = n->next;
		free(n);
		n = next;
	}
	c->head = NULL;
	c->tail = NULL;
	pthread_mutex_unlock(&c->mu);
	pthread_mutex_destroy(&c->mu);
}

static int nvme_cache_get(nvme_cache *c, const char key[65], const uint8_t expected_sha[HW_SHA256_LEN],
                          uint8_t **data_out, size_t *len_out) {
	if (!c->enabled) return -1;

	pthread_mutex_lock(&c->mu);
	lru_node *n = lru_find_locked(c, key);
	if (!n) {
		c->misses++;
		pthread_mutex_unlock(&c->mu);
		return -1;
	}
	char p[640];
	snprintf(p, sizeof(p), "%s/%s.bin", c->dir, key);
	int fd = open(p, O_RDONLY);
	if (fd < 0) {
		lru_detach(c, n);
		if (c->used_bytes >= n->size) c->used_bytes -= n->size;
		if (c->entry_count > 0) c->entry_count--;
		free(n);
		c->misses++;
		pthread_mutex_unlock(&c->mu);
		return -1;
	}

	struct stat st;
	if (fstat(fd, &st) != 0 || st.st_size < 0 || (uint64_t)st.st_size > HWPK_MAX_PAYLOAD_LEN) {
		close(fd);
		unlink(p);
		lru_detach(c, n);
		if (c->used_bytes >= n->size) c->used_bytes -= n->size;
		if (c->entry_count > 0) c->entry_count--;
		free(n);
		c->misses++;
		pthread_mutex_unlock(&c->mu);
		return -1;
	}
	size_t sz = (size_t)st.st_size;
	uint8_t *buf = malloc(sz > 0 ? sz : 1);
	if (!buf) {
		close(fd);
		pthread_mutex_unlock(&c->mu);
		return -1;
	}

	size_t off = 0;
	while (off < sz) {
		ssize_t r = pread(fd, buf + off, sz - off, (off_t)off);
		if (r <= 0) {
			free(buf);
			close(fd);
			unlink(p);
			lru_detach(c, n);
			if (c->used_bytes >= n->size) c->used_bytes -= n->size;
			if (c->entry_count > 0) c->entry_count--;
			free(n);
			c->misses++;
			pthread_mutex_unlock(&c->mu);
			return -1;
		}
		off += (size_t)r;
	}
	close(fd);

	uint8_t actual[HW_SHA256_LEN];
	hw_sha256(buf, sz, actual);
	if (!ct_memeq(actual, expected_sha, HW_SHA256_LEN)) {
		// Corrupted cache file: purge immediately.
		free(buf);
		unlink(p);
		lru_detach(c, n);
		if (c->used_bytes >= n->size) c->used_bytes -= n->size;
		if (c->entry_count > 0) c->entry_count--;
		free(n);
		c->misses++;
		pthread_mutex_unlock(&c->mu);
		return -1;
	}

	lru_detach(c, n);
	lru_push_front(c, n);
	c->hits++;
	pthread_mutex_unlock(&c->mu);

	*data_out = buf;
	*len_out = sz;
	return 0;
}

static void nvme_cache_put(nvme_cache *c, const char key[65], const uint8_t *data, size_t len) {
	if (!c->enabled || len == 0 || (uint64_t)len > c->max_bytes / 2u) return;

	pthread_mutex_lock(&c->mu);
	lru_node *existing = lru_find_locked(c, key);
	if (existing) {
		lru_detach(c, existing);
		lru_push_front(c, existing);
		pthread_mutex_unlock(&c->mu);
		return;
	}

	lru_evict_to_budget_locked(c, (uint64_t)len);

	uint64_t seq = ++c->tmp_seq;
	char tmp_p[680];
	char dst_p[640];
	snprintf(tmp_p, sizeof(tmp_p), "%s/.tmp.%ld.%" PRIu64, c->dir, (long)getpid(), seq);
	snprintf(dst_p, sizeof(dst_p), "%s/%s.bin", c->dir, key);

	int fd = open(tmp_p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) {
		pthread_mutex_unlock(&c->mu);
		return;
	}

	size_t off = 0;
	int ok = 1;
	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);
		if (w <= 0) {
			if (w < 0 && errno == EINTR) continue;
			ok = 0;
			break;
		}
		off += (size_t)w;
	}
	close(fd);

	if (!ok || rename(tmp_p, dst_p) != 0) {
		unlink(tmp_p);
		pthread_mutex_unlock(&c->mu);
		return;
	}

	lru_node *n = calloc(1, sizeof(*n));
	if (!n) {
		unlink(dst_p);
		pthread_mutex_unlock(&c->mu);
		return;
	}
	memcpy(n->key, key, 65);
	n->size = (uint64_t)len;
	lru_push_front(c, n);
	c->used_bytes += n->size;
	c->entry_count++;
	pthread_mutex_unlock(&c->mu);
}

// ---- Mounted HWPK pack representation ---------------------------------------------------------

typedef struct hwpk_pack {
	char name[128];
	int is_remote; // 0 = local mmap, 1 = loopback rclone serve http
	char local_path[512];
	int fd;
	uint8_t *map;
	uint64_t file_size;

	hwpk_hdr hdr;
	hwpk_cas_rec *cas;
	hwpk_toc_rec *toc;

	char **strings;
	uint32_t string_count;

	uint8_t *dict_bytes;
	size_t dict_len;
	void *ddict; // ZSTD_DDict* when zstd is available

	size_t place_count;
	size_t asset_count;
	char index_sha_hex[65];
} hwpk_pack;

typedef struct hwpk_serve_state {
	pthread_rwlock_t rw;
	char local_dir[512];
	hwpk_remote_cfg remote;
	nvme_cache cache;

	char hmac_secret[256];
	int has_hmac;
	hwpk_cidr allow_cidrs[HWPK_MAX_CIDRS];
	size_t allow_cidr_count;

	hwpk_pack *packs;
	size_t pack_count;
	size_t total_places;
	size_t total_assets;
	size_t total_cas;
} hwpk_serve_state;

static void hwpk_pack_free(hwpk_pack *p) {
	if (!p) return;
	if (p->map && p->map != MAP_FAILED) munmap(p->map, (size_t)p->file_size);
	if (p->fd >= 0) close(p->fd);
	free(p->cas);
	free(p->toc);
	if (p->strings) {
		for (uint32_t i = 0; i < p->string_count; i++) free(p->strings[i]);
		free(p->strings);
	}
	if (p->ddict) {
		const zstd_api *z = zstd_get();
		if (z->available) z->free_ddict(p->ddict);
	}
	free(p->dict_bytes);
	memset(p, 0, sizeof(*p));
	p->fd = -1;
}

static int valid_pack_name(const char *name) {
	if (!name || !name[0]) return 0;
	size_t n = strlen(name);
	if (n < 6 || n >= 120) return 0;
	if (strcmp(name + n - 5, ".hwpk") != 0) return 0;
	if (strstr(name, "..") != NULL) return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)name[i];
		if (!(isalnum(c) || c == '.' || c == '_' || c == '-')) return 0;
	}
	return 1;
}

static int decompress_block(const hwpk_pack *p, uint8_t codec, const uint8_t *comp, size_t comp_len, size_t raw_len,
                            uint8_t **out_buf) {
	if (raw_len > HWPK_MAX_PAYLOAD_LEN) return -1;
	uint8_t *dst = malloc(raw_len > 0 ? raw_len : 1);
	if (!dst) return -1;

	if (codec == HWPK_CODEC_RAW) {
		if (comp_len != raw_len) {
			free(dst);
			return -1;
		}
		if (raw_len > 0) memcpy(dst, comp, raw_len);
		*out_buf = dst;
		return 0;
	}

	const zstd_api *z = zstd_get();
	if (!z->available) {
		free(dst);
		return -1;
	}

	if (codec == HWPK_CODEC_ZSTD) {
		size_t rc = z->decompress(dst, raw_len, comp, comp_len);
		if (z->is_error(rc) || rc != raw_len) {
			free(dst);
			return -1;
		}
		*out_buf = dst;
		return 0;
	}

	if (codec == HWPK_CODEC_ZSTD_DICT && p && p->ddict) {
		void *dctx = z->create_dctx();
		if (!dctx) {
			free(dst);
			return -1;
		}
		size_t rc = z->decompress_ddict(dctx, dst, raw_len, comp, comp_len, p->ddict);
		z->free_dctx(dctx);
		if (z->is_error(rc) || rc != raw_len) {
			free(dst);
			return -1;
		}
		*out_buf = dst;
		return 0;
	}

	free(dst);
	return -1;
}

static int rd_uleb128(const uint8_t *buf, size_t len, size_t *pos, uint64_t *out) {
	uint64_t val = 0;
	unsigned shift = 0;
	while (*pos < len && shift < 64) {
		uint8_t b = buf[(*pos)++];
		val |= (uint64_t)(b & 0x7Fu) << shift;
		if ((b & 0x80u) == 0) {
			*out = val;
			return 0;
		}
		shift += 7;
	}
	return -1;
}

static int parse_strtab(hwpk_pack *p, const uint8_t *raw, size_t raw_len) {
	if (p->hdr.strtab_count == 0 || raw_len == 0) return 0;
	if (p->hdr.strtab_count > 1000000u) return -1;

	size_t pos = 0;
	uint64_t count = 0;
	if (rd_uleb128(raw, raw_len, &pos, &count) != 0 || count != p->hdr.strtab_count) return -1;

	p->strings = calloc(p->hdr.strtab_count, sizeof(char *));
	if (!p->strings) return -1;

	for (uint32_t i = 0; i < p->hdr.strtab_count; i++) {
		uint64_t slen = 0;
		if (rd_uleb128(raw, raw_len, &pos, &slen) != 0 || slen > raw_len - pos) return -1;
		char *s = malloc((size_t)slen + 1);
		if (!s) return -1;
		if (slen > 0) memcpy(s, raw + pos, (size_t)slen);
		s[slen] = '\0';
		p->strings[i] = s;
		p->string_count = i + 1;
		pos += (size_t)slen;
	}
	return 0;
}

static int verify_pack_metadata(const uint8_t hdr_raw[HWPK_HEADER_SIZE], const uint8_t *cas_raw, size_t cas_bytes,
                                const uint8_t *toc_raw, size_t toc_bytes, const hwpk_ftr *ftr) {
	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	hw_sha256_update(&ctx, hdr_raw, HWPK_HEADER_SIZE);
	if (cas_bytes > 0) hw_sha256_update(&ctx, cas_raw, cas_bytes);
	if (toc_bytes > 0) hw_sha256_update(&ctx, toc_raw, toc_bytes);
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256_final(&ctx, digest);
	return ct_memeq(digest, ftr->index_sha256, HW_SHA256_LEN) ? 0 : -1;
}

static int pack_populate_tables(hwpk_pack *p, const uint8_t hdr_raw[HWPK_HEADER_SIZE], const hwpk_ftr *ftr,
                                const uint8_t *cas_raw, size_t cas_bytes, const uint8_t *toc_raw, size_t toc_bytes,
                                const uint8_t *strtab_comp, size_t strtab_comp_len, const uint8_t *dict_bytes,
                                size_t dict_len) {
	if (ftr->cas_index_offset != p->hdr.cas_index_offset || ftr->cas_count != p->hdr.cas_count ||
	    ftr->toc_count != p->hdr.toc_count || ftr->toc_offset != p->hdr.toc_offset ||
	    ftr->strtab_offset != p->hdr.strtab_offset) {
		return -1;
	}
	if (verify_pack_metadata(hdr_raw, cas_raw, cas_bytes, toc_raw, toc_bytes, ftr) != 0) return -1;
	hex_encode(ftr->index_sha256, HW_SHA256_LEN, p->index_sha_hex);

	if (p->hdr.cas_count > 0) {
		p->cas = calloc(p->hdr.cas_count, sizeof(*p->cas));
		if (!p->cas) return -1;
		for (uint32_t i = 0; i < p->hdr.cas_count; i++) {
			hwpk_decode_cas(cas_raw + (size_t)i * HWPK_CAS_RECORD_SIZE, &p->cas[i]);
			if (!hwpk_bounds_ok(p->cas[i].offset, p->cas[i].comp_len, p->file_size)) return -1;
		}
	}

	if (p->hdr.toc_count > 0) {
		p->toc = calloc(p->hdr.toc_count, sizeof(*p->toc));
		if (!p->toc) return -1;
		for (uint32_t i = 0; i < p->hdr.toc_count; i++) {
			hwpk_decode_toc(toc_raw + (size_t)i * HWPK_TOC_RECORD_SIZE, &p->toc[i]);
			if (!hwpk_bounds_ok(p->toc[i].offset, p->toc[i].comp_len, p->file_size)) return -1;
			if (p->toc[i].kind == HWPK_ENTRY_PLACE) {
				p->place_count++;
			} else if (p->toc[i].kind == HWPK_ENTRY_ASSET) {
				p->asset_count++;
			}
		}
	}

	if (dict_bytes && dict_len > 0) {
		p->dict_bytes = malloc(dict_len);
		if (!p->dict_bytes) return -1;
		memcpy(p->dict_bytes, dict_bytes, dict_len);
		p->dict_len = dict_len;
		const zstd_api *z = zstd_get();
		if (z->available) p->ddict = z->create_ddict(p->dict_bytes, p->dict_len);
	}

	if (strtab_comp && strtab_comp_len > 0 && p->hdr.strtab_count > 0) {
		uint8_t codec = (p->hdr.flags & HWPK_FLAG_STRTAB_ZSTD) ? HWPK_CODEC_ZSTD : HWPK_CODEC_RAW;
		uint8_t *strtab_raw = NULL;
		if (decompress_block(p, codec, strtab_comp, strtab_comp_len, p->hdr.strtab_raw_len, &strtab_raw) != 0) {
			return -1;
		}
		int rc = parse_strtab(p, strtab_raw, p->hdr.strtab_raw_len);
		free(strtab_raw);
		if (rc != 0) return -1;
	}
	return 0;
}

static int mount_local_pack(const char *dir, const char *name, hwpk_pack *out) {
	memset(out, 0, sizeof(*out));
	out->fd = -1;
	snprintf(out->name, sizeof(out->name), "%.*s", (int)(sizeof(out->name) - 1), name);
	int pn = snprintf(out->local_path, sizeof(out->local_path), "%s/%s", dir, name);
	if (pn < 0 || (size_t)pn >= sizeof(out->local_path)) return -1;

	int fd = open(out->local_path, O_RDONLY);
	if (fd < 0) return -1;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < (off_t)(HWPK_HEADER_SIZE + HWPK_FOOTER_SIZE)) {
		close(fd);
		return -1;
	}

	uint64_t fsz = (uint64_t)st.st_size;
	void *m = mmap(NULL, (size_t)fsz, PROT_READ, MAP_PRIVATE, fd, 0);
	if (m == MAP_FAILED) {
		close(fd);
		return -1;
	}
	out->fd = fd;
	out->map = (uint8_t *)m;
	out->file_size = fsz;

	hwpk_ftr ftr;
	if (hwpk_decode_hdr(out->map, &out->hdr) != 0 || hwpk_decode_ftr(out->map + fsz - HWPK_FOOTER_SIZE, &ftr) != 0) {
		goto fail;
	}
	if (out->hdr.file_size != fsz) goto fail;

	uint64_t cas_bytes = (uint64_t)out->hdr.cas_count * HWPK_CAS_RECORD_SIZE;
	uint64_t toc_bytes = (uint64_t)out->hdr.toc_count * HWPK_TOC_RECORD_SIZE;
	if (!hwpk_bounds_ok(out->hdr.cas_index_offset, cas_bytes, fsz) ||
	    !hwpk_bounds_ok(out->hdr.toc_offset, toc_bytes, fsz) ||
	    !hwpk_bounds_ok(out->hdr.strtab_offset, out->hdr.strtab_comp_len, fsz) ||
	    !hwpk_bounds_ok(out->hdr.dict_offset, out->hdr.dict_len, fsz)) {
		goto fail;
	}

	if (pack_populate_tables(out, out->map, &ftr, out->map + out->hdr.cas_index_offset, (size_t)cas_bytes,
	                         out->map + out->hdr.toc_offset, (size_t)toc_bytes, out->map + out->hdr.strtab_offset,
	                         out->hdr.strtab_comp_len, out->hdr.dict_len ? out->map + out->hdr.dict_offset : NULL,
	                         out->hdr.dict_len) != 0) {
		goto fail;
	}
	return 0;

fail:
	hwpk_pack_free(out);
	return -1;
}

static int mount_remote_pack(const hwpk_remote_cfg *rc, const char *name, hwpk_pack *out) {
	memset(out, 0, sizeof(*out));
	out->fd = -1;
	out->is_remote = 1;
	snprintf(out->name, sizeof(out->name), "%s", name);

	hwpk_http_res r_hdr;
	if (http_fetch(rc, "GET", name, 1, 0, HWPK_HEADER_SIZE - 1, HWPK_HEADER_SIZE, &r_hdr) != 0) return -1;
	if ((r_hdr.status != 206 && r_hdr.status != 200) || r_hdr.body_len < HWPK_HEADER_SIZE) {
		free(r_hdr.body);
		return -1;
	}

	uint8_t hdr_raw[HWPK_HEADER_SIZE];
	memcpy(hdr_raw, r_hdr.body, HWPK_HEADER_SIZE);
	uint64_t fsz = r_hdr.total_size;
	free(r_hdr.body);

	if (hwpk_decode_hdr(hdr_raw, &out->hdr) != 0) goto fail;
	if (fsz == 0) fsz = out->hdr.file_size;
	if (fsz != out->hdr.file_size || fsz < HWPK_HEADER_SIZE + HWPK_FOOTER_SIZE) goto fail;
	out->file_size = fsz;

	// Fetch footer via HTTP Range.
	hwpk_http_res r_ftr;
	if (http_fetch(rc, "GET", name, 1, fsz - HWPK_FOOTER_SIZE, fsz - 1, HWPK_FOOTER_SIZE, &r_ftr) != 0) goto fail;
	if ((r_ftr.status != 206 && r_ftr.status != 200) || r_ftr.body_len != HWPK_FOOTER_SIZE) {
		free(r_ftr.body);
		goto fail;
	}
	hwpk_ftr ftr;
	int ftr_ok = hwpk_decode_ftr(r_ftr.body, &ftr);
	free(r_ftr.body);
	if (ftr_ok != 0) goto fail;

	uint64_t cas_bytes = (uint64_t)out->hdr.cas_count * HWPK_CAS_RECORD_SIZE;
	uint64_t toc_bytes = (uint64_t)out->hdr.toc_count * HWPK_TOC_RECORD_SIZE;
	if (!hwpk_bounds_ok(out->hdr.cas_index_offset, cas_bytes, fsz) ||
	    !hwpk_bounds_ok(out->hdr.toc_offset, toc_bytes, fsz) ||
	    !hwpk_bounds_ok(out->hdr.strtab_offset, out->hdr.strtab_comp_len, fsz) ||
	    !hwpk_bounds_ok(out->hdr.dict_offset, out->hdr.dict_len, fsz)) {
		goto fail;
	}

	uint8_t *cas_raw = NULL;
	uint8_t *toc_raw = NULL;
	uint8_t *strtab_raw = NULL;
	uint8_t *dict_raw = NULL;

	if (cas_bytes > 0) {
		hwpk_http_res r_cas;
		if (http_fetch(rc, "GET", name, 1, out->hdr.cas_index_offset, out->hdr.cas_index_offset + cas_bytes - 1,
		               (size_t)cas_bytes, &r_cas) != 0 ||
		    (r_cas.status != 206 && r_cas.status != 200) || r_cas.body_len != cas_bytes) {
			free(r_cas.body);
			goto fail_bufs;
		}
		cas_raw = r_cas.body;
	}

	if (toc_bytes > 0) {
		hwpk_http_res r_toc;
		if (http_fetch(rc, "GET", name, 1, out->hdr.toc_offset, out->hdr.toc_offset + toc_bytes - 1, (size_t)toc_bytes,
		               &r_toc) != 0 ||
		    (r_toc.status != 206 && r_toc.status != 200) || r_toc.body_len != toc_bytes) {
			free(r_toc.body);
			goto fail_bufs;
		}
		toc_raw = r_toc.body;
	}

	if (out->hdr.strtab_comp_len > 0) {
		hwpk_http_res r_str;
		if (http_fetch(rc, "GET", name, 1, out->hdr.strtab_offset,
		               out->hdr.strtab_offset + out->hdr.strtab_comp_len - 1, out->hdr.strtab_comp_len, &r_str) != 0 ||
		    (r_str.status != 206 && r_str.status != 200) || r_str.body_len != out->hdr.strtab_comp_len) {
			free(r_str.body);
			goto fail_bufs;
		}
		strtab_raw = r_str.body;
	}

	if (out->hdr.dict_len > 0) {
		hwpk_http_res r_dict;
		if (http_fetch(rc, "GET", name, 1, out->hdr.dict_offset, out->hdr.dict_offset + out->hdr.dict_len - 1,
		               out->hdr.dict_len, &r_dict) != 0 ||
		    (r_dict.status != 206 && r_dict.status != 200) || r_dict.body_len != out->hdr.dict_len) {
			free(r_dict.body);
			goto fail_bufs;
		}
		dict_raw = r_dict.body;
	}

	int pop_rc = pack_populate_tables(out, hdr_raw, &ftr, cas_raw, (size_t)cas_bytes, toc_raw, (size_t)toc_bytes,
	                                  strtab_raw, out->hdr.strtab_comp_len, dict_raw, out->hdr.dict_len);
	free(cas_raw);
	free(toc_raw);
	free(strtab_raw);
	free(dict_raw);
	if (pop_rc != 0) goto fail;
	return 0;

fail_bufs:
	free(cas_raw);
	free(toc_raw);
	free(strtab_raw);
	free(dict_raw);
fail:
	hwpk_pack_free(out);
	return -1;
}

static int pack_name_exists(const hwpk_pack *packs, size_t count, const char *name) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(packs[i].name, name) == 0) return 1;
	}
	return 0;
}

static void discover_remote_pack_names(const hwpk_remote_cfg *rc, char names[][128], size_t max_names,
                                       size_t *count_out) {
	*count_out = 0;
	if (!rc->enabled) return;

	// First try packs_manifest.json (written by rclone_offload.py / hwpk_pack.py).
	hwpk_http_res res;
	if (http_fetch(rc, "GET", "packs_manifest.json", 0, 0, 0, 4u * 1024u * 1024u, &res) == 0) {
		if (res.status == 200 && res.body) {
			const char *p = (const char *)res.body;
			while ((p = strstr(p, ".hwpk")) != NULL && *count_out < max_names) {
				const char *start = p;
				while (start > (const char *)res.body && start[-1] != '"' && start[-1] != '/') start--;
				size_t len = (size_t)((p + 5) - start);
				if (len < 128) {
					char cand[128];
					memcpy(cand, start, len);
					cand[len] = '\0';
					if (valid_pack_name(cand)) {
						int dup = 0;
						for (size_t i = 0; i < *count_out; i++) {
							if (strcmp(names[i], cand) == 0) dup = 1;
						}
						if (!dup) {
							memcpy(names[*count_out], cand, len + 1);
							(*count_out)++;
						}
					}
				}
				p += 5;
			}
		}
		free(res.body);
		if (*count_out > 0) return;
	}

	// Fallback: parse HTML directory index served by `rclone serve http`.
	if (http_fetch(rc, "GET", "", 0, 0, 0, 4u * 1024u * 1024u, &res) == 0) {
		if (res.status == 200 && res.body) {
			const char *p = (const char *)res.body;
			while ((p = strstr(p, "href=\"")) != NULL && *count_out < max_names) {
				p += 6;
				const char *end = strchr(p, '"');
				if (!end) break;
				size_t len = (size_t)(end - p);
				if (len > 5 && len < 128) {
					char cand[128];
					memcpy(cand, p, len);
					cand[len] = '\0';
					if (valid_pack_name(cand)) {
						int dup = 0;
						for (size_t i = 0; i < *count_out; i++) {
							if (strcmp(names[i], cand) == 0) dup = 1;
						}
						if (!dup) {
							memcpy(names[*count_out], cand, len + 1);
							(*count_out)++;
						}
					}
				}
				p = end + 1;
			}
		}
		free(res.body);
	}
}

static void state_reload_packs(hwpk_serve_state *st) {
	hwpk_pack *next = calloc(HWPK_MAX_PACKS, sizeof(*next));
	if (!next) return;
	size_t n = 0;
	size_t places = 0;
	size_t assets = 0;
	size_t cas = 0;

	// 1. Mount local mmap'd packs first (lowest latency).
	if (st->local_dir[0]) {
		DIR *d = opendir(st->local_dir);
		if (d) {
			struct dirent *de;
			while ((de = readdir(d)) != NULL && n < HWPK_MAX_PACKS) {
				if (!valid_pack_name(de->d_name)) continue;
				if (mount_local_pack(st->local_dir, de->d_name, &next[n]) == 0) {
					places += next[n].place_count;
					assets += next[n].asset_count;
					cas += next[n].hdr.cas_count;
					n++;
				}
			}
			closedir(d);
		}
	}

	// 2. Mount remote packs from loopback `rclone serve http` (skipping names already mounted locally).
	if (st->remote.enabled && n < HWPK_MAX_PACKS) {
		char(*rnames)[128] = calloc(HWPK_MAX_PACKS, sizeof(*rnames));
		if (rnames) {
			size_t rcount = 0;
			discover_remote_pack_names(&st->remote, rnames, HWPK_MAX_PACKS, &rcount);
			for (size_t i = 0; i < rcount && n < HWPK_MAX_PACKS; i++) {
				if (pack_name_exists(next, n, rnames[i])) continue;
				if (mount_remote_pack(&st->remote, rnames[i], &next[n]) == 0) {
					places += next[n].place_count;
					assets += next[n].asset_count;
					cas += next[n].hdr.cas_count;
					n++;
				}
			}
			free(rnames);
		}
	}

	pthread_rwlock_wrlock(&st->rw);
	hwpk_pack *old = st->packs;
	size_t old_n = st->pack_count;
	st->packs = next;
	st->pack_count = n;
	st->total_places = places;
	st->total_assets = assets;
	st->total_cas = cas;
	pthread_rwlock_unlock(&st->rw);

	if (old) {
		for (size_t i = 0; i < old_n; i++) hwpk_pack_free(&old[i]);
		free(old);
	}
}

// ---- Extraction (mmap or HTTP Range) + SHA-256 verification + NVMe LRU ------------------------

static int fetch_pack_slice(const hwpk_serve_state *st, const hwpk_pack *p, uint64_t offset, uint32_t comp_len,
                            uint8_t **buf_out) {
	if (!hwpk_bounds_ok(offset, comp_len, p->file_size)) return -1;
	if (!p->is_remote || comp_len == 0) {
		uint8_t *b = malloc(comp_len > 0 ? comp_len : 1);
		if (!b) return -1;
		if (comp_len > 0) memcpy(b, p->map + offset, comp_len);
		*buf_out = b;
		return 0;
	}

	hwpk_http_res res;
	if (http_fetch(&st->remote, "GET", p->name, 1, offset, offset + comp_len - 1, comp_len, &res) != 0) return -1;
	if ((res.status != 206 && res.status != 200) || res.body_len != comp_len) {
		free(res.body);
		return -1;
	}
	*buf_out = res.body;
	return 0;
}

static int extract_toc_payload(hwpk_serve_state *st, const hwpk_pack *p, const hwpk_toc_rec *e, uint8_t **data_out,
                               size_t *len_out, int *cache_hit_out) {
	char key[65];
	hex_encode(e->content_sha256, HW_SHA256_LEN, key);

	if (nvme_cache_get(&st->cache, key, e->content_sha256, data_out, len_out) == 0) {
		if (cache_hit_out) *cache_hit_out = 1;
		return 0;
	}
	if (cache_hit_out) *cache_hit_out = 0;

	uint8_t *comp = NULL;
	if (fetch_pack_slice(st, p, e->offset, e->comp_len, &comp) != 0) return -1;

	uint8_t blk_sha[HW_SHA256_LEN];
	hw_sha256(comp, e->comp_len, blk_sha);
	if (!ct_memeq(blk_sha, e->block_sha256, HW_SHA256_LEN)) {
		free(comp);
		return -1;
	}

	uint8_t *raw = NULL;
	int rc = decompress_block(p, e->codec, comp, e->comp_len, e->raw_len, &raw);
	free(comp);
	if (rc != 0) return -1;

	uint8_t content_sha[HW_SHA256_LEN];
	hw_sha256(raw, e->raw_len, content_sha);
	if (!ct_memeq(content_sha, e->content_sha256, HW_SHA256_LEN)) {
		free(raw);
		return -1;
	}

	nvme_cache_put(&st->cache, key, raw, e->raw_len);
	*data_out = raw;
	*len_out = e->raw_len;
	return 0;
}

static int extract_cas_payload(hwpk_serve_state *st, const hwpk_pack *p, const hwpk_cas_rec *c, uint8_t **data_out,
                               size_t *len_out, int *cache_hit_out) {
	char key[65];
	hex_encode(c->sha256, HW_SHA256_LEN, key);

	if (nvme_cache_get(&st->cache, key, c->sha256, data_out, len_out) == 0) {
		if (cache_hit_out) *cache_hit_out = 1;
		return 0;
	}
	if (cache_hit_out) *cache_hit_out = 0;

	uint8_t *comp = NULL;
	if (fetch_pack_slice(st, p, c->offset, c->comp_len, &comp) != 0) return -1;

	uint8_t *raw = NULL;
	int rc = decompress_block(p, c->codec, comp, c->comp_len, c->raw_len, &raw);
	free(comp);
	if (rc != 0) return -1;

	uint8_t actual[HW_SHA256_LEN];
	hw_sha256(raw, c->raw_len, actual);
	if (!ct_memeq(actual, c->sha256, HW_SHA256_LEN)) {
		free(raw);
		return -1;
	}

	nvme_cache_put(&st->cache, key, raw, c->raw_len);
	*data_out = raw;
	*len_out = c->raw_len;
	return 0;
}

// ---- HTTP response / query / header helpers ---------------------------------------------------

static void resp_add_hdr(hw_app_http_resp *resp, const char *fmt, ...) {
	if (resp->extra_header_count >= HW_APP_MAX_HEADERS) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(resp->extra_headers[resp->extra_header_count], HW_APP_MAX_HDR_LINE, fmt, ap);
	va_end(ap);
	resp->extra_header_count++;
}

static void resp_add_cors(hw_app_http_resp *resp) {
	resp_add_hdr(resp, "Access-Control-Allow-Origin: *");
	resp_add_hdr(resp,
	             "Access-Control-Expose-Headers: Content-Length, Content-Range, Accept-Ranges, ETag, "
	             "X-HWPK-Pack, X-HWPK-Cache");
	resp_add_hdr(resp, "X-Content-Type-Options: nosniff");
}

static int req_is_head(const hw_app_http_req *req) {
	return req && req->method && strcmp(req->method, "HEAD") == 0;
}

static int resp_set_json_for_req(const hw_app_http_req *req, hw_app_http_resp *resp, int status, const char *json) {
	resp_add_cors(resp);
	if (req_is_head(req)) {
		size_t len = json ? strlen(json) : 0;
		resp->status = status;
		memcpy(resp->content_type, "application/json", sizeof("application/json"));
		resp->has_head_len = 1;
		resp->head_content_length = (uint64_t)len;
		return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	}
	return hw_app_http_resp_set_json(resp, status, json) == 0 ? 1 : -1;
}

static int etag_matches_if_none_match(const char *hdr, const char *etag_hex) {
	if (!hdr || !hdr[0] || !etag_hex || !etag_hex[0]) return 0;
	size_t elen = strlen(etag_hex);
	const char *p = hdr;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		if (*p == '*') {
			const char *q = p + 1;
			while (*q == ' ' || *q == '\t') q++;
			if (*q == '\0' || *q == ',') return 1;
		}
		if ((p[0] == 'W' || p[0] == 'w') && p[1] == '/') p += 2;
		int quoted = (*p == '"');
		if (quoted) p++;
		if (strncasecmp(p, etag_hex, elen) == 0) {
			const char *after = p + elen;
			if (quoted && *after == '"') {
				after++;
				while (*after == ' ' || *after == '\t') after++;
				if (*after == '\0' || *after == ',') return 1;
			} else if (!quoted) {
				while (*after == ' ' || *after == '\t') after++;
				if (*after == '\0' || *after == ',') return 1;
			}
		}
		while (*p && *p != ',') p++;
	}
	return 0;
}

static const char *sniff_content_type(const uint8_t *data, size_t len, int is_place) {
	if (len >= 8 && memcmp(data, "<roblox!", 8) == 0) return "application/octet-stream";
	if (len >= 7 && memcmp(data, "<roblox", 7) == 0) return "application/xml";
	if (len >= 5 && memcmp(data, "<?xml", 5) == 0) return "application/xml";
	if (is_place) return "application/octet-stream";

	if (len >= 8 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0) return "image/png";
	if (len >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) return "image/jpeg";
	if (len >= 6 && (memcmp(data, "GIF87a", 6) == 0 || memcmp(data, "GIF89a", 6) == 0)) return "image/gif";
	if (len >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0) return "image/webp";
	if (len >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WAVE", 4) == 0) return "audio/wav";
	if (len >= 4 && memcmp(data, "OggS", 4) == 0) return "audio/ogg";
	if (len >= 4 && memcmp(data, "fLaC", 4) == 0) return "audio/flac";
	if (len >= 3 && memcmp(data, "ID3", 3) == 0) return "audio/mpeg";
	if (len >= 2 && data[0] == 0xFF && (data[1] & 0xE0u) == 0xE0u) return "audio/mpeg";
	if (len >= 2 && data[0] == 'B' && data[1] == 'M') return "image/bmp";
	if (len >= 2 && data[0] == 0x1F && data[1] == 0x8Bu) return "application/gzip";
	if (len >= 4 && memcmp(data, "<svg", 4) == 0) return "image/svg+xml";
	if (len >= 1 && (data[0] == '{' || data[0] == '[')) return "application/json";
	return "application/octet-stream";
}

static int has_encoded_traversal(const char *s) {
	if (!s) return 0;
	for (const char *p = s; *p; p++) {
		if (*p != '%') continue;
		if (!p[1] || !p[2]) continue;
		int hi = hex_val(p[1]);
		int lo = hex_val(p[2]);
		if (hi < 0 || lo < 0) continue;
		int byte = (hi << 4) | lo;
		if (byte == 0 || byte == '/' || byte == '\\') return 1;
		if (byte == '.' && p[3] == '.' && p[4] != '\0') return 1;
		if (byte == '.' && p[3] == '%' && p[4] && p[5]) {
			int hi2 = hex_val(p[4]);
			int lo2 = hex_val(p[5]);
			if (hi2 >= 0 && lo2 >= 0 && ((hi2 << 4) | lo2) == '.') return 1;
		}
	}
	return 0;
}

static const char *req_get_hdr(const hw_app_http_req *req, const char *name) {
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) return req->headers[i].value;
	}
	return NULL;
}

static int query_get_param(const char *query, const char *key, char *out, size_t out_cap) {
	if (!query || !query[0] || !key || !key[0]) return -1;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t plen = amp ? (size_t)(amp - p) : strlen(p);
		if (plen > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
			size_t vlen = plen - (klen + 1);
			if (vlen >= out_cap) vlen = out_cap - 1;
			memcpy(out, p + klen + 1, vlen);
			out[vlen] = '\0';
			return 0;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return -1;
}

static int parse_u64_strict(const char *s, uint64_t *out) {
	if (!s || !s[0]) return -1;
	uint64_t v = 0;
	for (const char *p = s; *p; p++) {
		if (*p < '0' || *p > '9') return -1;
		uint64_t d = (uint64_t)(*p - '0');
		if (v > (UINT64_MAX - d) / 10u) return -1;
		v = v * 10u + d;
	}
	*out = v;
	return 0;
}

static int check_pack_auth(const hwpk_serve_state *st, const hw_app_http_req *req, const char *pack_name) {
	if (!st->has_hmac && st->allow_cidr_count == 0) return 1;

	if (st->allow_cidr_count > 0 && ip_matches_cidrs(req->client_ip, st->allow_cidrs, st->allow_cidr_count)) {
		return 1;
	}

	if (st->has_hmac) {
		char token_hex[128] = "";
		char exp_str[32] = "";
		const char *h_tok = req_get_hdr(req, "X-HWPK-Token");
		if (h_tok) {
			snprintf(token_hex, sizeof(token_hex), "%s", h_tok);
		} else {
			query_get_param(req->query, "token", token_hex, sizeof(token_hex));
		}

		const char *h_exp = req_get_hdr(req, "X-HWPK-Exp");
		if (h_exp) {
			snprintf(exp_str, sizeof(exp_str), "%s", h_exp);
		} else {
			query_get_param(req->query, "exp", exp_str, sizeof(exp_str));
		}

		uint8_t provided[HW_SHA256_LEN];
		if (hex_decode_sha256(token_hex, provided) == 0) {
			char msg[256];
			if (exp_str[0]) {
				uint64_t exp_ts = 0;
				if (parse_u64_strict(exp_str, &exp_ts) != 0) return 0;
				if ((int64_t)exp_ts < (int64_t)time(NULL)) return 0;
				snprintf(msg, sizeof(msg), "%s:%s", pack_name, exp_str);
			} else {
				snprintf(msg, sizeof(msg), "%s", pack_name);
			}
			uint8_t expected[HW_SHA256_LEN];
			hw_hmac_sha256((const uint8_t *)st->hmac_secret, strlen(st->hmac_secret), msg, strlen(msg), expected);
			if (ct_memeq(provided, expected, HW_SHA256_LEN)) return 1;
		}
	}
	return 0;
}

static int parse_byte_range(const char *hdr, uint64_t total, uint64_t *start_out, uint64_t *end_out) {
	if (!hdr || strncmp(hdr, "bytes=", 6) != 0 || total == 0) return -1;
	const char *p = hdr + 6;
	// Strip optional leading/trailing HTTP OWS around the Range value.
	while (*p == ' ' || *p == '\t') p++;
	if (strchr(p, ',') != NULL) return -1; // Single range only.
	const char *dash = strchr(p, '-');
	if (!dash) return -1;

	if (dash == p) {
		// Suffix range: bytes=-N
		char ebuf[32];
		size_t elen = strlen(dash + 1);
		while (elen > 0 && (dash[1 + elen - 1] == ' ' || dash[1 + elen - 1] == '\t')) elen--;
		if (elen == 0 || elen >= sizeof(ebuf)) return -1;
		memcpy(ebuf, dash + 1, elen);
		ebuf[elen] = '\0';
		uint64_t suffix = 0;
		if (parse_u64_strict(ebuf, &suffix) != 0 || suffix == 0) return -1;
		if (suffix >= total) {
			*start_out = 0;
		} else {
			*start_out = total - suffix;
		}
		*end_out = total - 1;
		return 0;
	}

	char sbuf[32];
	size_t slen = (size_t)(dash - p);
	while (slen > 0 && (p[slen - 1] == ' ' || p[slen - 1] == '\t')) slen--;
	if (slen == 0 || slen >= sizeof(sbuf)) return -1;
	memcpy(sbuf, p, slen);
	sbuf[slen] = '\0';

	uint64_t start = 0;
	if (parse_u64_strict(sbuf, &start) != 0 || start >= total) return -1;

	uint64_t end = total - 1;
	const char *ep = dash + 1;
	while (*ep == ' ' || *ep == '\t') ep++;
	if (*ep != '\0') {
		char ebuf[32];
		size_t elen = strlen(ep);
		while (elen > 0 && (ep[elen - 1] == ' ' || ep[elen - 1] == '\t')) elen--;
		if (elen == 0 || elen >= sizeof(ebuf)) return -1;
		memcpy(ebuf, ep, elen);
		ebuf[elen] = '\0';
		if (parse_u64_strict(ebuf, &end) != 0) return -1;
		if (end < start) return -1;
		if (end >= total) end = total - 1;
	}
	*start_out = start;
	*end_out = end;
	return 0;
}

// ---- Dynamic JSON builder ---------------------------------------------------------------------

typedef struct jbuf {
	char *data;
	size_t len;
	size_t cap;
	int oom;
} jbuf;

static void jb_append(jbuf *j, const char *s, size_t n) {
	if (j->oom) return;
	if (j->len + n + 1 > j->cap) {
		size_t ncap = j->cap ? j->cap * 2 : 1024;
		while (ncap < j->len + n + 1) ncap *= 2;
		char *nb = realloc(j->data, ncap);
		if (!nb) {
			j->oom = 1;
			return;
		}
		j->data = nb;
		j->cap = ncap;
	}
	memcpy(j->data + j->len, s, n);
	j->len += n;
	j->data[j->len] = '\0';
}

static void jb_fmt(jbuf *j, const char *fmt, ...) {
	if (j->oom) return;
	char tmp[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n > 0) jb_append(j, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1);
}

static void jb_str(jbuf *j, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	jb_append(j, "\"", 1);
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p >= 0x20u && *p != '"' && *p != '\\') p++;
		if (p > run) jb_append(j, (const char *)run, (size_t)(p - run));
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			jb_append(j, esc, 2);
		} else {
			char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
			jb_append(j, esc, 6);
		}
	}
	jb_append(j, "\"", 1);
}

// ---- HTTP Endpoint Handlers -------------------------------------------------------------------

static int send_ranged_payload(const hw_app_http_req *req, hw_app_http_resp *resp, const uint8_t *payload,
                               size_t payload_len, const char *content_type, const char *etag_hex,
                               const char *pack_name, int cache_hit, const char *cache_control) {
	const char *range_hdr = req_get_hdr(req, "Range");
	uint64_t rstart = 0;
	uint64_t rend = 0;
	int is_range = 0;
	uint64_t total = (uint64_t)payload_len;

	resp_add_cors(resp);
	resp_add_hdr(resp, "ETag: \"%s\"", etag_hex);
	resp_add_hdr(resp, "X-HWPK-Pack: %s", pack_name);
	resp_add_hdr(resp, "X-HWPK-Cache: %s", cache_hit ? "HIT" : "MISS");
	resp_add_hdr(resp, "Cache-Control: %s", cache_control);
	resp_add_hdr(resp, "Accept-Ranges: bytes");

	if (range_hdr && range_hdr[0]) {
		if (parse_byte_range(range_hdr, total, &rstart, &rend) != 0) {
			resp->status = 416;
			memcpy(resp->content_type, "application/json", sizeof("application/json"));
			resp_add_hdr(resp, "Content-Range: bytes */%" PRIu64, total);
			if (req_is_head(req)) {
				resp->has_head_len = 1;
				resp->head_content_length = 33;
				return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
			}
			return hw_app_http_resp_set_body(resp, "{\"error\":\"range not satisfiable\"}", 33) == 0 ? 1 : -1;
		}
		is_range = 1;
	} else {
		rstart = 0;
		rend = total > 0 ? total - 1 : 0;
	}

	size_t slice_len = (total > 0) ? (size_t)(rend - rstart + 1) : 0;
	resp->status = is_range ? 206 : 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "%s", content_type);
	if (is_range) {
		resp_add_hdr(resp, "Content-Range: bytes %" PRIu64 "-%" PRIu64 "/%" PRIu64, rstart, rend, total);
	}
	if (req_is_head(req)) {
		resp->has_head_len = 1;
		resp->head_content_length = (uint64_t)slice_len;
		return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	}
	const uint8_t *src = (slice_len > 0 && payload) ? (payload + rstart) : (const uint8_t *)"";
	return hw_app_http_resp_set_body(resp, src, slice_len) == 0 ? 1 : -1;
}

static int resp_set_not_modified(hw_app_http_resp *resp, const char *etag_hex, const char *pack_name,
                                 const char *cache_control) {
	resp->status = 304;
	resp->content_type[0] = '\0';
	resp_add_cors(resp);
	resp_add_hdr(resp, "ETag: \"%s\"", etag_hex);
	if (pack_name && pack_name[0]) resp_add_hdr(resp, "X-HWPK-Pack: %s", pack_name);
	if (cache_control && cache_control[0]) resp_add_hdr(resp, "Cache-Control: %s", cache_control);
	return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
}

static int handle_health(hwpk_serve_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	pthread_rwlock_rdlock(&st->rw);
	size_t packs = st->pack_count;
	size_t places = st->total_places;
	size_t assets = st->total_assets;
	size_t cas = st->total_cas;
	int has_local = st->local_dir[0] != '\0';
	int has_remote = st->remote.enabled;
	pthread_rwlock_unlock(&st->rw);

	pthread_mutex_lock(&st->cache.mu);
	int cache_on = st->cache.enabled;
	uint64_t c_used = st->cache.used_bytes;
	uint64_t c_max = st->cache.max_bytes;
	uint64_t c_entries = st->cache.entry_count;
	uint64_t c_hits = st->cache.hits;
	uint64_t c_misses = st->cache.misses;
	uint64_t c_evictions = st->cache.evictions;
	pthread_mutex_unlock(&st->cache.mu);

	const zstd_api *z = zstd_get();
	char buf[768];
	snprintf(buf, sizeof(buf),
	         "{\"status\":\"ok\",\"pack_count\":%zu,\"place_count\":%zu,\"asset_count\":%zu,"
	         "\"cas_count\":%zu,\"zstd\":%s,\"has_local\":%s,\"has_remote\":%s,"
	         "\"cache\":{\"enabled\":%s,\"bytes\":%" PRIu64 ",\"max_bytes\":%" PRIu64 ","
	         "\"entries\":%" PRIu64 ",\"hits\":%" PRIu64 ",\"misses\":%" PRIu64 ",\"evictions\":%" PRIu64 "}}",
	         packs, places, assets, cas, z->available ? "true" : "false", has_local ? "true" : "false",
	         has_remote ? "true" : "false", cache_on ? "true" : "false", c_used, c_max, c_entries, c_hits, c_misses,
	         c_evictions);
	return resp_set_json_for_req(req, resp, 200, buf);
}

static int handle_index(hwpk_serve_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	uint64_t limit = 200;
	uint64_t offset = 0;
	char qbuf[32];
	if (query_get_param(req->query, "limit", qbuf, sizeof(qbuf)) == 0) {
		uint64_t v = 0;
		if (parse_u64_strict(qbuf, &v) == 0 && v > 0) limit = v > 2000 ? 2000 : v;
	}
	if (query_get_param(req->query, "offset", qbuf, sizeof(qbuf)) == 0) {
		uint64_t v = 0;
		if (parse_u64_strict(qbuf, &v) == 0) offset = v;
	}

	jbuf jb = {0};
	pthread_rwlock_rdlock(&st->rw);
	jb_fmt(&jb, "{\"pack_count\":%zu,\"place_count\":%zu,\"asset_count\":%zu,\"packs\":[", st->pack_count,
	       st->total_places, st->total_assets);
	for (size_t i = 0; i < st->pack_count; i++) {
		const hwpk_pack *p = &st->packs[i];
		if (i > 0) jb_append(&jb, ",", 1);
		jb_append(&jb, "{\"name\":", 8);
		jb_str(&jb, p->name);
		jb_fmt(&jb, ",\"source\":\"%s\",\"size\":%" PRIu64 ",\"places\":%zu,\"assets\":%zu,\"cas\":%" PRIu32 "}",
		       p->is_remote ? "remote" : "local", p->file_size, p->place_count, p->asset_count, p->hdr.cas_count);
	}
	jb_append(&jb, "],\"places\":[", 12);

	uint64_t seen = 0;
	uint64_t emitted = 0;
	for (size_t i = 0; i < st->pack_count && emitted < limit; i++) {
		const hwpk_pack *p = &st->packs[i];
		for (uint32_t j = 0; j < p->hdr.toc_count && emitted < limit; j++) {
			const hwpk_toc_rec *e = &p->toc[j];
			if (e->kind != HWPK_ENTRY_PLACE) continue;
			if (seen++ < offset) continue;
			if (emitted > 0) jb_append(&jb, ",", 1);

			char sha_hex[65];
			hex_encode(e->content_sha256, HW_SHA256_LEN, sha_hex);
			const char *ename = (e->name_str_id < p->string_count) ? p->strings[e->name_str_id] : "";

			jb_fmt(&jb, "{\"place_id\":%" PRIu64 ",\"pack\":", e->place_id);
			jb_str(&jb, p->name);
			jb_append(&jb, ",\"name\":", 8);
			jb_str(&jb, ename);
			jb_fmt(&jb, ",\"raw_len\":%" PRIu32 ",\"comp_len\":%" PRIu32 ",\"codec\":%u,\"sha256\":\"%s\"}", e->raw_len,
			       e->comp_len, (unsigned)e->codec, sha_hex);
			emitted++;
		}
	}
	pthread_rwlock_unlock(&st->rw);
	jb_append(&jb, "]}", 2);

	if (jb.oom || !jb.data) {
		free(jb.data);
		return resp_set_json_for_req(req, resp, 500, "{\"error\":\"oom\"}");
	}
	int rc = resp_set_json_for_req(req, resp, 200, jb.data);
	free(jb.data);
	return rc;
}

static const hwpk_toc_rec *find_toc_by_id_kind(const hwpk_pack *p, uint64_t id, uint8_t kind) {
	if (p->hdr.toc_count == 0) return NULL;
	if (p->hdr.flags & HWPK_FLAG_TOC_SORTED_ID) {
		size_t lo = 0;
		size_t hi = p->hdr.toc_count;
		while (lo < hi) {
			size_t mid = lo + (hi - lo) / 2;
			if (p->toc[mid].place_id < id) {
				lo = mid + 1;
			} else {
				hi = mid;
			}
		}
		while (lo < p->hdr.toc_count && p->toc[lo].place_id == id) {
			if (p->toc[lo].kind == kind) return &p->toc[lo];
			lo++;
		}
		return NULL;
	}
	for (uint32_t i = 0; i < p->hdr.toc_count; i++) {
		if (p->toc[i].kind == kind && p->toc[i].place_id == id) return &p->toc[i];
	}
	return NULL;
}

static const hwpk_toc_rec *find_place_in_pack(const hwpk_pack *p, uint64_t place_id) {
	return find_toc_by_id_kind(p, place_id, HWPK_ENTRY_PLACE);
}

static const hwpk_toc_rec *find_asset_in_pack(const hwpk_pack *p, uint64_t asset_id) {
	return find_toc_by_id_kind(p, asset_id, HWPK_ENTRY_ASSET);
}

static int handle_asset_by_id(hwpk_serve_state *st, const hw_app_http_req *req, const char *id_str,
                              hw_app_http_resp *resp) {
	uint64_t asset_id = 0;
	if (parse_u64_strict(id_str, &asset_id) != 0 || asset_id == 0) {
		return resp_set_json_for_req(req, resp, 400, "{\"error\":\"invalid asset id\"}");
	}

	const char *inm = req_get_hdr(req, "If-None-Match");
	uint8_t *payload = NULL;
	size_t payload_len = 0;
	int cache_hit = 0;
	char sha_hex[65] = "";
	char pack_name[128] = "";
	int found = 0;
	int not_modified = 0;

	pthread_rwlock_rdlock(&st->rw);
	for (size_t i = 0; i < st->pack_count; i++) {
		const hwpk_toc_rec *e = find_asset_in_pack(&st->packs[i], asset_id);
		if (!e) continue;
		found = 1;
		hex_encode(e->content_sha256, HW_SHA256_LEN, sha_hex);
		snprintf(pack_name, sizeof(pack_name), "%s", st->packs[i].name);
		if (inm && etag_matches_if_none_match(inm, sha_hex)) {
			not_modified = 1;
			break;
		}
		if (extract_toc_payload(st, &st->packs[i], e, &payload, &payload_len, &cache_hit) != 0) {
			pthread_rwlock_unlock(&st->rw);
			return resp_set_json_for_req(req, resp, 502, "{\"error\":\"failed to extract or verify asset\"}");
		}
		break;
	}
	pthread_rwlock_unlock(&st->rw);

	if (!found) {
		return resp_set_json_for_req(req, resp, 404, "{\"error\":\"asset not found\"}");
	}
	if (not_modified) {
		return resp_set_not_modified(resp, sha_hex, pack_name, "public, max-age=31536000, immutable");
	}

	const char *ctype = sniff_content_type(payload, payload_len, 0);
	int rc = send_ranged_payload(req, resp, payload, payload_len, ctype, sha_hex, pack_name, cache_hit,
	                             "public, max-age=31536000, immutable");
	free(payload);
	return rc;
}

static int handle_assets_list(hwpk_serve_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	uint64_t limit = 200;
	uint64_t offset = 0;
	char qbuf[32];
	if (query_get_param(req->query, "limit", qbuf, sizeof(qbuf)) == 0) {
		uint64_t v = 0;
		if (parse_u64_strict(qbuf, &v) == 0 && v > 0) limit = v > 2000 ? 2000 : v;
	}
	if (query_get_param(req->query, "offset", qbuf, sizeof(qbuf)) == 0) {
		uint64_t v = 0;
		if (parse_u64_strict(qbuf, &v) == 0) offset = v;
	}

	jbuf jb = {0};
	pthread_rwlock_rdlock(&st->rw);
	jb_fmt(&jb, "{\"asset_count\":%zu,\"offset\":%" PRIu64 ",\"limit\":%" PRIu64 ",\"assets\":[", st->total_assets,
	       offset, limit);

	uint64_t seen = 0;
	uint64_t emitted = 0;
	for (size_t i = 0; i < st->pack_count && emitted < limit; i++) {
		const hwpk_pack *p = &st->packs[i];
		for (uint32_t j = 0; j < p->hdr.toc_count && emitted < limit; j++) {
			const hwpk_toc_rec *e = &p->toc[j];
			if (e->kind != HWPK_ENTRY_ASSET) continue;
			if (seen++ < offset) continue;
			if (emitted > 0) jb_append(&jb, ",", 1);

			char sha_hex[65];
			hex_encode(e->content_sha256, HW_SHA256_LEN, sha_hex);
			const char *ename = (e->name_str_id < p->string_count) ? p->strings[e->name_str_id] : "";

			jb_fmt(&jb, "{\"asset_id\":%" PRIu64 ",\"pack\":", e->place_id);
			jb_str(&jb, p->name);
			jb_append(&jb, ",\"name\":", 8);
			jb_str(&jb, ename);
			jb_fmt(&jb, ",\"raw_len\":%" PRIu32 ",\"comp_len\":%" PRIu32 ",\"codec\":%u,\"sha256\":\"%s\"}", e->raw_len,
			       e->comp_len, (unsigned)e->codec, sha_hex);
			emitted++;
		}
	}
	pthread_rwlock_unlock(&st->rw);
	jb_append(&jb, "]}", 2);

	if (jb.oom || !jb.data) {
		free(jb.data);
		return resp_set_json_for_req(req, resp, 500, "{\"error\":\"oom\"}");
	}
	int rc = resp_set_json_for_req(req, resp, 200, jb.data);
	free(jb.data);
	return rc;
}

// ---- Place asset-reference manifest scanner (XML + binary .rbxl/.rbxm) ------------------------

#define HWPK_MAX_MANIFEST_ASSETS 4096u

typedef struct id_set {
	uint64_t *ids;
	size_t count;
	size_t cap;
} id_set;

static void id_set_add(id_set *s, uint64_t id) {
	if (id == 0 || s->count >= HWPK_MAX_MANIFEST_ASSETS) return;
	for (size_t i = 0; i < s->count; i++) {
		if (s->ids[i] == id) return;
	}
	if (s->count == s->cap) {
		size_t ncap = s->cap ? s->cap * 2u : 64u;
		if (ncap > HWPK_MAX_MANIFEST_ASSETS) ncap = HWPK_MAX_MANIFEST_ASSETS;
		uint64_t *ni = realloc(s->ids, ncap * sizeof(*ni));
		if (!ni) return;
		s->ids = ni;
		s->cap = ncap;
	}
	s->ids[s->count++] = id;
}

static uint64_t scan_ascii_digits(const uint8_t *buf, size_t len, size_t pos, size_t *end_out) {
	uint64_t v = 0;
	size_t start = pos;
	while (pos < len && buf[pos] >= '0' && buf[pos] <= '9') {
		uint64_t d = (uint64_t)(buf[pos] - '0');
		if (v > (UINT64_MAX - d) / 10u) return 0;
		v = v * 10u + d;
		pos++;
	}
	*end_out = pos;
	return (pos > start) ? v : 0;
}

static int buf_contains_ascii(const uint8_t *buf, size_t len, const char *needle) {
	size_t nlen = strlen(needle);
	if (nlen == 0 || len < nlen) return 0;
	for (size_t i = 0; i + nlen <= len; i++) {
		if (buf[i] == (uint8_t)needle[0] && memcmp(buf + i, needle, nlen) == 0) return 1;
	}
	return 0;
}

static void scan_place_asset_refs(const uint8_t *buf, size_t len, id_set *out) {
	// Scan for both `rbxassetid://<id>` and `id=<id>` (from roblox.com/asset/?id=<id>).
	// Works across XML (.rbxlx) and uncompressed string segments of binary (.rbxl/.rbxm).
	static const char P_RBXASSET[] = "rbxassetid://";
	static const size_t L_RBXASSET = sizeof(P_RBXASSET) - 1;
	static const char P_ASSETQ[] = "/asset/?id=";
	static const size_t L_ASSETQ = sizeof(P_ASSETQ) - 1;
	static const char P_ASSETQ_AMP[] = "asset/?id=";
	static const size_t L_ASSETQ_AMP = sizeof(P_ASSETQ_AMP) - 1;
	static const char P_AMP_ID[] = "&amp;id=";
	static const size_t L_AMP_ID = sizeof(P_AMP_ID) - 1;
	static const char P_RAW_AMP_ID[] = "&id=";
	static const size_t L_RAW_AMP_ID = sizeof(P_RAW_AMP_ID) - 1;

	size_t i = 0;
	while (i < len) {
		if (i + L_RBXASSET < len && (buf[i] == 'r' || buf[i] == 'R') &&
		    strncasecmp((const char *)(buf + i), P_RBXASSET, L_RBXASSET) == 0) {
			size_t end = i + L_RBXASSET;
			uint64_t id = scan_ascii_digits(buf, len, i + L_RBXASSET, &end);
			id_set_add(out, id);
			i = end;
			continue;
		}
		if (i + L_ASSETQ < len && buf[i] == '/' && strncasecmp((const char *)(buf + i), P_ASSETQ, L_ASSETQ) == 0) {
			size_t end = i + L_ASSETQ;
			uint64_t id = scan_ascii_digits(buf, len, i + L_ASSETQ, &end);
			id_set_add(out, id);
			i = end;
			continue;
		}
		if (i + L_ASSETQ_AMP < len && (buf[i] == 'a' || buf[i] == 'A') &&
		    strncasecmp((const char *)(buf + i), P_ASSETQ_AMP, L_ASSETQ_AMP) == 0) {
			size_t end = i + L_ASSETQ_AMP;
			uint64_t id = scan_ascii_digits(buf, len, i + L_ASSETQ_AMP, &end);
			id_set_add(out, id);
			i = end;
			continue;
		}
		if (i + L_AMP_ID < len && buf[i] == '&' && strncasecmp((const char *)(buf + i), P_AMP_ID, L_AMP_ID) == 0) {
			size_t back = (i > 48) ? (i - 48) : 0;
			if (buf_contains_ascii(buf + back, i - back, "asset") ||
			    buf_contains_ascii(buf + back, i - back, "rbxthumb")) {
				size_t end = i + L_AMP_ID;
				uint64_t id = scan_ascii_digits(buf, len, i + L_AMP_ID, &end);
				id_set_add(out, id);
				i = end;
				continue;
			}
		}
		if (i + L_RAW_AMP_ID < len && buf[i] == '&' &&
		    strncasecmp((const char *)(buf + i), P_RAW_AMP_ID, L_RAW_AMP_ID) == 0) {
			size_t back = (i > 48) ? (i - 48) : 0;
			if (buf_contains_ascii(buf + back, i - back, "asset") ||
			    buf_contains_ascii(buf + back, i - back, "rbxthumb")) {
				size_t end = i + L_RAW_AMP_ID;
				uint64_t id = scan_ascii_digits(buf, len, i + L_RAW_AMP_ID, &end);
				id_set_add(out, id);
				i = end;
				continue;
			}
		}
		i++;
	}
}

static int handle_place_manifest(hwpk_serve_state *st, const hw_app_http_req *req, const char *id_str,
                                 hw_app_http_resp *resp) {
	uint64_t place_id = 0;
	if (parse_u64_strict(id_str, &place_id) != 0) {
		return resp_set_json_for_req(req, resp, 400, "{\"error\":\"invalid place id\"}");
	}

	const char *inm = req_get_hdr(req, "If-None-Match");
	uint8_t *payload = NULL;
	size_t payload_len = 0;
	int cache_hit = 0;
	char sha_hex[65] = "";
	char pack_name[128] = "";
	int found = 0;
	int not_modified = 0;

	pthread_rwlock_rdlock(&st->rw);
	for (size_t i = 0; i < st->pack_count; i++) {
		const hwpk_toc_rec *e = find_place_in_pack(&st->packs[i], place_id);
		if (!e) continue;
		found = 1;
		hex_encode(e->content_sha256, HW_SHA256_LEN, sha_hex);
		snprintf(pack_name, sizeof(pack_name), "%s", st->packs[i].name);
		if (inm && etag_matches_if_none_match(inm, sha_hex)) {
			not_modified = 1;
			break;
		}
		if (extract_toc_payload(st, &st->packs[i], e, &payload, &payload_len, &cache_hit) != 0) {
			pthread_rwlock_unlock(&st->rw);
			return resp_set_json_for_req(req, resp, 502, "{\"error\":\"failed to extract or verify place\"}");
		}
		break;
	}
	pthread_rwlock_unlock(&st->rw);

	if (!found) {
		return resp_set_json_for_req(req, resp, 404, "{\"error\":\"place not found\"}");
	}
	if (not_modified) {
		return resp_set_not_modified(resp, sha_hex, pack_name, "public, max-age=3600");
	}

	id_set refs = {0};
	scan_place_asset_refs(payload, payload_len, &refs);

	const char *fmt = "unknown";
	if (payload_len >= 8 && memcmp(payload, "<roblox!", 8) == 0) {
		fmt = "rbxl";
	} else if (payload_len >= 7 && (memcmp(payload, "<roblox", 7) == 0 || memcmp(payload, "<?xml", 5) == 0)) {
		fmt = "rbxlx";
	}
	int has_terrain = buf_contains_ascii(payload, payload_len, "SmoothGrid");
	int has_meshpart = buf_contains_ascii(payload, payload_len, "MeshPart");
	int has_union = buf_contains_ascii(payload, payload_len, "UnionOperation");
	free(payload);

	jbuf jb = {0};
	size_t avail = 0;
	size_t missing = 0;

	// Build asset entries while holding rwlock to match mounted packs.
	jbuf items = {0};
	pthread_rwlock_rdlock(&st->rw);
	for (size_t k = 0; k < refs.count; k++) {
		uint64_t aid = refs.ids[k];
		const hwpk_toc_rec *hit = NULL;
		const char *hit_pack = NULL;
		for (size_t i = 0; i < st->pack_count; i++) {
			hit = find_asset_in_pack(&st->packs[i], aid);
			if (hit) {
				hit_pack = st->packs[i].name;
				break;
			}
		}
		if (k > 0) jb_append(&items, ",", 1);
		if (hit) {
			avail++;
			char asha[65];
			hex_encode(hit->content_sha256, HW_SHA256_LEN, asha);
			jb_fmt(&items, "{\"id\":%" PRIu64 ",\"in_pack\":true,\"pack\":", aid);
			jb_str(&items, hit_pack);
			jb_fmt(&items, ",\"sha256\":\"%s\",\"raw_len\":%" PRIu32 "}", asha, hit->raw_len);
		} else {
			missing++;
			jb_fmt(&items, "{\"id\":%" PRIu64 ",\"in_pack\":false}", aid);
		}
	}
	pthread_rwlock_unlock(&st->rw);
	free(refs.ids);

	jb_fmt(&jb, "{\"place_id\":%" PRIu64 ",\"pack\":", place_id);
	jb_str(&jb, pack_name);
	jb_fmt(&jb,
	       ",\"place_sha256\":\"%s\",\"format\":\"%s\",\"has_terrain\":%s,\"has_meshpart\":%s,"
	       "\"has_union\":%s,\"asset_count\":%zu,\"available_count\":%zu,\"missing_count\":%zu,\"assets\":[",
	       sha_hex, fmt, has_terrain ? "true" : "false", has_meshpart ? "true" : "false",
	       has_union ? "true" : "false", avail + missing, avail, missing);
	if (items.data && items.len > 0) jb_append(&jb, items.data, items.len);
	jb_append(&jb, "]}", 2);
	free(items.data);

	if (jb.oom || !jb.data) {
		free(jb.data);
		return resp_set_json_for_req(req, resp, 500, "{\"error\":\"oom\"}");
	}
	resp_add_hdr(resp, "ETag: \"%s\"", sha_hex);
	resp_add_hdr(resp, "X-HWPK-Pack: %s", pack_name);
	resp_add_hdr(resp, "X-HWPK-Cache: %s", cache_hit ? "HIT" : "MISS");
	resp_add_hdr(resp, "Cache-Control: public, max-age=3600");
	int rc = resp_set_json_for_req(req, resp, 200, jb.data);
	free(jb.data);
	return rc;
}

static int handle_place(hwpk_serve_state *st, const hw_app_http_req *req, const char *id_str, hw_app_http_resp *resp) {
	uint64_t place_id = 0;
	if (parse_u64_strict(id_str, &place_id) != 0) {
		return resp_set_json_for_req(req, resp, 400, "{\"error\":\"invalid place id\"}");
	}

	const char *inm = req_get_hdr(req, "If-None-Match");
	uint8_t *payload = NULL;
	size_t payload_len = 0;
	int cache_hit = 0;
	char sha_hex[65] = "";
	char pack_name[128] = "";
	int found = 0;
	int not_modified = 0;

	pthread_rwlock_rdlock(&st->rw);
	for (size_t i = 0; i < st->pack_count; i++) {
		const hwpk_toc_rec *e = find_place_in_pack(&st->packs[i], place_id);
		if (!e) continue;
		found = 1;
		hex_encode(e->content_sha256, HW_SHA256_LEN, sha_hex);
		snprintf(pack_name, sizeof(pack_name), "%s", st->packs[i].name);
		if (inm && etag_matches_if_none_match(inm, sha_hex)) {
			not_modified = 1;
			break;
		}
		if (extract_toc_payload(st, &st->packs[i], e, &payload, &payload_len, &cache_hit) != 0) {
			pthread_rwlock_unlock(&st->rw);
			return resp_set_json_for_req(req, resp, 502, "{\"error\":\"failed to extract or verify place\"}");
		}
		break;
	}
	pthread_rwlock_unlock(&st->rw);

	if (!found) {
		return resp_set_json_for_req(req, resp, 404, "{\"error\":\"place not found\"}");
	}
	if (not_modified) {
		return resp_set_not_modified(resp, sha_hex, pack_name, "public, max-age=86400");
	}

	const char *ctype = sniff_content_type(payload, payload_len, 1);
	int rc = send_ranged_payload(req, resp, payload, payload_len, ctype, sha_hex, pack_name, cache_hit,
	                             "public, max-age=86400");
	free(payload);
	return rc;
}

static int handle_asset(hwpk_serve_state *st, const hw_app_http_req *req, const char *sha_str, hw_app_http_resp *resp) {
	uint8_t target_sha[HW_SHA256_LEN];
	if (hex_decode_sha256(sha_str, target_sha) != 0) {
		return resp_set_json_for_req(req, resp, 400, "{\"error\":\"invalid sha256\"}");
	}

	char sha_hex[65];
	hex_encode(target_sha, HW_SHA256_LEN, sha_hex);
	const char *inm = req_get_hdr(req, "If-None-Match");

	uint8_t *payload = NULL;
	size_t payload_len = 0;
	int cache_hit = 0;
	char pack_name[128] = "";
	int found = 0;
	int not_modified = 0;

	pthread_rwlock_rdlock(&st->rw);
	for (size_t i = 0; i < st->pack_count && !found; i++) {
		const hwpk_pack *p = &st->packs[i];
		for (uint32_t j = 0; j < p->hdr.toc_count; j++) {
			if (p->toc[j].kind == HWPK_ENTRY_ASSET && ct_memeq(p->toc[j].content_sha256, target_sha, HW_SHA256_LEN)) {
				found = 1;
				snprintf(pack_name, sizeof(pack_name), "%s", p->name);
				if (inm && etag_matches_if_none_match(inm, sha_hex)) {
					not_modified = 1;
					break;
				}
				if (extract_toc_payload(st, p, &p->toc[j], &payload, &payload_len, &cache_hit) != 0) {
					pthread_rwlock_unlock(&st->rw);
					return resp_set_json_for_req(req, resp, 502, "{\"error\":\"failed to extract asset\"}");
				}
				break;
			}
		}
		if (found) break;
		for (uint32_t j = 0; j < p->hdr.cas_count; j++) {
			if (ct_memeq(p->cas[j].sha256, target_sha, HW_SHA256_LEN)) {
				found = 1;
				snprintf(pack_name, sizeof(pack_name), "%s", p->name);
				if (inm && etag_matches_if_none_match(inm, sha_hex)) {
					not_modified = 1;
					break;
				}
				if (extract_cas_payload(st, p, &p->cas[j], &payload, &payload_len, &cache_hit) != 0) {
					pthread_rwlock_unlock(&st->rw);
					return resp_set_json_for_req(req, resp, 502, "{\"error\":\"failed to extract cas blob\"}");
				}
				break;
			}
		}
	}
	pthread_rwlock_unlock(&st->rw);

	if (!found) {
		return resp_set_json_for_req(req, resp, 404, "{\"error\":\"asset not found\"}");
	}
	if (not_modified) {
		return resp_set_not_modified(resp, sha_hex, pack_name, "public, max-age=31536000, immutable");
	}

	const char *ctype = sniff_content_type(payload, payload_len, 0);
	int rc = send_ranged_payload(req, resp, payload, payload_len, ctype, sha_hex, pack_name, cache_hit,
	                             "public, max-age=31536000, immutable");
	free(payload);
	return rc;
}

static int handle_pack(hwpk_serve_state *st, const hw_app_http_req *req, const char *name, hw_app_http_resp *resp) {
	if (!valid_pack_name(name)) {
		return resp_set_json_for_req(req, resp, 400, "{\"error\":\"invalid pack name\"}");
	}
	if (!check_pack_auth(st, req, name)) {
		return resp_set_json_for_req(req, resp, 403, "{\"error\":\"forbidden\"}");
	}

	const char *range_hdr = req_get_hdr(req, "Range");
	uint64_t rstart = 0;
	uint64_t rend = 0;
	int is_range = 0;

	pthread_rwlock_rdlock(&st->rw);
	const hwpk_pack *p = NULL;
	for (size_t i = 0; i < st->pack_count; i++) {
		if (strcmp(st->packs[i].name, name) == 0) {
			p = &st->packs[i];
			break;
		}
	}
	if (!p) {
		pthread_rwlock_unlock(&st->rw);
		return resp_set_json_for_req(req, resp, 404, "{\"error\":\"pack not found\"}");
	}

	uint64_t total = p->file_size;
	const char *inm = req_get_hdr(req, "If-None-Match");
	if (inm && p->index_sha_hex[0] && etag_matches_if_none_match(inm, p->index_sha_hex)) {
		char etag_copy[65];
		memcpy(etag_copy, p->index_sha_hex, sizeof(etag_copy));
		pthread_rwlock_unlock(&st->rw);
		return resp_set_not_modified(resp, etag_copy, name, "public, max-age=3600");
	}
	if (range_hdr && range_hdr[0]) {
		if (parse_byte_range(range_hdr, total, &rstart, &rend) != 0) {
			pthread_rwlock_unlock(&st->rw);
			resp->status = 416;
			memcpy(resp->content_type, "application/json", sizeof("application/json"));
			resp_add_cors(resp);
			resp_add_hdr(resp, "Content-Range: bytes */%" PRIu64, total);
			if (req_is_head(req)) {
				resp->has_head_len = 1;
				resp->head_content_length = 33;
				return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
			}
			return hw_app_http_resp_set_body(resp, "{\"error\":\"range not satisfiable\"}", 33) == 0 ? 1 : -1;
		}
		is_range = 1;
	} else {
		rstart = 0;
		rend = total > 0 ? total - 1 : 0;
	}

	uint64_t slice_len = (total > 0) ? (rend - rstart + 1) : 0;
	if (slice_len > HWPK_MAX_PACK_SLICE) {
		pthread_rwlock_unlock(&st->rw);
		return resp_set_json_for_req(req, resp, 413, "{\"error\":\"requested pack slice too large; use Range\"}");
	}

	resp_add_cors(resp);
	if (p->index_sha_hex[0]) resp_add_hdr(resp, "ETag: \"%s\"", p->index_sha_hex);
	resp_add_hdr(resp, "Accept-Ranges: bytes");
	if (is_range) {
		resp_add_hdr(resp, "Content-Range: bytes %" PRIu64 "-%" PRIu64 "/%" PRIu64, rstart, rend, total);
	}
	resp->status = is_range ? 206 : 200;
	memcpy(resp->content_type, "application/octet-stream", sizeof("application/octet-stream"));

	if (req_is_head(req)) {
		pthread_rwlock_unlock(&st->rw);
		resp->has_head_len = 1;
		resp->head_content_length = slice_len;
		return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	}

	uint8_t *buf = NULL;
	if (slice_len > 0 && fetch_pack_slice(st, p, rstart, (uint32_t)slice_len, &buf) != 0) {
		pthread_rwlock_unlock(&st->rw);
		resp->extra_header_count = 0;
		return resp_set_json_for_req(req, resp, 502, "{\"error\":\"upstream pack read failed\"}");
	}
	pthread_rwlock_unlock(&st->rw);

	int rc = hw_app_http_resp_set_body(resp, buf ? buf : (const uint8_t *)"", (size_t)slice_len);
	free(buf);
	return rc == 0 ? 1 : -1;
}

// ---- Module lifecycle & config parsing --------------------------------------------------------

static void apply_kv_arg(hwpk_serve_state *st, const char *arg, char *remote_url_out, size_t remote_url_cap,
                         char *remote_user_out, size_t remote_user_cap, char *remote_pass_out, size_t remote_pass_cap,
                         char *cache_dir_out, size_t cache_dir_cap, uint64_t *cache_mb_out, char *cidr_out,
                         size_t cidr_cap) {
	if (!arg || !arg[0]) return;
	char copy[2048];
	snprintf(copy, sizeof(copy), "%s", arg);

	char *saveptr = NULL;
	for (char *tok = strtok_r(copy, " \t;", &saveptr); tok; tok = strtok_r(NULL, " \t;", &saveptr)) {
		char *eq = strchr(tok, '=');
		if (!eq) {
			// Bare path argument treated as local dir=<path>.
			snprintf(st->local_dir, sizeof(st->local_dir), "%s", tok);
			continue;
		}
		*eq++ = '\0';
		if (strcmp(tok, "dir") == 0) {
			snprintf(st->local_dir, sizeof(st->local_dir), "%s", eq);
		} else if (strcmp(tok, "remote") == 0) {
			snprintf(remote_url_out, remote_url_cap, "%s", eq);
		} else if (strcmp(tok, "remote_user") == 0) {
			snprintf(remote_user_out, remote_user_cap, "%s", eq);
		} else if (strcmp(tok, "remote_pass") == 0) {
			snprintf(remote_pass_out, remote_pass_cap, "%s", eq);
		} else if (strcmp(tok, "cache_dir") == 0) {
			snprintf(cache_dir_out, cache_dir_cap, "%s", eq);
		} else if (strcmp(tok, "cache_max_mb") == 0) {
			uint64_t v = 0;
			if (parse_u64_strict(eq, &v) == 0) *cache_mb_out = v;
		} else if (strcmp(tok, "hmac_secret") == 0) {
			snprintf(st->hmac_secret, sizeof(st->hmac_secret), "%s", eq);
			st->has_hmac = st->hmac_secret[0] != '\0';
		} else if (strcmp(tok, "allow_cidr") == 0) {
			snprintf(cidr_out, cidr_cap, "%s", eq);
		}
	}
}

static void *hwpk_serve_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	hwpk_serve_state *st = calloc(1, sizeof(*st));
	if (!st) {
		snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	pthread_rwlock_init(&st->rw, NULL);

	char remote_url[512] = "";
	char remote_user[128] = "";
	char remote_pass[256] = "";
	char cache_dir[512] = "";
	char cidr_list[512] = "";
	uint64_t cache_mb = HW_HWPK_SERVE_DEFAULT_CACHE_MB;

	// Load defaults from environment first.
	const char *env = getenv(HW_HWPK_ENV_DIR);
	if (env && env[0]) snprintf(st->local_dir, sizeof(st->local_dir), "%s", env);
	env = getenv(HW_HWPK_ENV_REMOTE_URL);
	if (env && env[0]) snprintf(remote_url, sizeof(remote_url), "%s", env);
	env = getenv(HW_HWPK_ENV_REMOTE_USER);
	if (env && env[0]) snprintf(remote_user, sizeof(remote_user), "%s", env);
	env = getenv(HW_HWPK_ENV_REMOTE_PASS);
	if (env && env[0]) snprintf(remote_pass, sizeof(remote_pass), "%s", env);
	env = getenv(HW_HWPK_ENV_CACHE_DIR);
	if (env && env[0]) snprintf(cache_dir, sizeof(cache_dir), "%s", env);
	env = getenv(HW_HWPK_ENV_CACHE_MB);
	if (env && env[0]) {
		uint64_t v = 0;
		if (parse_u64_strict(env, &v) == 0) cache_mb = v;
	}
	env = getenv(HW_HWPK_ENV_HMAC_SECRET);
	if (env && env[0]) {
		snprintf(st->hmac_secret, sizeof(st->hmac_secret), "%s", env);
		st->has_hmac = 1;
	}
	env = getenv(HW_HWPK_ENV_ALLOW_CIDR);
	if (env && env[0]) snprintf(cidr_list, sizeof(cidr_list), "%s", env);

	// Explicit nginx directive args override environment defaults.
	if (host && host->arg && host->arg[0]) {
		apply_kv_arg(st, host->arg, remote_url, sizeof(remote_url), remote_user, sizeof(remote_user), remote_pass,
		             sizeof(remote_pass), cache_dir, sizeof(cache_dir), &cache_mb, cidr_list, sizeof(cidr_list));
	}

	if (remote_url[0]) {
		if (parse_remote_url(remote_url, &st->remote) != 0) {
			snprintf(err, err_cap, "remote URL must be loopback http://127.0.0.1:<port>/...");
			pthread_rwlock_destroy(&st->rw);
			free(st);
			return NULL;
		}
		if (remote_user[0] || remote_pass[0]) {
			char creds[400];
			int clen = snprintf(creds, sizeof(creds), "%s:%s", remote_user, remote_pass);
			char b64[600];
			if (clen > 0 && (size_t)clen < sizeof(creds) &&
			    hw_base64_encode((const uint8_t *)creds, (size_t)clen, b64, sizeof(b64)) > 0) {
				snprintf(st->remote.auth_header, sizeof(st->remote.auth_header), "Basic %s", b64);
			}
			memset(creds, 0, sizeof(creds));
		}
	}
	memset(remote_pass, 0, sizeof(remote_pass));

	if (cidr_list[0]) {
		char *saveptr = NULL;
		for (char *tok = strtok_r(cidr_list, ",", &saveptr); tok && st->allow_cidr_count < HWPK_MAX_CIDRS;
		     tok = strtok_r(NULL, ",", &saveptr)) {
			if (parse_cidr(tok, &st->allow_cidrs[st->allow_cidr_count]) != 0) {
				snprintf(err, err_cap, "invalid allow_cidr entry '%s'", tok);
				pthread_rwlock_destroy(&st->rw);
				free(st);
				return NULL;
			}
			st->allow_cidr_count++;
		}
	}

	uint64_t max_mb = UINT64_MAX / (1024ULL * 1024ULL);
	uint64_t cache_max_bytes = (cache_mb > max_mb) ? UINT64_MAX : (cache_mb * 1024ULL * 1024ULL);
	nvme_cache_init(&st->cache, cache_dir, cache_max_bytes);
	state_reload_packs(st);
	return st;
}

static int hwpk_serve_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	hwpk_serve_state *st = (hwpk_serve_state *)state;
	if (!st || !req || !req->path) return 0;

	static const char PREFIX[] = "/roblox/hwpk";
	size_t plen = sizeof(PREFIX) - 1;
	if (strncmp(req->path, PREFIX, plen) != 0) return 0;
	const char *sub = req->path + plen;
	if (sub[0] != '\0' && sub[0] != '/') return 0;

	// Reject any raw or percent-encoded path traversal attempt early (before OPTIONS too).
	if (strstr(sub, "..") != NULL || strchr(sub, '\\') != NULL || has_encoded_traversal(sub)) {
		return resp_set_json_for_req(req, resp, 400, "{\"error\":\"invalid path\"}");
	}

	if (req->method && strcmp(req->method, "OPTIONS") == 0) {
		resp->status = 204;
		resp->content_type[0] = '\0';
		resp_add_cors(resp);
		resp_add_hdr(resp, "Access-Control-Allow-Methods: GET, HEAD, OPTIONS");
		resp_add_hdr(resp, "Access-Control-Allow-Headers: Range, If-None-Match, X-HWPK-Token, X-HWPK-Exp");
		resp_add_hdr(resp, "Access-Control-Max-Age: 86400");
		return hw_app_http_resp_set_body(resp, "", 0) == 0 ? 1 : -1;
	}

	if (!req->method || (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0)) {
		resp_add_hdr(resp, "Allow: GET, HEAD, OPTIONS");
		return resp_set_json_for_req(req, resp, 405, "{\"error\":\"method not allowed\"}");
	}

	if (strcmp(sub, "/health") == 0) return handle_health(st, req, resp);
	if (strcmp(sub, "/index") == 0 || strcmp(sub, "") == 0 || strcmp(sub, "/") == 0) {
		return handle_index(st, req, resp);
	}
	if (strcmp(sub, "/assets") == 0) return handle_assets_list(st, req, resp);
	if (strncmp(sub, "/place/", 7) == 0) {
		const char *rest = sub + 7;
		const char *slash = strchr(rest, '/');
		if (slash && strcmp(slash, "/manifest") == 0) {
			char id_buf[32];
			size_t ilen = (size_t)(slash - rest);
			if (ilen == 0 || ilen >= sizeof(id_buf)) {
				return resp_set_json_for_req(req, resp, 400, "{\"error\":\"invalid place id\"}");
			}
			memcpy(id_buf, rest, ilen);
			id_buf[ilen] = '\0';
			return handle_place_manifest(st, req, id_buf, resp);
		}
		return handle_place(st, req, rest, resp);
	}
	if (strncmp(sub, "/asset-id/", 10) == 0) return handle_asset_by_id(st, req, sub + 10, resp);
	if (strncmp(sub, "/asset/", 7) == 0) return handle_asset(st, req, sub + 7, resp);
	if (strncmp(sub, "/pack/", 6) == 0) return handle_pack(st, req, sub + 6, resp);

	return resp_set_json_for_req(req, resp, 404, "{\"error\":\"not found\"}");
}

static int hwpk_serve_on_reload(void *state, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	hwpk_serve_state *st = (hwpk_serve_state *)state;
	if (st) state_reload_packs(st);
	return 0;
}

static void hwpk_serve_destroy(void *state) {
	hwpk_serve_state *st = (hwpk_serve_state *)state;
	if (!st) return;
	if (st->packs) {
		for (size_t i = 0; i < st->pack_count; i++) hwpk_pack_free(&st->packs[i]);
		free(st->packs);
	}
	nvme_cache_destroy(&st->cache);
	memset(st->hmac_secret, 0, sizeof(st->hmac_secret));
	memset(st->remote.auth_header, 0, sizeof(st->remote.auth_header));
	pthread_rwlock_destroy(&st->rw);
	free(st);
}

static const hw_app_module HW_APP_ROBLOX_HWPK_SERVE_MOD = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_hwpk",
    .default_mounts = {"/roblox/hwpk"},
    .default_mount_count = 1,
    .init = hwpk_serve_init,
    .on_http = hwpk_serve_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = hwpk_serve_on_reload,
    .destroy = hwpk_serve_destroy,
};

const hw_app_module *hw_app_roblox_hwpk_serve_v1(void) {
	return &HW_APP_ROBLOX_HWPK_SERVE_MOD;
}
