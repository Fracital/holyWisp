/*
 * tools/armd/holywisp_armctl.c - Host client for holywisp-armd (swerble -> S22 Ultra over USB 3.0).
 *
 * Scans a local source directory, computes SHA-256 manifest, authenticates with HMAC-SHA256,
 * streams only missing blobs in one pipelined TCP stream, executes an ARM64 command on the phone,
 * streams stdout/stderr live, writes back only changed artifacts, and reports exact timing + MB/s.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "armd_proto.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>

typedef struct {
	char *rel;
	char *full;
	uint32_t mode;
	uint64_t size;
	uint8_t sha256[32];
} local_file;

typedef struct {
	local_file *items;
	size_t count;
	size_t cap;
	uint64_t total_bytes;
} file_list;

static double now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static int mkdir_p(const char *path) {
	char tmp[1024];
	size_t len = strlen(path);
	if (len == 0 || len >= sizeof(tmp)) return -1;
	memcpy(tmp, path, len + 1);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int ensure_parent_dirs(const char *filepath) {
	char tmp[1024];
	size_t len = strlen(filepath);
	if (len >= sizeof(tmp)) return -1;
	memcpy(tmp, filepath, len + 1);
	char *slash = strrchr(tmp, '/');
	if (!slash || slash == tmp) return 0;
	*slash = '\0';
	return mkdir_p(tmp);
}

static int hash_file_sha256(const char *path, uint8_t out[32], uint64_t *size_out) {
	int fd = open(path, O_RDONLY);
	if (fd < 0) return -1;
	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	uint8_t buf[65536];
	uint64_t total = 0;
	for (;;) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		if (n == 0) break;
		hw_sha256_update(&ctx, buf, (size_t)n);
		total += (uint64_t)n;
	}
	close(fd);
	hw_sha256_final(&ctx, out);
	if (size_out) *size_out = total;
	return 0;
}

static int scan_tree(const char *base_dir, const char *rel_prefix, file_list *fl) {
	char cur_dir[1024];
	if (rel_prefix[0])
		snprintf(cur_dir, sizeof(cur_dir), "%s/%s", base_dir, rel_prefix);
	else
		snprintf(cur_dir, sizeof(cur_dir), "%s", base_dir);

	DIR *d = opendir(cur_dir);
	if (!d) return -1;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
		if (strcmp(de->d_name, ".git") == 0) continue;
		char rel[1024], full[2048];
		if (rel_prefix[0]) {
			if (snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, de->d_name) >= (int)sizeof(rel)) continue;
		} else {
			if (snprintf(rel, sizeof(rel), "%s", de->d_name) >= (int)sizeof(rel)) continue;
		}
		if (snprintf(full, sizeof(full), "%s/%s", base_dir, rel) >= (int)sizeof(full)) continue;

		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			if (scan_tree(base_dir, rel, fl) != 0) {
				closedir(d);
				return -1;
			}
		} else if (S_ISREG(st.st_mode)) {
			uint8_t sha[32];
			uint64_t fsize = 0;
			if (hash_file_sha256(full, sha, &fsize) != 0) continue;
			if (fl->count == fl->cap) {
				size_t ncap = fl->cap ? fl->cap * 2 : 64;
				local_file *ni = realloc(fl->items, ncap * sizeof(local_file));
				if (!ni) {
					closedir(d);
					return -1;
				}
				fl->items = ni;
				fl->cap = ncap;
			}
			local_file *it = &fl->items[fl->count++];
			it->rel = strdup(rel);
			it->full = strdup(full);
			it->mode = (uint32_t)(st.st_mode & 0777u);
			it->size = fsize;
			memcpy(it->sha256, sha, 32);
			fl->total_bytes += fsize;
		}
	}
	closedir(d);
	return 0;
}

static const local_file *find_by_hash(const file_list *fl, const uint8_t sha[32]) {
	for (size_t i = 0; i < fl->count; i++) {
		if (memcmp(fl->items[i].sha256, sha, 32) == 0) return &fl->items[i];
	}
	return NULL;
}

static int load_key_file(const char *path, uint8_t *out, size_t cap, size_t *len_out) {
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	size_t n = fread(out, 1, cap, f);
	fclose(f);
	while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) n--;
	if (n < 16) return -1;
	*len_out = n;
	return 0;
}

int main(int argc, char **argv) {
	const char *host = "127.0.0.1";
	int port = ARMD_DEFAULT_PORT;
	const char *key_file = NULL;
	const char *src_dir = NULL;
	const char *out_dir = NULL;
	const char *job_id = "default";
	const char *cmd = "uname -a";

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--host") == 0 && i + 1 < argc)
			host = argv[++i];
		else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc)
			port = atoi(argv[++i]);
		else if (strcmp(argv[i], "--key-file") == 0 && i + 1 < argc)
			key_file = argv[++i];
		else if (strcmp(argv[i], "--src") == 0 && i + 1 < argc)
			src_dir = argv[++i];
		else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
			out_dir = argv[++i];
		else if (strcmp(argv[i], "--job") == 0 && i + 1 < argc)
			job_id = argv[++i];
		else if (strcmp(argv[i], "--cmd") == 0 && i + 1 < argc)
			cmd = argv[++i];
	}

	if (!src_dir) {
		fprintf(stderr, "usage: holywisp-armctl --src <dir> [--out <dir>] [--job <id>] --cmd <shell> [--key-file <p>]\n");
		return 2;
	}
	if (!out_dir) out_dir = src_dir;

	uint8_t key[128];
	size_t key_len = 0;
	if (key_file) {
		if (load_key_file(key_file, key, sizeof(key), &key_len) != 0) {
			fprintf(stderr, "holywisp-armctl: bad key file\n");
			return 2;
		}
	} else {
		const char *ek = getenv("HOLYWISP_ARMD_KEY");
		if (!ek || strlen(ek) < 16 || strlen(ek) > sizeof(key)) {
			fprintf(stderr, "holywisp-armctl: set --key-file or HOLYWISP_ARMD_KEY\n");
			return 2;
		}
		key_len = strlen(ek);
		memcpy(key, ek, key_len);
	}

	double t_start = now_ms();
	file_list fl;
	memset(&fl, 0, sizeof(fl));
	if (scan_tree(src_dir, "", &fl) != 0) {
		fprintf(stderr, "holywisp-armctl: failed to scan %s\n", src_dir);
		return 1;
	}
	double t_scanned = now_ms();

	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		perror("socket");
		return 1;
	}
	int one = 1;
	(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	int sockbuf = 4 * 1024 * 1024;
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sockbuf, sizeof(sockbuf));
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sockbuf, sizeof(sockbuf));

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((uint16_t)port);
	if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
		fprintf(stderr, "holywisp-armctl: invalid host %s\n", host);
		return 1;
	}
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		perror("connect");
		return 1;
	}

	/* 1. Challenge / HMAC-SHA256 Auth */
	uint8_t op = 0;
	uint32_t flen = 0;
	if (armd_recv_hdr(fd, &op, &flen) != 0 || op != ARMD_OP_CHALLENGE || flen != ARMD_NONCE_LEN) {
		fprintf(stderr, "holywisp-armctl: expected challenge\n");
		return 1;
	}
	uint8_t nonce[ARMD_NONCE_LEN], mac[32];
	if (armd_read_all(fd, nonce, sizeof(nonce)) != 0) return 1;
	armd_compute_auth_mac(key, key_len, nonce, mac);
	if (armd_send_frame(fd, ARMD_OP_AUTH, mac, sizeof(mac)) != 0) return 1;

	if (armd_recv_hdr(fd, &op, &flen) != 0 || op != ARMD_OP_AUTH_OK || flen > 4096) {
		fprintf(stderr, "holywisp-armctl: auth rejected (op=0x%02x)\n", op);
		return 1;
	}
	char auth_info[4097];
	if (flen > 0 && armd_read_all(fd, auth_info, flen) != 0) return 1;
	auth_info[flen] = '\0';
	double t_authed = now_ms();

	/* 2. Send Manifest */
	size_t jlen = strlen(job_id);
	size_t mlen = 4 + jlen + 4;
	for (size_t i = 0; i < fl.count; i++) mlen += 2 + strlen(fl.items[i].rel) + 4 + 8 + 32;
	uint8_t *mbuf = malloc(mlen);
	if (!mbuf) return 1;
	size_t off = 0;
	armd_put_be32(mbuf + off, (uint32_t)jlen);
	off += 4;
	memcpy(mbuf + off, job_id, jlen);
	off += jlen;
	armd_put_be32(mbuf + off, (uint32_t)fl.count);
	off += 4;
	for (size_t i = 0; i < fl.count; i++) {
		uint16_t plen = (uint16_t)strlen(fl.items[i].rel);
		armd_put_be16(mbuf + off, plen);
		off += 2;
		memcpy(mbuf + off, fl.items[i].rel, plen);
		off += plen;
		armd_put_be32(mbuf + off, fl.items[i].mode);
		off += 4;
		armd_put_be64(mbuf + off, fl.items[i].size);
		off += 8;
		memcpy(mbuf + off, fl.items[i].sha256, 32);
		off += 32;
	}
	if (armd_send_frame(fd, ARMD_OP_MANIFEST, mbuf, (uint32_t)mlen) != 0) return 1;
	free(mbuf);

	if (armd_recv_hdr(fd, &op, &flen) != 0 || op != ARMD_OP_NEED_BLOBS || flen < 4) {
		fprintf(stderr, "holywisp-armctl: expected NEED_BLOBS\n");
		return 1;
	}
	uint8_t *nbuf = malloc(flen);
	if (!nbuf || armd_read_all(fd, nbuf, flen) != 0) return 1;
	uint32_t nmiss = armd_get_be32(nbuf);

	/* 3. Pipeline ONLY missing blobs */
	double t_tx_start = now_ms();
	uint64_t tx_bytes = 0;
	uint8_t *io = malloc(ARMD_IO_CHUNK);
	if (!io) return 1;
	for (uint32_t i = 0; i < nmiss; i++) {
		const uint8_t *h = nbuf + 4 + (size_t)i * 32u;
		const local_file *lf = find_by_hash(&fl, h);
		if (!lf) {
			fprintf(stderr, "holywisp-armctl: missing hash not found locally\n");
			return 1;
		}
		uint8_t bhdr[40];
		memcpy(bhdr, lf->sha256, 32);
		armd_put_be64(bhdr + 32, lf->size);
		if (armd_send_frame(fd, ARMD_OP_BLOB_PUT, bhdr, 40) != 0) return 1;
		int rfd = open(lf->full, O_RDONLY);
		if (rfd < 0) return 1;
		uint64_t rem = lf->size;
		while (rem > 0) {
			size_t chunk = rem > ARMD_IO_CHUNK ? ARMD_IO_CHUNK : (size_t)rem;
			ssize_t rn = read(rfd, io, chunk);
			if (rn < 0) {
				if (errno == EINTR) continue;
				close(rfd);
				return 1;
			}
			if (rn == 0) break;
			if (armd_write_all(fd, io, (size_t)rn) != 0) {
				close(rfd);
				return 1;
			}
			rem -= (uint64_t)rn;
			tx_bytes += (uint64_t)rn;
		}
		close(rfd);
	}
	free(nbuf);
	if (armd_send_frame(fd, ARMD_OP_SYNC_DONE, NULL, 0) != 0) return 1;

	if (armd_recv_hdr(fd, &op, &flen) != 0 || op != ARMD_OP_SYNC_OK || flen != 12) {
		fprintf(stderr, "holywisp-armctl: sync failed (op=0x%02x)\n", op);
		return 1;
	}
	uint8_t sok[12];
	if (armd_read_all(fd, sok, 12) != 0) return 1;
	uint32_t total_files = armd_get_be32(sok);
	uint32_t cas_hits = armd_get_be32(sok + 4);
	uint32_t cas_misses = armd_get_be32(sok + 8);
	double t_tx_end = now_ms();

	/* 4. Execute command & stream output + changed artifacts */
	uint32_t clen = (uint32_t)strlen(cmd);
	uint8_t *ebuf = malloc(12u + clen);
	if (!ebuf) return 1;
	armd_put_be32(ebuf, 0);
	armd_put_be32(ebuf + 4, 0);
	armd_put_be32(ebuf + 8, clen);
	memcpy(ebuf + 12, cmd, clen);
	if (armd_send_frame(fd, ARMD_OP_EXEC, ebuf, 12u + clen) != 0) return 1;
	free(ebuf);

	int exit_code = -1;
	uint64_t remote_exec_ms = 0;
	uint32_t art_cnt = 0;
	uint64_t art_bytes = 0;
	double t_art_start = 0.0;

	while (armd_recv_hdr(fd, &op, &flen) == 0) {
		if (op == ARMD_OP_STDOUT || op == ARMD_OP_STDERR) {
			uint32_t rem = flen;
			while (rem > 0) {
				size_t chunk = rem > ARMD_IO_CHUNK ? ARMD_IO_CHUNK : (size_t)rem;
				if (armd_read_all(fd, io, chunk) != 0) return 1;
				fwrite(io, 1, chunk, op == ARMD_OP_STDOUT ? stdout : stderr);
				rem -= (uint32_t)chunk;
			}
			fflush(op == ARMD_OP_STDOUT ? stdout : stderr);
		} else if (op == ARMD_OP_ARTIFACT) {
			if (t_art_start == 0.0) t_art_start = now_ms();
			uint8_t *ahdr = malloc(flen);
			if (!ahdr || armd_read_all(fd, ahdr, flen) != 0) return 1;
			uint16_t plen = armd_get_be16(ahdr);
			char rel[1024];
			memcpy(rel, ahdr + 2, plen);
			rel[plen] = '\0';
			uint32_t mode = armd_get_be32(ahdr + 2 + plen);
			uint64_t fsize = armd_get_be64(ahdr + 2 + plen + 4);
			uint8_t expected_sha[32];
			memcpy(expected_sha, ahdr + 2 + plen + 12, 32);
			free(ahdr);

			if (!armd_safe_relpath(rel)) {
				fprintf(stderr, "holywisp-armctl: unsafe artifact path %s\n", rel);
				return 1;
			}
			char dst[2048];
			if (snprintf(dst, sizeof(dst), "%s/%s", out_dir, rel) >= (int)sizeof(dst)) return 1;
			if (ensure_parent_dirs(dst) != 0) return 1;
			int wfd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, (mode_t)(mode ? mode : 0644));
			if (wfd < 0) return 1;
			hw_sha256_ctx sctx;
			hw_sha256_init(&sctx);
			uint64_t rem = fsize;
			while (rem > 0) {
				size_t chunk = rem > ARMD_IO_CHUNK ? ARMD_IO_CHUNK : (size_t)rem;
				if (armd_read_all(fd, io, chunk) != 0) {
					close(wfd);
					return 1;
				}
				hw_sha256_update(&sctx, io, chunk);
				if (armd_write_all(wfd, io, chunk) != 0) {
					close(wfd);
					return 1;
				}
				rem -= chunk;
			}
			close(wfd);
			uint8_t actual_sha[32];
			hw_sha256_final(&sctx, actual_sha);
			if (memcmp(actual_sha, expected_sha, 32) != 0) {
				fprintf(stderr, "holywisp-armctl: artifact sha256 mismatch for %s\n", rel);
				return 1;
			}
		} else if (op == ARMD_OP_EXIT) {
			uint8_t ex[24];
			if (flen != 24 || armd_read_all(fd, ex, 24) != 0) return 1;
			exit_code = (int)(int32_t)armd_get_be32(ex);
			remote_exec_ms = armd_get_be64(ex + 4);
			art_cnt = armd_get_be32(ex + 12);
			art_bytes = armd_get_be64(ex + 16);
			break;
		} else if (op == ARMD_OP_ERR) {
			char emsg[512];
			uint32_t n = flen < sizeof(emsg) - 1 ? flen : (uint32_t)(sizeof(emsg) - 1);
			if (n > 0) (void)armd_read_all(fd, emsg, n);
			emsg[n] = '\0';
			fprintf(stderr, "holywisp-armctl: remote error: %s\n", emsg);
			return 1;
		}
	}

	double t_end = now_ms();
	double tx_ms = t_tx_end - t_tx_start;
	double tx_mbps = (tx_ms > 0.0) ? ((double)tx_bytes / (1024.0 * 1024.0)) / (tx_ms / 1000.0) : 0.0;
	double art_ms = (t_art_start > 0.0) ? (t_end - t_art_start) : 0.0;
	double art_mbps = (art_ms > 0.0) ? ((double)art_bytes / (1024.0 * 1024.0)) / (art_ms / 1000.0) : 0.0;

	fprintf(stderr,
	        "[holywisp-armctl] node=%s exit=%d files=%u (cas_hits=%u cas_misses=%u) "
	        "tx_bytes=%llu tx_ms=%.1f tx_MBps=%.1f "
	        "exec_ms=%llu art_files=%u art_bytes=%llu art_ms=%.1f art_MBps=%.1f "
	        "scan_ms=%.1f auth_ms=%.1f total_ms=%.1f\n",
	        auth_info, exit_code, total_files, cas_hits, cas_misses, (unsigned long long)tx_bytes, tx_ms, tx_mbps,
	        (unsigned long long)remote_exec_ms, art_cnt, (unsigned long long)art_bytes, art_ms, art_mbps,
	        t_scanned - t_start, t_authed - t_scanned, t_end - t_start);

	free(io);
	close(fd);
	return exit_code;
}
