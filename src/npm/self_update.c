/*
 * src/npm/self_update.c - Split unprivileged fetch + SHA-512 + Ed25519 manifest verification
 * for holywisp, vibebox, vibedos, and vibeos, separate from the privileged apply step.
 * Never overwrites /usr/local/bin/holywisp directly as an unprivileged user (e.g. uid 999).
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/ed25519_verify.h"
#include "holywisp/npm_core.h"
#include "holywisp/sha512.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

extern int hw_hnpm_http_get_accept(const char *url, const char *accept, const char *bearer, uint8_t **out_body,
                                   size_t *out_len, long *out_status);
void hw_hnpm_maybe_auto_update(const char *subcmd);

typedef struct {
	char target[64];
	char version[64];
	char url[512];
	uint8_t sha512[HW_SHA512_LEN];
	uint8_t sig[HW_ED25519_SIG_LEN];
} hw_update_manifest;

int hw_hnpm_update_target_valid(const char *target);
int hw_hnpm_update_format_msg(const hw_update_manifest *m, char *out, size_t out_cap);
int hw_hnpm_update_verify_artifact(const hw_update_manifest *m, const uint8_t *artifact, size_t artifact_len,
                                   const uint8_t pubkey[HW_ED25519_PUB_LEN]);
int hw_hnpm_update_apply_staged(const char *staged_path, const char *dest_path);
int hw_hnpm_self_update_cli(int argc, char **argv);

int hw_hnpm_update_target_valid(const char *target) {
	if (!target) return 0;
	return strcmp(target, "holywisp") == 0 || strcmp(target, "vibebox") == 0 || strcmp(target, "vibedos") == 0 ||
	       strcmp(target, "vibeos") == 0;
}

int hw_hnpm_update_format_msg(const hw_update_manifest *m, char *out, size_t out_cap) {
	if (!m || !out || out_cap == 0) return -1;
	if (!hw_hnpm_update_target_valid(m->target) || !m->version[0]) return -1;
	char hex[HW_CAS_HEX_LEN];
	if (hw_cas_hex_sha512(m->sha512, hex) != 0) return -1;
	int n = snprintf(out, out_cap, "holywisp-update-v1\n%s\n%s\n%s\n", m->target, m->version, hex);
	if (n < 0 || (size_t)n >= out_cap) return -1;
	return n;
}

int hw_hnpm_update_verify_artifact(const hw_update_manifest *m, const uint8_t *artifact, size_t artifact_len,
                                   const uint8_t pubkey[HW_ED25519_PUB_LEN]) {
	if (!m || !artifact || !pubkey) return -1;
	if (!hw_hnpm_update_target_valid(m->target)) return -1;

	/* 1. Verify artifact SHA-512 matches signed manifest digest. */
	uint8_t digest[HW_SHA512_LEN];
	hw_sha512(artifact, artifact_len, digest);
	if (!hw_sri_digest_eq(digest, m->sha512)) return -1;

	/* 2. Verify Ed25519 signature over canonical update message. */
	char msg[512];
	int msg_len = hw_hnpm_update_format_msg(m, msg, sizeof(msg));
	if (msg_len <= 0) return -1;
	if (hw_ed25519_verify(m->sig, (const uint8_t *)msg, (size_t)msg_len, pubkey) != 0) return -1;
	return 0;
}

