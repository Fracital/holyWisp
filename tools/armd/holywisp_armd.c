/*
 * tools/armd/holywisp_armd.c - Zero-root Android ARM64 streamed-FS accelerator daemon.
 *
 * Runs on Android (/data/local/tmp/holywisp-armd) as a static aarch64-linux-musl binary.
 * swerble is the single source of truth for build filesystems; this daemon maintains a local
 * content-addressed blob cache (CAS), hardlinks materialized workspaces, runs native ARM64
 * build/test/iDroid commands across all cores, streams stdout/stderr live, and returns only
 * changed output artifacts.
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
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>

typedef struct {
	char *path;
	uint32_t mode;
	uint64_t size;
	uint8_t sha256[32];
} manifest_entry;

static char g_root_dir[512] = "/data/local/tmp/holywisp-armd";
static uint8_t g_auth_key[128];
static size_t g_auth_key_len = 0;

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

static void rm_rf(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return;
	if (!S_ISDIR(st.st_mode)) {
		unlink(path);
		return;
	}
	DIR *d = opendir(path);
	if (!d) return;
	struct dirent *de;
	char child[1024];
	while ((de = readdir(d)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
		int n = snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
		if (n > 0 && (size_t)n < sizeof(child)) rm_rf(child);
	}
	closedir(d);
	rmdir(path);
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

static int copy_file_raw(const char *src, const char *dst, mode_t mode) {
	int in = open(src, O_RDONLY);
	if (in < 0) return -1;
	int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode ? mode : 0644);
	if (out < 0) {
		close(in);
		return -1;
	}
	uint8_t buf[65536];
	for (;;) {
		ssize_t n = read(in, buf, sizeof(buf));
		if (n < 0) {
			if (errno == EINTR) continue;
			close(in);
			close(out);
			return -1;
		}
		if (n == 0) break;
		if (armd_write_all(out, buf, (size_t)n) != 0) {
			close(in);
			close(out);
			return -1;
		}
	}
	close(in);
	close(out);
	return 0;
}

static void cas_path(const uint8_t sha[32], char *out, size_t cap) {
	char hex[65];
	armd_hex_encode(sha, hex);
	snprintf(out, cap, "%s/cas/%s", g_root_dir, hex);
}

static int cas_has(const uint8_t sha[32]) {
	char p[1024];
	cas_path(sha, p, sizeof(p));
	struct stat st;
	return (stat(p, &st) == 0 && S_ISREG(st.st_mode));
}

static int send_err(int fd, const char *msg) {
	size_t n = strlen(msg);
	return armd_send_frame(fd, ARMD_OP_ERR, msg, (uint32_t)n);
}

static void free_manifest(manifest_entry *entries, size_t count) {
	if (!entries) return;
	for (size_t i = 0; i < count; i++) free(entries[i].path);
	free(entries);
}

static const manifest_entry *find_manifest_entry(const manifest_entry *entries, size_t count, const char *rel) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(entries[i].path, rel) == 0) return &entries[i];
	}
	return NULL;
}

static int scan_and_send_artifacts(int fd, const char *base_dir, const char *rel_prefix,
                                   const manifest_entry *in_entries, size_t in_count, uint32_t *sent_count,
                                   uint64_t *sent_bytes) {
	char cur_dir[1024];
	if (rel_prefix[0])
		snprintf(cur_dir, sizeof(cur_dir), "%s/%s", base_dir, rel_prefix);
	else
		snprintf(cur_dir, sizeof(cur_dir), "%s", base_dir);

	DIR *d = opendir(cur_dir);
	if (!d) return 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
		char rel[1024], full[1024];
		if (rel_prefix[0])
			snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, de->d_name);
		else
			snprintf(rel, sizeof(rel), "%s", de->d_name);
		snprintf(full, sizeof(full), "%s/%s", base_dir, rel);

		struct stat st;
		if (lstat(full, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			if (scan_and_send_artifacts(fd, base_dir, rel, in_entries, in_count, sent_count, sent_bytes) != 0) {
				closedir(d);
				return -1;
			}
		} else if (S_ISREG(st.st_mode)) {
			uint8_t sha[32];
			uint64_t fsize = 0;
			if (hash_file_sha256(full, sha, &fsize) != 0) continue;
			const manifest_entry *orig = find_manifest_entry(in_entries, in_count, rel);
			if (orig && orig->size == fsize && memcmp(orig->sha256, sha, 32) == 0) continue;

			uint16_t plen = (uint16_t)strlen(rel);
			uint32_t hdr_payload_len = 2u + (uint32_t)plen + 4u + 8u + 32u;
			uint8_t *hdr = malloc(hdr_payload_len);
			if (!hdr) {
				closedir(d);
				return -1;
			}
			size_t off = 0;
			armd_put_be16(hdr + off, plen);
			off += 2;
			memcpy(hdr + off, rel, plen);
			off += plen;
			armd_put_be32(hdr + off, (uint32_t)(st.st_mode & 0777u));
			off += 4;
			armd_put_be64(hdr + off, fsize);
			off += 8;
			memcpy(hdr + off, sha, 32);
			off += 32;

			int rc = armd_send_frame(fd, ARMD_OP_ARTIFACT, hdr, hdr_payload_len);
			free(hdr);
			if (rc != 0) {
				closedir(d);
				return -1;
			}

			int rfd = open(full, O_RDONLY);
			if (rfd < 0) {
				closedir(d);
				return -1;
			}
			uint8_t *io = malloc(ARMD_IO_CHUNK);
			if (!io) {
				close(rfd);
				closedir(d);
				return -1;
			}
			uint64_t rem = fsize;
			while (rem > 0) {
				size_t chunk = rem > ARMD_IO_CHUNK ? ARMD_IO_CHUNK : (size_t)rem;
				ssize_t rn = read(rfd, io, chunk);
				if (rn < 0) {
					if (errno == EINTR) continue;
					free(io);
					close(rfd);
					closedir(d);
					return -1;
				}
				if (rn == 0) break;
				if (armd_write_all(fd, io, (size_t)rn) != 0) {
					free(io);
					close(rfd);
					closedir(d);
					return -1;
				}
				rem -= (uint64_t)rn;
			}
			free(io);
			close(rfd);
			(*sent_count)++;
			(*sent_bytes) += fsize;
		}
	}
	closedir(d);
	return 0;
}

static int random_bytes(uint8_t *out, size_t n) {
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0) return -1;
	int rc = armd_read_all(fd, out, n);
	close(fd);
	return rc;
}

static void handle_client(int fd) {
	int one = 1;
	(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	int sockbuf = 4 * 1024 * 1024;
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sockbuf, sizeof(sockbuf));
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sockbuf, sizeof(sockbuf));

	uint8_t nonce[ARMD_NONCE_LEN];
	if (random_bytes(nonce, sizeof(nonce)) != 0) return;
	if (armd_send_frame(fd, ARMD_OP_CHALLENGE, nonce, sizeof(nonce)) != 0) return;

	uint8_t op = 0;
	uint32_t flen = 0;
	if (armd_recv_hdr(fd, &op, &flen) != 0 || op != ARMD_OP_AUTH || flen != 32) {
		(void)send_err(fd, "auth frame required");
		return;
	}
	uint8_t client_mac[32], expected_mac[32];
	if (armd_read_all(fd, client_mac, 32) != 0) return;
	armd_compute_auth_mac(g_auth_key, g_auth_key_len, nonce, expected_mac);
	if (!armd_ct_eq32(client_mac, expected_mac)) {
		(void)send_err(fd, "auth failed");
		return;
	}

	long nproc = sysconf(_SC_NPROCESSORS_ONLN);
	if (nproc < 1) nproc = 1;
	char info[256];
	int infolen = snprintf(info, sizeof(info), "{\"ok\":true,\"nproc\":%ld,\"root\":\"%s\",\"reverseCasPort\":%d}",
	                       nproc, g_root_dir, ARMD_REVERSE_CAS_PORT);
	if (armd_send_frame(fd, ARMD_OP_AUTH_OK, info, (uint32_t)infolen) != 0) return;

	manifest_entry *entries = NULL;
	size_t entry_count = 0;
	char job_dir[768] = "";
	uint32_t cas_hits = 0, cas_misses = 0;

	uint8_t *io_buf = malloc(ARMD_IO_CHUNK);
	if (!io_buf) return;

	while (armd_recv_hdr(fd, &op, &flen) == 0) {
		if (op == ARMD_OP_MANIFEST) {
			if (flen > ARMD_MAX_CTRL_FRAME) {
				(void)send_err(fd, "manifest too large");
				break;
			}
			uint8_t *buf = malloc(flen ? flen : 1);
			if (!buf) break;
			if (flen > 0 && armd_read_all(fd, buf, flen) != 0) {
				free(buf);
				break;
			}
			free_manifest(entries, entry_count);
			entries = NULL;
			entry_count = 0;

			size_t off = 0;
			if (off + 8 > flen) {
				free(buf);
				(void)send_err(fd, "bad manifest header");
				break;
			}
			uint32_t jlen = armd_get_be32(buf + off);
			off += 4;
			if (jlen == 0 || jlen > 128 || off + jlen + 4 > flen) {
				free(buf);
				(void)send_err(fd, "bad job id");
				break;
			}
			char job_id[136];
			memcpy(job_id, buf + off, jlen);
			job_id[jlen] = '\0';
			off += jlen;
			if (!armd_safe_relpath(job_id)) {
				free(buf);
				(void)send_err(fd, "unsafe job id");
				break;
			}
			snprintf(job_dir, sizeof(job_dir), "%s/work/%s", g_root_dir, job_id);

			uint32_t nent = armd_get_be32(buf + off);
			off += 4;
			if (nent > 200000) {
				free(buf);
				(void)send_err(fd, "too many manifest entries");
				break;
			}
			entries = calloc(nent ? nent : 1, sizeof(manifest_entry));
			if (!entries) {
				free(buf);
				break;
			}
			int bad = 0;
			for (uint32_t i = 0; i < nent; i++) {
				if (off + 2 > flen) {
					bad = 1;
					break;
				}
				uint16_t plen = armd_get_be16(buf + off);
				off += 2;
				if (plen == 0 || off + plen + 4 + 8 + 32 > flen) {
					bad = 1;
					break;
				}
				entries[i].path = malloc((size_t)plen + 1);
				if (!entries[i].path) {
					bad = 1;
					break;
				}
				memcpy(entries[i].path, buf + off, plen);
				entries[i].path[plen] = '\0';
				off += plen;
				if (!armd_safe_relpath(entries[i].path)) {
					bad = 1;
					break;
				}
				entries[i].mode = armd_get_be32(buf + off);
				off += 4;
				entries[i].size = armd_get_be64(buf + off);
				off += 8;
				memcpy(entries[i].sha256, buf + off, 32);
				off += 32;
				entry_count = i + 1;
			}
			free(buf);
			if (bad) {
				(void)send_err(fd, "corrupt manifest");
				break;
			}

			/* Deduplicate missing hashes */
			uint8_t *missing = malloc((size_t)(entry_count ? entry_count : 1) * 32u + 4u);
			if (!missing) break;
			uint32_t nmiss = 0;
			cas_hits = 0;
			cas_misses = 0;
			for (size_t i = 0; i < entry_count; i++) {
				if (cas_has(entries[i].sha256)) {
					cas_hits++;
					continue;
				}
				int dup = 0;
				for (uint32_t k = 0; k < nmiss; k++) {
					if (memcmp(missing + 4 + (size_t)k * 32u, entries[i].sha256, 32) == 0) {
						dup = 1;
						break;
					}
				}
				if (!dup) {
					memcpy(missing + 4 + (size_t)nmiss * 32u, entries[i].sha256, 32);
					nmiss++;
				}
				cas_misses++;
			}
			armd_put_be32(missing, nmiss);
			int rc = armd_send_frame(fd, ARMD_OP_NEED_BLOBS, missing, 4u + nmiss * 32u);
			free(missing);
			if (rc != 0) break;
		} else if (op == ARMD_OP_BLOB_PUT) {
			if (flen != 40) {
				(void)send_err(fd, "bad blob header");
				break;
			}
			uint8_t bhdr[40];
			if (armd_read_all(fd, bhdr, 40) != 0) break;
			const uint8_t *expected_sha = bhdr;
			uint64_t bsize = armd_get_be64(bhdr + 32);

			char tmp_path[1024], dst_path[1024];
			cas_path(expected_sha, dst_path, sizeof(dst_path));
			snprintf(tmp_path, sizeof(tmp_path), "%s/cas/.tmp.%ld.%llu", g_root_dir, (long)getpid(),
			         (unsigned long long)bsize);
			int wfd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
			if (wfd < 0) {
				(void)send_err(fd, "cas open failed");
				break;
			}
			hw_sha256_ctx sctx;
			hw_sha256_init(&sctx);
			uint64_t rem = bsize;
			int io_err = 0;
			while (rem > 0) {
				size_t chunk = rem > ARMD_IO_CHUNK ? ARMD_IO_CHUNK : (size_t)rem;
				if (armd_read_all(fd, io_buf, chunk) != 0) {
					io_err = 1;
					break;
				}
				hw_sha256_update(&sctx, io_buf, chunk);
				if (armd_write_all(wfd, io_buf, chunk) != 0) {
					io_err = 1;
					break;
				}
				rem -= chunk;
			}
			close(wfd);
			if (io_err) {
				unlink(tmp_path);
				break;
			}
			uint8_t actual_sha[32];
			hw_sha256_final(&sctx, actual_sha);
			if (memcmp(actual_sha, expected_sha, 32) != 0) {
				unlink(tmp_path);
				(void)send_err(fd, "blob sha256 mismatch");
				break;
			}
			if (rename(tmp_path, dst_path) != 0) {
				unlink(tmp_path);
				(void)send_err(fd, "cas rename failed");
				break;
			}
		} else if (op == ARMD_OP_SYNC_DONE) {
			if (flen > 0) {
				uint8_t *skip = malloc(flen);
				if (skip) {
					(void)armd_read_all(fd, skip, flen);
					free(skip);
				}
			}
			if (!job_dir[0]) {
				(void)send_err(fd, "no manifest");
				break;
			}
			rm_rf(job_dir);
			if (mkdir_p(job_dir) != 0) {
				(void)send_err(fd, "mkdir job_dir failed");
				break;
			}
			int mat_err = 0;
			for (size_t i = 0; i < entry_count; i++) {
				char src[1024], dst[1024];
				cas_path(entries[i].sha256, src, sizeof(src));
				snprintf(dst, sizeof(dst), "%s/%s", job_dir, entries[i].path);
				if (ensure_parent_dirs(dst) != 0) {
					mat_err = 1;
					break;
				}
				unlink(dst);
				/* Hardlink from CAS for zero-copy instant materialization; fallback to copy. */
				if (link(src, dst) != 0) {
					if (copy_file_raw(src, dst, (mode_t)(entries[i].mode & 0777u)) != 0) {
						mat_err = 1;
						break;
					}
				} else if (entries[i].mode & 0111u) {
					(void)chmod(dst, (mode_t)(entries[i].mode & 0777u));
				}
			}
			if (mat_err) {
				(void)send_err(fd, "materialize failed");
				break;
			}
			uint8_t ok[12];
			armd_put_be32(ok, (uint32_t)entry_count);
			armd_put_be32(ok + 4, cas_hits);
			armd_put_be32(ok + 8, cas_misses);
			if (armd_send_frame(fd, ARMD_OP_SYNC_OK, ok, sizeof(ok)) != 0) break;
		} else if (op == ARMD_OP_EXEC) {
			if (flen < 12 || flen > ARMD_MAX_CTRL_FRAME) {
				(void)send_err(fd, "bad exec frame");
				break;
			}
			uint8_t *ebuf = malloc(flen + 1);
			if (!ebuf) break;
			if (armd_read_all(fd, ebuf, flen) != 0) {
				free(ebuf);
				break;
			}
			uint32_t cmd_len = armd_get_be32(ebuf + 8);
			if (12u + cmd_len > flen) {
				free(ebuf);
				(void)send_err(fd, "bad exec cmd_len");
				break;
			}
			char *cmd = malloc((size_t)cmd_len + 1);
			if (!cmd) {
				free(ebuf);
				break;
			}
			memcpy(cmd, ebuf + 12, cmd_len);
			cmd[cmd_len] = '\0';
			free(ebuf);

			int out_p[2], err_p[2];
			if (pipe(out_p) != 0 || pipe(err_p) != 0) {
				free(cmd);
				(void)send_err(fd, "pipe failed");
				break;
			}
			struct timespec t0, t1;
			clock_gettime(CLOCK_MONOTONIC, &t0);

			pid_t pid = fork();
			if (pid == 0) {
				dup2(out_p[1], STDOUT_FILENO);
				dup2(err_p[1], STDERR_FILENO);
				close(out_p[0]);
				close(out_p[1]);
				close(err_p[0]);
				close(err_p[1]);
				if (job_dir[0]) (void)chdir(job_dir);
				setenv("HW_ARMD_CAS_PULL", "127.0.0.1:9478", 1);
				char jstr[16];
				snprintf(jstr, sizeof(jstr), "%ld", nproc);
				setenv("HW_ARMD_JOBS", jstr, 1);
				const char *sh = (access("/system/bin/sh", X_OK) == 0) ? "/system/bin/sh" : "/bin/sh";
				execl(sh, sh, "-c", cmd, (char *)NULL);
				_exit(127);
			}
			free(cmd);
			close(out_p[1]);
			close(err_p[1]);

			struct pollfd pfds[2];
			pfds[0].fd = out_p[0];
			pfds[0].events = POLLIN;
			pfds[1].fd = err_p[0];
			pfds[1].events = POLLIN;
			int open_cnt = 2;
			while (open_cnt > 0) {
				int pr = poll(pfds, 2, -1);
				if (pr < 0) {
					if (errno == EINTR) continue;
					break;
				}
				for (int i = 0; i < 2; i++) {
					if (pfds[i].fd < 0) continue;
					if (pfds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
						ssize_t rn = read(pfds[i].fd, io_buf, 65536);
						if (rn > 0) {
							(void)armd_send_frame(fd, i == 0 ? ARMD_OP_STDOUT : ARMD_OP_STDERR, io_buf, (uint32_t)rn);
						} else {
							close(pfds[i].fd);
							pfds[i].fd = -1;
							open_cnt--;
						}
					}
				}
			}
			int status = 0;
			while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
			int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
			clock_gettime(CLOCK_MONOTONIC, &t1);
			uint64_t exec_ms =
			    (uint64_t)((t1.tv_sec - t0.tv_sec) * 1000LL + (t1.tv_nsec - t0.tv_nsec) / 1000000LL);

			uint32_t art_cnt = 0;
			uint64_t art_bytes = 0;
			if (job_dir[0]) {
				(void)scan_and_send_artifacts(fd, job_dir, "", entries, entry_count, &art_cnt, &art_bytes);
			}

			uint8_t ex[24];
			armd_put_be32(ex, (uint32_t)exit_code);
			armd_put_be64(ex + 4, exec_ms);
			armd_put_be32(ex + 12, art_cnt);
			armd_put_be64(ex + 16, art_bytes);
			if (armd_send_frame(fd, ARMD_OP_EXIT, ex, sizeof(ex)) != 0) break;
		} else {
			(void)send_err(fd, "unknown op");
			break;
		}
	}

	free(io_buf);
	free_manifest(entries, entry_count);
}

