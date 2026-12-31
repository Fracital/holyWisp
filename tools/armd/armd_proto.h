/*
 * tools/armd/armd_proto.h - Wire protocol for holywisp-armd (Android ARM64 streamed-FS accelerator).
 *
 * Pure C11, zero external dependencies. Reuses holyWisp's hw_sha256 / hw_hmac_sha256.
 * Transport: TCP loopback (default 127.0.0.1:9477 over `adb forward tcp:9477 tcp:9477`,
 * with reverse CAS pull channel on 127.0.0.1:9478 via `adb reverse tcp:9478 tcp:9478`).
 */
#ifndef HOLYWISP_ARMD_PROTO_H
#define HOLYWISP_ARMD_PROTO_H

#include "holywisp/sha256.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define ARMD_DEFAULT_PORT      9477
#define ARMD_REVERSE_CAS_PORT  9478
#define ARMD_AUTH_DOMAIN       "holywisp-armd-v1"
#define ARMD_NONCE_LEN         32
#define ARMD_MAX_CTRL_FRAME    (16u * 1024u * 1024u)
#define ARMD_IO_CHUNK          (256u * 1024u)

/* Frame opcodes: [uint8_t op][uint32_t be_len][payload] */
#define ARMD_OP_CHALLENGE      0x01
#define ARMD_OP_AUTH           0x02
#define ARMD_OP_AUTH_OK        0x03
#define ARMD_OP_MANIFEST       0x10
#define ARMD_OP_NEED_BLOBS     0x11
#define ARMD_OP_BLOB_PUT       0x12 /* payload: [32 sha256][8 be_size], followed by raw size bytes */
#define ARMD_OP_SYNC_DONE      0x13
#define ARMD_OP_SYNC_OK        0x14
#define ARMD_OP_EXEC           0x20
#define ARMD_OP_STDOUT         0x21
#define ARMD_OP_STDERR         0x22
#define ARMD_OP_ARTIFACT       0x23 /* payload: [2 path_len][path][4 mode][8 be_size][32 sha256], then raw size bytes */
#define ARMD_OP_EXIT           0x24
#define ARMD_OP_ERR            0xFF

static inline void armd_put_be16(uint8_t *p, uint16_t v) {
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)(v & 0xFFu);
}

static inline uint16_t armd_get_be16(const uint8_t *p) {
	return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline void armd_put_be32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)((v >> 16) & 0xFFu);
	p[2] = (uint8_t)((v >> 8) & 0xFFu);
	p[3] = (uint8_t)(v & 0xFFu);
}

static inline uint32_t armd_get_be32(const uint8_t *p) {
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void armd_put_be64(uint8_t *p, uint64_t v) {
	armd_put_be32(p, (uint32_t)(v >> 32));
	armd_put_be32(p + 4, (uint32_t)(v & 0xFFFFFFFFu));
}

static inline uint64_t armd_get_be64(const uint8_t *p) {
	return ((uint64_t)armd_get_be32(p) << 32) | (uint64_t)armd_get_be32(p + 4);
}

static inline void armd_hex_encode(const uint8_t hash[32], char out[65]) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < 32; i++) {
		out[i * 2] = hex[(hash[i] >> 4) & 0x0Fu];
		out[i * 2 + 1] = hex[hash[i] & 0x0Fu];
	}
	out[64] = '\0';
}

static inline int armd_ct_eq32(const uint8_t a[32], const uint8_t b[32]) {
	uint8_t diff = 0;
	for (size_t i = 0; i < 32; i++) diff |= (uint8_t)(a[i] ^ b[i]);
	return diff == 0;
}

static inline void armd_compute_auth_mac(const uint8_t *key, size_t key_len, const uint8_t nonce[ARMD_NONCE_LEN],
                                         uint8_t mac_out[32]) {
	uint8_t msg[sizeof(ARMD_AUTH_DOMAIN) - 1 + ARMD_NONCE_LEN];
	memcpy(msg, ARMD_AUTH_DOMAIN, sizeof(ARMD_AUTH_DOMAIN) - 1);
	memcpy(msg + sizeof(ARMD_AUTH_DOMAIN) - 1, nonce, ARMD_NONCE_LEN);
	hw_hmac_sha256(key, key_len, msg, sizeof(msg), mac_out);
}

static inline int armd_write_all(int fd, const void *buf, size_t len) {
	const uint8_t *p = (const uint8_t *)buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, p + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (n == 0) return -1;
		off += (size_t)n;
	}
	return 0;
}

static inline int armd_read_all(int fd, void *buf, size_t len) {
	uint8_t *p = (uint8_t *)buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = read(fd, p + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (n == 0) return -1;
		off += (size_t)n;
	}
	return 0;
}

static inline int armd_send_hdr(int fd, uint8_t op, uint32_t len) {
	uint8_t hdr[5];
	hdr[0] = op;
	armd_put_be32(hdr + 1, len);
	return armd_write_all(fd, hdr, sizeof(hdr));
}

static inline int armd_send_frame(int fd, uint8_t op, const void *payload, uint32_t len) {
	if (armd_send_hdr(fd, op, len) != 0) return -1;
	if (len > 0 && armd_write_all(fd, payload, len) != 0) return -1;
	return 0;
}

static inline int armd_recv_hdr(int fd, uint8_t *op, uint32_t *len) {
	uint8_t hdr[5];
	if (armd_read_all(fd, hdr, sizeof(hdr)) != 0) return -1;
	*op = hdr[0];
	*len = armd_get_be32(hdr + 1);
	return 0;
}

static inline int armd_safe_relpath(const char *path) {
	if (!path || path[0] == '\0' || path[0] == '/') return 0;
	const char *p = path;
	while (*p) {
		if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\0')) return 0;
		while (*p && *p != '/') p++;
		if (*p == '/') p++;
	}
	return 1;
}

#endif
