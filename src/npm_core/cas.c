/*
 * holywisp/npm_core.h - CAS path construction, atomic temp+rename writes, and package name
 * validation/canonicalization.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/npm_core.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

static int is_valid_name_char(unsigned char c) {
	if (c < 0x21 || c > 0x7e) return 0; // reject control chars, spaces, DEL, non-ASCII
	// Reject path / URL metacharacters not allowed in npm package names.
	switch (c) {
	case '\\':
	case '?':
	case '#':
	case '%':
	case ':':
	case ';':
	case '<':
	case '>':
	case '"':
	case '\'':
	case '`':
		return 0;
	default:
		return 1;
	}
}

static int validate_segment(const char *s, size_t len) {
	if (len == 0) return -1;
	if ((len == 1 && s[0] == '.') || (len == 2 && s[0] == '.' && s[1] == '.')) return -1;
	if (s[0] == '.' || s[0] == '_') return -1;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '/' || !is_valid_name_char(c)) return -1;
	}
	return 0;
}

int hw_npm_canon_name(const char *raw, char *out, size_t out_cap) {
	if (!raw || !out || out_cap == 0) return -1;

	char buf[HW_NPM_NAME_MAX + 1];
	size_t n = 0;
	for (size_t i = 0; raw[i] != '\0'; i++) {
		if (n >= HW_NPM_NAME_MAX) return -1;
		unsigned char c = (unsigned char)raw[i];
		if (c == '%') {
			char h1 = raw[i + 1];
			char h2 = raw[i + 2];
			if (h1 == '2' && (h2 == 'f' || h2 == 'F')) {
				buf[n++] = '/';
				i += 2;
				continue;
			}
			return -1;
		}
		if (c < 0x21 || c > 0x7e) return -1;
		buf[n++] = (char)c;
	}
	buf[n] = '\0';
	if (n == 0) return -1;

	// Reject any ".." path traversal anywhere and any "//" double slash.
	if (strstr(buf, "..") != NULL) return -1;
	if (strstr(buf, "//") != NULL) return -1;
	if (buf[0] == '/' || buf[n - 1] == '/') return -1;

	if (buf[0] == '@') {
		const char *slash = strchr(buf + 1, '/');
		if (!slash) return -1;
		if (strchr(slash + 1, '/') != NULL) return -1;
		size_t scope_len = (size_t)(slash - (buf + 1));
		size_t pkg_len = n - (size_t)(slash - buf) - 1;
		if (validate_segment(buf + 1, scope_len) != 0) return -1;
		if (validate_segment(slash + 1, pkg_len) != 0) return -1;
	} else {
		if (strchr(buf, '/') != NULL) return -1;
		if (validate_segment(buf, n) != 0) return -1;
	}

	if (n + 1 > out_cap) return -1;
	memcpy(out, buf, n + 1);
	return 0;
}

int hw_cas_hex_sha512(const uint8_t sha512[HW_SHA512_LEN], char out[HW_CAS_HEX_LEN]) {
	static const char HEX[] = "0123456789abcdef";
	if (!sha512 || !out) return -1;
	for (size_t i = 0; i < HW_SHA512_LEN; i++) {
		out[i * 2] = HEX[(sha512[i] >> 4) & 0x0f];
		out[i * 2 + 1] = HEX[sha512[i] & 0x0f];
	}
	out[HW_SHA512_LEN * 2] = '\0';
	return 0;
}

int hw_cas_path(const char *root, const uint8_t sha512[HW_SHA512_LEN], char *out, size_t out_cap) {
	if (!root || root[0] == '\0' || !sha512 || !out || out_cap == 0) return -1;
	char hex[HW_CAS_HEX_LEN];
	hw_cas_hex_sha512(sha512, hex);

	size_t rlen = strlen(root);
	while (rlen > 1 && root[rlen - 1] == '/') {
		rlen--;
	}
	size_t hlen = strlen(hex);
	size_t need = rlen + 1u + 6u + 1u + 2u + 1u + 2u + 1u + hlen + 4u;
	if (need >= out_cap) return -1;
	char *d = out;
	memcpy(d, root, rlen);
	d += rlen;
	memcpy(d, "/sha512/", 8);
	d += 8;
	d[0] = hex[0];
	d[1] = hex[1];
	d[2] = '/';
	d[3] = hex[2];
	d[4] = hex[3];
	d[5] = '/';
	d += 6;
	memcpy(d, hex, hlen);
	d += hlen;
	memcpy(d, ".tgz", 5);
	return 0;
}

static int ensure_dir(const char *path) {
	if (mkdir(path, 0755) == 0) return 0;
	if (errno == EEXIST) {
		struct stat st;
		if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) return 0;
	}
	return -1;
}

static int ensure_cas_dirs(const char *root, const char hex[HW_CAS_HEX_LEN], char *dir_out, size_t dir_cap) {
	size_t rlen = strlen(root);
	while (rlen > 1 && root[rlen - 1] == '/') {
		rlen--;
	}
	char p[1024];
	if (rlen + 14u >= sizeof(p) || rlen + 14u >= dir_cap) return -1;
	memcpy(p, root, rlen);
	p[rlen] = '\0';
	if (ensure_dir(p) != 0) return -1;

	memcpy(p + rlen, "/sha512", 8);
	if (ensure_dir(p) != 0) return -1;

	p[rlen + 7] = '/';
	p[rlen + 8] = hex[0];
	p[rlen + 9] = hex[1];
	p[rlen + 10] = '\0';
	if (ensure_dir(p) != 0) return -1;

	p[rlen + 10] = '/';
	p[rlen + 11] = hex[2];
	p[rlen + 12] = hex[3];
	p[rlen + 13] = '\0';
	memcpy(dir_out, p, rlen + 14u);
	if (ensure_dir(dir_out) != 0) return -1;
	return 0;
}

static int write_all_fd(int fd, const uint8_t *data, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, data + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		off += (size_t)n;
	}
	return 0;
}

int hw_cas_write_atomic(const char *root, const uint8_t sha512[HW_SHA512_LEN], const uint8_t *data, size_t len,
                        char *out_path, size_t out_cap) {
	if (!root || root[0] == '\0' || !sha512) return -1;
	if (len > 0 && !data) return -1;

	char hex[HW_CAS_HEX_LEN];
	hw_cas_hex_sha512(sha512, hex);

	char dir[1024];
	if (ensure_cas_dirs(root, hex, dir, sizeof(dir)) != 0) return -1;

	size_t dlen = strlen(dir);
	size_t hlen = strlen(hex);
	char final_path[1200];
	if (dlen + 1u + hlen + 4u >= sizeof(final_path)) return -1;
	memcpy(final_path, dir, dlen);
	final_path[dlen] = '/';
	memcpy(final_path + dlen + 1u, hex, hlen);
	memcpy(final_path + dlen + 1u + hlen, ".tgz", 5);

	char tmp_path[1200];
	if (dlen + 6u + hlen + 7u >= sizeof(tmp_path)) return -1;
	memcpy(tmp_path, dir, dlen);
	memcpy(tmp_path + dlen, "/.tmp-", 6);
	memcpy(tmp_path + dlen + 6u, hex, hlen);
	memcpy(tmp_path + dlen + 6u + hlen, "-XXXXXX", 8);

	int fd = mkstemp(tmp_path);
	if (fd < 0) return -1;

	if (len > 0 && write_all_fd(fd, data, len) != 0) goto fail;
	if (fsync(fd) != 0) goto fail;
	if (close(fd) != 0) {
		fd = -1;
		goto fail;
	}
	fd = -1;

	if (rename(tmp_path, final_path) != 0) goto fail;

	if (out_path && out_cap > 0) {
		size_t flen = strlen(final_path);
		if (flen + 1 > out_cap) return -1;
		memcpy(out_path, final_path, flen + 1);
	}
	return 0;

fail:
	if (fd >= 0) close(fd);
	unlink(tmp_path);
	return -1;
}