static int load_key_file(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	size_t n = fread(g_auth_key, 1, sizeof(g_auth_key), f);
	fclose(f);
	while (n > 0 && (g_auth_key[n - 1] == '\n' || g_auth_key[n - 1] == '\r')) n--;
	if (n < 16) return -1;
	g_auth_key_len = n;
	return 0;
}

int main(int argc, char **argv) {
	int port = ARMD_DEFAULT_PORT;
	const char *key_file = NULL;
	for (int i = 1; i < argc; i++) {
		if ((strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--port") == 0) && i + 1 < argc) {
			port = atoi(argv[++i]);
		} else if ((strcmp(argv[i], "-r") == 0 || strcmp(argv[i], "--root") == 0) && i + 1 < argc) {
			snprintf(g_root_dir, sizeof(g_root_dir), "%s", argv[++i]);
		} else if ((strcmp(argv[i], "-k") == 0 || strcmp(argv[i], "--key-file") == 0) && i + 1 < argc) {
			key_file = argv[++i];
		}
	}

	if (key_file) {
		if (load_key_file(key_file) != 0) {
			fprintf(stderr, "holywisp-armd: failed to load key file (min 16 bytes)\n");
			return 1;
		}
	} else {
		const char *env_key = getenv("HOLYWISP_ARMD_KEY");
		if (!env_key || strlen(env_key) < 16 || strlen(env_key) > sizeof(g_auth_key)) {
			fprintf(stderr, "holywisp-armd: set --key-file or HOLYWISP_ARMD_KEY (min 16 bytes)\n");
			return 1;
		}
		g_auth_key_len = strlen(env_key);
		memcpy(g_auth_key, env_key, g_auth_key_len);
	}

	char cas_dir[600], work_dir[600];
	snprintf(cas_dir, sizeof(cas_dir), "%s/cas", g_root_dir);
	snprintf(work_dir, sizeof(work_dir), "%s/work", g_root_dir);
	if (mkdir_p(cas_dir) != 0 || mkdir_p(work_dir) != 0) {
		fprintf(stderr, "holywisp-armd: failed to create %s\n", g_root_dir);
		return 1;
	}

	signal(SIGPIPE, SIG_IGN);
	signal(SIGCHLD, SIG_IGN);

	int sfd = socket(AF_INET, SOCK_STREAM, 0);
	if (sfd < 0) {
		perror("socket");
		return 1;
	}
	int yes = 1;
	(void)setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((uint16_t)port);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		perror("bind");
		close(sfd);
		return 1;
	}
	if (listen(sfd, 16) != 0) {
		perror("listen");
		close(sfd);
		return 1;
	}

	fprintf(stderr, "holywisp-armd: listening on 127.0.0.1:%d root=%s nproc=%ld\n", port, g_root_dir,
	        sysconf(_SC_NPROCESSORS_ONLN));
	fflush(stderr);

	for (;;) {
		int cfd = accept(sfd, NULL, NULL);
		if (cfd < 0) {
			if (errno == EINTR) continue;
			break;
		}
		pid_t cpid = fork();
		if (cpid == 0) {
			close(sfd);
			handle_client(cfd);
			close(cfd);
			_exit(0);
		}
		close(cfd);
	}
	close(sfd);
	return 0;
}
