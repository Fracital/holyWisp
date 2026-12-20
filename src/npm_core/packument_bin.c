/*
 * holywisp/npm_core.h - HNPK mmap packument sidecar builder and reader.
 *
 * Binary layout (little-endian):
 *   header (56 bytes):
 *     0..3   magic "HNPK"
 *     4..5   format_version (u16 = 1)
 *     6      flags (u8, atomic byte: HW_HNPK_PUBLIC | HW_HNPK_R2_SYNCED | HW_HNPK_PINNED)
 *     7      reserved (u8)
 *     8..11  total_size (u32)
 *     12..15 name_off (u32)
 *     16..19 name_len (u32)
 *     20..23 version_count (u32)
 *     24..27 versions_off (u32)
 *     28..31 dist_tag_count (u32)
 *     32..35 dist_tags_off (u32)
 *     36..39 install_json_off (u32)
 *     40..43 install_json_len (u32)
 *     44..47 strings_off (u32)
 *     48..51 strings_len (u32)
 *     52..55 reserved2 (u32)
 *   version record (84 bytes each):
 *     0..3   version_off (u32, relative to file start)
 *     4..7   version_len (u32)
 *     8..15  tarball_size (u64)
 *     16..79 sha512 (64 raw bytes)
 *     80..83 flags (u32)
 *   dist_tag record (16 bytes each):
 *     0..3   tag_off (u32, relative to file start)
 *     4..7   tag_len (u32)
 *     8..11  version_idx (u32)
 *     12..15 reserved (u32)
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/npm_core.h"

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/mman.h>
#include <sys/stat.h>

#define HNPK_HDR_SIZE     56
#define HNPK_VER_REC_SIZE 84
#define HNPK_TAG_REC_SIZE 16
#define HNPK_FLAGS_OFF    6

static const uint8_t HNPK_MAGIC[4] = {'H', 'N', 'P', 'K'};

_Static_assert(sizeof(_Atomic uint8_t) == 1 && _Alignof(_Atomic uint8_t) == 1,
               "atomic uint8_t must be 1 byte and 1-byte aligned");

static uint16_t load_le16(const uint8_t *p) {
	return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t load_le32(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t load_le64(const uint8_t *p) {
	return (uint64_t)load_le32(p) | ((uint64_t)load_le32(p + 4) << 32);
}

static void store_le16(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)((v >> 8) & 0xff);
}

static void store_le32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v & 0xff);
	p[1] = (uint8_t)((v >> 8) & 0xff);
	p[2] = (uint8_t)((v >> 16) & 0xff);
	p[3] = (uint8_t)((v >> 24) & 0xff);
}

static void store_le64(uint8_t *p, uint64_t v) {
	store_le32(p, (uint32_t)(v & 0xffffffffULL));
	store_le32(p + 4, (uint32_t)(v >> 32));
}

static int range_ok(size_t total, uint32_t off, uint32_t len) {
	if (off > total) return 0;
	if (len > total - off) return 0;
	return 1;
}

int hw_hnpk_build(const char *pkg_name, uint8_t flags, const hw_hnpk_version_in *versions, size_t version_count,
                  const hw_hnpk_dist_tag_in *dist_tags, size_t dist_tag_count, const uint8_t *install_json,
                  size_t install_json_len, uint8_t **out, size_t *out_len) {
	if (!pkg_name || !out || !out_len) return -1;
	if (version_count > 0 && !versions) return -1;
	if (dist_tag_count > 0 && !dist_tags) return -1;
	if (install_json_len > 0 && !install_json) return -1;

	size_t name_len = strlen(pkg_name);
	if (name_len == 0) return -1;

	// Compute total string table size (NUL-terminated strings for easy inspection).
	size_t strings_len = name_len + 1;
	for (size_t i = 0; i < version_count; i++) {
		if (!versions[i].version) return -1;
		size_t vl = strlen(versions[i].version);
		if (vl == 0 || vl > UINT32_MAX - strings_len - 1) return -1;
		strings_len += vl + 1;
	}
	for (size_t i = 0; i < dist_tag_count; i++) {
		if (!dist_tags[i].tag) return -1;
		if (dist_tags[i].version_idx >= version_count) return -1;
		size_t tl = strlen(dist_tags[i].tag);
		if (tl == 0 || tl > UINT32_MAX - strings_len - 1) return -1;
		strings_len += tl + 1;
	}

	if (version_count > (size_t)(UINT32_MAX / HNPK_VER_REC_SIZE)) return -1;
	if (dist_tag_count > (size_t)(UINT32_MAX / HNPK_TAG_REC_SIZE)) return -1;

	size_t versions_bytes = version_count * HNPK_VER_REC_SIZE;
	size_t tags_bytes = dist_tag_count * HNPK_TAG_REC_SIZE;
	size_t total = HNPK_HDR_SIZE;
	if (versions_bytes > UINT32_MAX - total) return -1;
	size_t versions_off = total;
	total += versions_bytes;
	if (tags_bytes > UINT32_MAX - total) return -1;
	size_t dist_tags_off = total;
	total += tags_bytes;
	if (install_json_len > UINT32_MAX - total) return -1;
	size_t install_json_off = total;
	total += install_json_len;
	if (strings_len > UINT32_MAX - total) return -1;
	size_t strings_off = total;
	total += strings_len;

	uint8_t *buf = (uint8_t *)calloc(1, total);
	if (!buf) return -1;

	size_t s_cur = strings_off;
	size_t name_off = s_cur;
	memcpy(buf + s_cur, pkg_name, name_len);
	buf[s_cur + name_len] = '\0';
	s_cur += name_len + 1;

	for (size_t i = 0; i < version_count; i++) {
		size_t vl = strlen(versions[i].version);
		uint32_t voff = (uint32_t)s_cur;
		memcpy(buf + s_cur, versions[i].version, vl);
		buf[s_cur + vl] = '\0';
		s_cur += vl + 1;

		uint8_t *rec = buf + versions_off + i * HNPK_VER_REC_SIZE;
		store_le32(rec + 0, voff);
		store_le32(rec + 4, (uint32_t)vl);
		store_le64(rec + 8, versions[i].tarball_size);
		memcpy(rec + 16, versions[i].sha512, HW_SHA512_LEN);
		store_le32(rec + 80, versions[i].flags);
	}

	for (size_t i = 0; i < dist_tag_count; i++) {
		size_t tl = strlen(dist_tags[i].tag);
		uint32_t toff = (uint32_t)s_cur;
		memcpy(buf + s_cur, dist_tags[i].tag, tl);
		buf[s_cur + tl] = '\0';
		s_cur += tl + 1;

		uint8_t *rec = buf + dist_tags_off + i * HNPK_TAG_REC_SIZE;
		store_le32(rec + 0, toff);
		store_le32(rec + 4, (uint32_t)tl);
		store_le32(rec + 8, dist_tags[i].version_idx);
		store_le32(rec + 12, 0);
	}

	if (install_json_len > 0) {
		memcpy(buf + install_json_off, install_json, install_json_len);
	}

	memcpy(buf + 0, HNPK_MAGIC, 4);
	store_le16(buf + 4, HW_HNPK_VERSION);
	buf[HNPK_FLAGS_OFF] = flags;
	buf[7] = 0;
	store_le32(buf + 8, (uint32_t)total);
	store_le32(buf + 12, (uint32_t)name_off);
	store_le32(buf + 16, (uint32_t)name_len);
	store_le32(buf + 20, (uint32_t)version_count);
	store_le32(buf + 24, (uint32_t)versions_off);
	store_le32(buf + 28, (uint32_t)dist_tag_count);
	store_le32(buf + 32, (uint32_t)dist_tags_off);
	store_le32(buf + 36, (uint32_t)install_json_off);
	store_le32(buf + 40, (uint32_t)install_json_len);
	store_le32(buf + 44, (uint32_t)strings_off);
	store_le32(buf + 48, (uint32_t)strings_len);
	store_le32(buf + 52, 0);

	*out = buf;
	*out_len = total;
	return 0;
}

int hw_hnpk_open_buf(const uint8_t *buf, size_t len, hw_hnpk_view *out) {
	if (!buf || !out || len < HNPK_HDR_SIZE) return -1;
	if (memcmp(buf, HNPK_MAGIC, 4) != 0) return -1;
	if (load_le16(buf + 4) != HW_HNPK_VERSION) return -1;

	uint32_t total = load_le32(buf + 8);
	if (total < HNPK_HDR_SIZE || total > len) return -1;

	uint32_t name_off = load_le32(buf + 12);
	uint32_t name_len = load_le32(buf + 16);
	uint32_t ver_count = load_le32(buf + 20);
	uint32_t ver_off = load_le32(buf + 24);
	uint32_t tag_count = load_le32(buf + 28);
	uint32_t tag_off = load_le32(buf + 32);
	uint32_t ij_off = load_le32(buf + 36);
	uint32_t ij_len = load_le32(buf + 40);
	uint32_t str_off = load_le32(buf + 44);
	uint32_t str_len = load_le32(buf + 48);

	if (ver_count > (total / HNPK_VER_REC_SIZE)) return -1;
	if (tag_count > (total / HNPK_TAG_REC_SIZE)) return -1;
	if (!range_ok(total, name_off, name_len)) return -1;
	if (!range_ok(total, ver_off, ver_count * HNPK_VER_REC_SIZE)) return -1;
	if (!range_ok(total, tag_off, tag_count * HNPK_TAG_REC_SIZE)) return -1;
	if (!range_ok(total, ij_off, ij_len)) return -1;
	if (!range_ok(total, str_off, str_len)) return -1;

	// Validate all version record string offsets.
	for (uint32_t i = 0; i < ver_count; i++) {
		const uint8_t *rec = buf + ver_off + i * HNPK_VER_REC_SIZE;
		uint32_t vo = load_le32(rec + 0);
		uint32_t vl = load_le32(rec + 4);
		if (!range_ok(total, vo, vl)) return -1;
	}
	// Validate all dist_tag record string offsets and version indices.
	for (uint32_t i = 0; i < tag_count; i++) {
		const uint8_t *rec = buf + tag_off + i * HNPK_TAG_REC_SIZE;
		uint32_t to = load_le32(rec + 0);
		uint32_t tl = load_le32(rec + 4);
		uint32_t vidx = load_le32(rec + 8);
		if (!range_ok(total, to, tl) || vidx >= ver_count) return -1;
	}

	memset(out, 0, sizeof(*out));
	out->base = buf;
	out->size = total;
	out->pkg_name = (const char *)(buf + name_off);
	out->pkg_name_len = name_len;
	out->version_count = ver_count;
	out->dist_tag_count = tag_count;
	out->versions_off = ver_off;
	out->dist_tags_off = tag_off;
	out->install_json_off = ij_off;
	out->install_json_len = ij_len;
	out->strings_off = str_off;
	out->strings_len = str_len;
	return 0;
}

int hw_hnpk_write_file(const char *path, const uint8_t *buf, size_t len) {
	if (!path || !buf || len < HNPK_HDR_SIZE) return -1;
	char tmp_path[1200];
	int w = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp-XXXXXX", path);
	if (w < 0 || (size_t)w >= sizeof(tmp_path)) return -1;

	int fd = mkstemp(tmp_path);
	if (fd < 0) return -1;

	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, buf + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			goto fail;
		}
		off += (size_t)n;
	}
	if (fsync(fd) != 0) goto fail;
	if (close(fd) != 0) {
		fd = -1;
		goto fail;
	}
	fd = -1;
	if (rename(tmp_path, path) != 0) goto fail;
	return 0;

fail:
	if (fd >= 0) close(fd);
	unlink(tmp_path);
	return -1;
}

int hw_hnpk_mmap_open(const char *path, int writable, hw_hnpk_mmap *out) {
	if (!path || !out) return -1;
	memset(out, 0, sizeof(*out));
	out->fd = -1;

	int fd = open(path, writable ? O_RDWR : O_RDONLY);
	if (fd < 0) return -1;

	struct stat st;
	if (fstat(fd, &st) != 0 || st.st_size < HNPK_HDR_SIZE) {
		close(fd);
		return -1;
	}
	size_t size = (size_t)st.st_size;
	int prot = writable ? (PROT_READ | PROT_WRITE) : PROT_READ;
	void *map = mmap(NULL, size, prot, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) {
		close(fd);
		return -1;
	}

	if (hw_hnpk_open_buf((const uint8_t *)map, size, &out->view) != 0) {
		munmap(map, size);
		close(fd);
		return -1;
	}

	out->base = (uint8_t *)map;
	out->size = size;
	out->fd = fd;
	return 0;
}

void hw_hnpk_mmap_close(hw_hnpk_mmap *m) {
	if (!m) return;
	if (m->base && m->size > 0) munmap(m->base, m->size);
	if (m->fd >= 0) close(m->fd);
	memset(m, 0, sizeof(*m));
	m->fd = -1;
}

uint8_t hw_hnpk_get_flags(const hw_hnpk_view *v) {
	if (!v || !v->base || v->size < HNPK_HDR_SIZE) return 0;
	const _Atomic uint8_t *fp = (const _Atomic uint8_t *)(v->base + HNPK_FLAGS_OFF);
	return atomic_load_explicit(fp, memory_order_acquire);
}

void hw_hnpk_set_flags(uint8_t *base, uint8_t flags) {
	if (!base) return;
	_Atomic uint8_t *fp = (_Atomic uint8_t *)(base + HNPK_FLAGS_OFF);
	atomic_store_explicit(fp, flags, memory_order_release);
}

uint8_t hw_hnpk_or_flags(uint8_t *base, uint8_t mask) {
	if (!base) return 0;
	_Atomic uint8_t *fp = (_Atomic uint8_t *)(base + HNPK_FLAGS_OFF);
	return atomic_fetch_or_explicit(fp, mask, memory_order_acq_rel);
}

int hw_hnpk_get_version(const hw_hnpk_view *v, uint32_t idx, hw_hnpk_version_info *out) {
	if (!v || !out || idx >= v->version_count) return -1;
	const uint8_t *rec = v->base + v->versions_off + (size_t)idx * HNPK_VER_REC_SIZE;
	uint32_t vo = load_le32(rec + 0);
	uint32_t vl = load_le32(rec + 4);
	out->version = (const char *)(v->base + vo);
	out->version_len = vl;
	out->tarball_size = load_le64(rec + 8);
	out->sha512 = rec + 16;
	out->flags = load_le32(rec + 80);
	return 0;
}

int hw_hnpk_find_version(const hw_hnpk_view *v, const char *version, hw_hnpk_version_info *out) {
	if (!v || !version || !out) return -1;
	size_t vlen = strlen(version);
	for (uint32_t i = 0; i < v->version_count; i++) {
		hw_hnpk_version_info info;
		if (hw_hnpk_get_version(v, i, &info) != 0) return -1;
		if (info.version_len == vlen && memcmp(info.version, version, vlen) == 0) {
			*out = info;
			return 0;
		}
	}
	return -1;
}

int hw_hnpk_find_dist_tag(const hw_hnpk_view *v, const char *tag, uint32_t *out_version_idx) {
	if (!v || !tag || !out_version_idx) return -1;
	size_t tlen = strlen(tag);
	for (uint32_t i = 0; i < v->dist_tag_count; i++) {
		const uint8_t *rec = v->base + v->dist_tags_off + (size_t)i * HNPK_TAG_REC_SIZE;
		uint32_t to = load_le32(rec + 0);
		uint32_t tl = load_le32(rec + 4);
		if (tl == tlen && memcmp(v->base + to, tag, tlen) == 0) {
			*out_version_idx = load_le32(rec + 8);
			return 0;
		}
	}
	return -1;
}

int hw_hnpk_get_install_json(const hw_hnpk_view *v, const uint8_t **out_ptr, size_t *out_len) {
	if (!v || !out_ptr || !out_len) return -1;
	*out_ptr = v->base + v->install_json_off;
	*out_len = v->install_json_len;
	return 0;
}