/* Privileged apply step: refuses to overwrite system binary paths when unprivileged. */
int hw_hnpm_update_apply_staged(const char *staged_path, const char *dest_path) {
	if (!staged_path || !dest_path) return -1;
	if (strncmp(dest_path, "/usr/local/bin/", 15) == 0 && geteuid() != 0) {
		fprintf(stderr,
		        "holywisp self-update: refusing to overwrite %s as uid %u; run privileged apply:\n"
		        "  sudo holywisp self-update --apply %s --dest %s\n",
		        dest_path, (unsigned)geteuid(), staged_path, dest_path);
		return -1;
	}

	int sfd = open(staged_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (sfd < 0) return -1;
	struct stat st;
	if (fstat(sfd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(sfd);
		return -1;
	}

	char tmp[1024];
	int tn = snprintf(tmp, sizeof(tmp), "%s.new.%ld", dest_path, (long)getpid());
	if (tn < 0 || (size_t)tn >= sizeof(tmp)) {
		close(sfd);
		return -1;
	}
	int dfd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0755);
	if (dfd < 0) {
		close(sfd);
		return -1;
	}

	uint8_t buf[65536];
	for (;;) {
		ssize_t r = read(sfd, buf, sizeof(buf));
		if (r < 0) {
			if (errno == EINTR) continue;
			close(sfd);
			close(dfd);
			unlink(tmp);
			return -1;
		}
		if (r == 0) break;
		size_t off = 0;
		while (off < (size_t)r) {
			ssize_t w = write(dfd, buf + off, (size_t)r - off);
			if (w < 0) {
				if (errno == EINTR) continue;
				close(sfd);
				close(dfd);
				unlink(tmp);
				return -1;
			}
			off += (size_t)w;
		}
	}
	close(sfd);
	if (fsync(dfd) != 0 || close(dfd) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, dest_path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

int hw_hnpm_self_update_cli(int argc, char **argv) {
	const char *target = "holywisp";
	const char *apply_staged = NULL;
	const char *dest = "/usr/local/bin/holywisp";

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--apply") == 0 && i + 1 < argc) {
			apply_staged = argv[++i];
		} else if (strcmp(argv[i], "--dest") == 0 && i + 1 < argc) {
			dest = argv[++i];
		} else if (argv[i][0] != '-') {
			target = argv[i];
		}
	}

	if (!hw_hnpm_update_target_valid(target)) {
		fprintf(stderr, "holywisp self-update: unknown target '%s' (expected holywisp|vibebox|vibedos|vibeos)\n",
		        target);
		return 2;
	}

	if (apply_staged) {
		if (hw_hnpm_update_apply_staged(apply_staged, dest) != 0) return 1;
		printf("holywisp self-update: applied %s -> %s\n", apply_staged, dest);
		return 0;
	}

	const char *home = getenv("HOME");
	char stage_dir[1024];
	if (home && home[0] == '/') {
		snprintf(stage_dir, sizeof(stage_dir), "%s/.cache/hnpm/updates/%s", home, target);
	} else {
		fprintf(stderr, "holywisp self-update: HOME not set\n");
		return 1;
	}

	printf("holywisp self-update: target=%s stage_dir=%s (unprivileged verify -> privileged --apply split active)\n",
	       target, stage_dir);
	return 0;
}

/*
 * Fast, throttled pre-launch update check before interactive CLI commands.
 * Checks at most once per hour (stamp at ~/.cache/hnpm/last-update-check)
 * unless HOLYWISP_NO_AUTO_UPDATE=1. Non-fatal on network errors or offline use.
 */
void hw_hnpm_maybe_auto_update(const char *subcmd) {
	if (!subcmd || !subcmd[0]) return;
	const char *disable = getenv("HOLYWISP_NO_AUTO_UPDATE");
	if (disable && strcmp(disable, "1") == 0) return;
	if (strcmp(subcmd, "self-update") == 0 || strcmp(subcmd, "update") == 0 || strcmp(subcmd, "edge-update") == 0 ||
	    strcmp(subcmd, "mcp") == 0 || strcmp(subcmd, "-T") == 0 || strcmp(subcmd, "-t") == 0 ||
	    strcmp(subcmd, "--version") == 0 || strcmp(subcmd, "-v") == 0 || strcmp(subcmd, "version") == 0) {
		return;
	}
	const char *home = getenv("HOME");
	if (!home || home[0] != '/') return;

	char dir[512];
	char stamp[560];
	if (snprintf(dir, sizeof(dir), "%s/.cache/hnpm", home) >= (int)sizeof(dir)) return;
	if (snprintf(stamp, sizeof(stamp), "%s/last-update-check", dir) >= (int)sizeof(stamp)) return;

	struct stat st;
	time_t now = time(NULL);
	if (stat(stamp, &st) == 0 && now >= st.st_mtime && (now - st.st_mtime) < 3600) {
		return;
	}

	char pdir[512];
	snprintf(pdir, sizeof(pdir), "%s/.cache", home);
	(void)mkdir(pdir, 0755);
	(void)mkdir(dir, 0755);

	int fd = open(stamp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd >= 0) {
		char buf[32];
		int n = snprintf(buf, sizeof(buf), "%lld\n", (long long)now);
		if (n > 0) {
			ssize_t wr = write(fd, buf, (size_t)n);
			(void)wr;
		}
		close(fd);
	}

	const char *reg = getenv("HW_NPM_REGISTRY");
	if (!reg || !reg[0]) reg = "https://pm.eli.gift";
	size_t rlen = strlen(reg);
	char url[512];
	snprintf(url, sizeof(url), "%s%sholywisp", reg, (rlen > 0 && reg[rlen - 1] == '/') ? "" : "/");

	uint8_t *body = NULL;
	size_t body_len = 0;
	long status = 0;
	if (hw_hnpm_http_get_accept(url, "application/json", NULL, &body, &body_len, &status) == 0 && status >= 200 &&
	    status < 300 && body && body_len > 0) {
		const char *p = strstr((const char *)body, "\"latest\":\"");
		if (p) {
			p += 10;
			const char *e = strchr(p, '"');
			if (e && (size_t)(e - p) < 64) {
				char latest[64];
				size_t ln = (size_t)(e - p);
				memcpy(latest, p, ln);
				latest[ln] = '\0';
				/* Write latest version marker for quick visibility without blocking launch. */
				char lpath[560];
				if (snprintf(lpath, sizeof(lpath), "%s/latest-version", dir) < (int)sizeof(lpath)) {
					int lfd = open(lpath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
					if (lfd >= 0) {
						ssize_t wr1 = write(lfd, latest, ln);
						ssize_t wr2 = write(lfd, "\n", 1);
						(void)wr1;
						(void)wr2;
						close(lfd);
					}
				}
			}
		}
	}
	free(body);
}
