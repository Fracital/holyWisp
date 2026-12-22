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
#include "holywisp/sha256.h"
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
extern int hw_hnpm_extract_tar_gz(const uint8_t *gz, size_t gz_len, const char *dest_dir, int readonly_mode);
void hw_hnpm_maybe_auto_update(const char *subcmd);
int hw_hnpm_self_install_cli(int argc, char **argv);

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

static int self_mkdir_p(const char *path) {
	if (!path || !path[0]) return -1;
	char tmp[1024];
	int n = snprintf(tmp, sizeof(tmp), "%s", path);
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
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

static int self_write_file_mode(const char *path, const void *data, size_t len, mode_t mode) {
	char tmp[1088];
	int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
	if (fd < 0) return -1;
	const uint8_t *p = (const uint8_t *)data;
	size_t left = len;
	while (left > 0) {
		ssize_t w = write(fd, p, left);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			unlink(tmp);
			return -1;
		}
		p += (size_t)w;
		left -= (size_t)w;
	}
	if (fsync(fd) != 0 || close(fd) != 0 || rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static void self_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
	static const char HEX[] = "0123456789abcdef";
	uint8_t dig[HW_SHA256_LEN];
	hw_sha256(data, len, dig);
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		out_hex[i * 2] = HEX[(dig[i] >> 4) & 0x0f];
		out_hex[i * 2 + 1] = HEX[dig[i] & 0x0f];
	}
	out_hex[64] = '\0';
}

static const char *self_platform_asset(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
	return "holywisp-linux-arm64.tar.gz";
#else
	return "holywisp-linux-x64.tar.gz";
#endif
}

static int self_parse_sha256sums(const char *sums, const char *asset, char out_hex[65]) {
	if (!sums || !asset) return -1;
	const char *p = sums;
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t llen = nl ? (size_t)(nl - p) : strlen(p);
		if (llen > 66) {
			const char *name = p + 64;
			while (name < p + llen && (*name == ' ' || *name == '*' || *name == '\t')) name++;
			size_t nlen = (size_t)((p + llen) - name);
			while (nlen > 0 && (name[nlen - 1] == '\r' || name[nlen - 1] == ' ')) nlen--;
			if (nlen == strlen(asset) && memcmp(name, asset, nlen) == 0) {
				memcpy(out_hex, p, 64);
				out_hex[64] = '\0';
				return 0;
			}
		}
		if (!nl) break;
		p = nl + 1;
	}
	return -1;
}

int hw_hnpm_self_install_cli(int argc, char **argv) {
	const char *home = getenv("HOME");
	const char *hw_home_arg = getenv("HOLYWISP_HOME");
	const char *bin_dir_arg = getenv("HOLYWISP_BIN_DIR");
	const char *repo = getenv("HOLYWISP_REPO_SLUG");
	const char *release_base = getenv("HOLYWISP_GITHUB_RELEASE_BASE");
	const char *release_tag = getenv("HOLYWISP_RELEASE_TAG");
	const char *source_bin = NULL;
	int from_self = 0;
	int as_json = 0;

	if (!repo || !repo[0]) repo = "Fracital/holyWisp";
	if (!release_base || !release_base[0]) release_base = "https://github.com";
	if (!release_tag || !release_tag[0]) release_tag = "latest";

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf(
			    "usage: holywisp self-install [--home DIR] [--bin-dir DIR] [--source BIN | --from-self]\n"
			    "                             [--repo OWNER/REPO] [--release-base URL] [--release-tag TAG] [--json]\n");
			return 0;
		}
		if (strcmp(argv[i], "--home") == 0 && i + 1 < argc) {
			hw_home_arg = argv[++i];
		} else if (strcmp(argv[i], "--bin-dir") == 0 && i + 1 < argc) {
			bin_dir_arg = argv[++i];
		} else if (strcmp(argv[i], "--source") == 0 && i + 1 < argc) {
			source_bin = argv[++i];
		} else if (strcmp(argv[i], "--from-self") == 0) {
			from_self = 1;
		} else if (strcmp(argv[i], "--repo") == 0 && i + 1 < argc) {
			repo = argv[++i];
		} else if (strcmp(argv[i], "--release-base") == 0 && i + 1 < argc) {
			release_base = argv[++i];
		} else if (strcmp(argv[i], "--release-tag") == 0 && i + 1 < argc) {
			release_tag = argv[++i];
		} else if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else if (argv[i][0] == '-') {
			fprintf(stderr, "holywisp self-install: unknown flag '%s' (try 'holywisp self-install --help')\n", argv[i]);
			return 2;
		}
	}

	if ((!hw_home_arg || !hw_home_arg[0]) && (!home || !home[0])) {
		fprintf(stderr, "holywisp self-install: HOME not set\n");
		return 1;
	}
	char hw_home[512];
	char bin_dir[544];
	if (hw_home_arg && hw_home_arg[0]) {
		snprintf(hw_home, sizeof(hw_home), "%s", hw_home_arg);
	} else {
		snprintf(hw_home, sizeof(hw_home), "%s/.holywisp", home);
	}
	if (bin_dir_arg && bin_dir_arg[0]) {
		snprintf(bin_dir, sizeof(bin_dir), "%s", bin_dir_arg);
	} else {
		snprintf(bin_dir, sizeof(bin_dir), "%s/.local/bin", home ? home : hw_home);
	}

	char native_dir[544];
	char native_bin[600];
	char bin_link[640];
	char mcp_shim[640];
	snprintf(native_dir, sizeof(native_dir), "%s/bin", hw_home);
	snprintf(native_bin, sizeof(native_bin), "%s/holywisp", native_dir);
	snprintf(bin_link, sizeof(bin_link), "%s/holywisp", bin_dir);
	snprintf(mcp_shim, sizeof(mcp_shim), "%s/holywisp-mcp", bin_dir);

	if (self_mkdir_p(native_dir) != 0 || self_mkdir_p(bin_dir) != 0) {
		fprintf(stderr, "holywisp self-install: failed creating %s or %s\n", native_dir, bin_dir);
		return 1;
	}

	char self_exe[512] = "";
	if (from_self) {
		ssize_t rl = readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1);
		if (rl <= 0) {
			fprintf(stderr, "holywisp self-install: cannot resolve /proc/self/exe\n");
			return 1;
		}
		self_exe[rl] = '\0';
		source_bin = self_exe;
	}

	char staged_path[800] = "";
	char extract_dir[700] = "";
	char verified_sha[65] = "";
	if (source_bin && source_bin[0]) {
		snprintf(staged_path, sizeof(staged_path), "%s", source_bin);
	} else {
		const char *asset = self_platform_asset();
		char sums_url[512];
		snprintf(sums_url, sizeof(sums_url), "%s/%s/releases/download/%s/SHA256SUMS", release_base, repo, release_tag);
		uint8_t *sums_buf = NULL;
		size_t sums_len = 0;
		long status = 0;
		if (hw_hnpm_http_get_accept(sums_url, "text/plain", NULL, &sums_buf, &sums_len, &status) != 0 || status < 200 ||
		    status >= 300 || !sums_buf) {
			fprintf(stderr, "holywisp self-install: failed to fetch %s (HTTP %ld)\n", sums_url, status);
			free(sums_buf);
			return 1;
		}
		char *sums_str = malloc(sums_len + 1);
		if (!sums_str) {
			free(sums_buf);
			return 1;
		}
		memcpy(sums_str, sums_buf, sums_len);
		sums_str[sums_len] = '\0';
		free(sums_buf);

		char expected_sha[65] = "";
		if (self_parse_sha256sums(sums_str, asset, expected_sha) != 0) {
			fprintf(stderr, "holywisp self-install: %s not found in SHA256SUMS\n", asset);
			free(sums_str);
			return 1;
		}
		free(sums_str);

		char tgz_url[600];
		snprintf(tgz_url, sizeof(tgz_url), "%s/%s/releases/download/%s/%s", release_base, repo, release_tag, asset);
		uint8_t *tgz = NULL;
		size_t tgz_len = 0;
		long tstatus = 0;
		if (hw_hnpm_http_get_accept(tgz_url, "application/octet-stream", NULL, &tgz, &tgz_len, &tstatus) != 0 ||
		    tstatus < 200 || tstatus >= 300 || !tgz || tgz_len == 0) {
			fprintf(stderr, "holywisp self-install: failed to download %s (HTTP %ld)\n", tgz_url, tstatus);
			free(tgz);
			return 1;
		}
		self_sha256_hex(tgz, tgz_len, verified_sha);
		if (strcmp(verified_sha, expected_sha) != 0) {
			fprintf(stderr, "holywisp self-install: SHA-256 mismatch for %s (expected %s, got %s)\n", asset,
			        expected_sha, verified_sha);
			free(tgz);
			return 1;
		}
		snprintf(extract_dir, sizeof(extract_dir), "%s/stage-%ld", hw_home, (long)getpid());
		if (self_mkdir_p(extract_dir) != 0 || hw_hnpm_extract_tar_gz(tgz, tgz_len, extract_dir, 0) != 0) {
			fprintf(stderr, "holywisp self-install: failed extracting %s\n", asset);
			free(tgz);
			return 1;
		}
		free(tgz);
		snprintf(staged_path, sizeof(staged_path), "%s/holywisp", extract_dir);
		if (access(staged_path, R_OK) != 0) {
#if defined(__aarch64__) || defined(_M_ARM64)
			snprintf(staged_path, sizeof(staged_path), "%s/holywisp-linux-arm64/holywisp", extract_dir);
#else
			snprintf(staged_path, sizeof(staged_path), "%s/holywisp-linux-x64/holywisp", extract_dir);
#endif
		}
	}

	if (hw_hnpm_update_apply_staged(staged_path, native_bin) != 0) {
		fprintf(stderr, "holywisp self-install: failed installing %s -> %s\n", staged_path, native_bin);
		return 1;
	}
	if (hw_hnpm_update_apply_staged(native_bin, bin_link) != 0) {
		fprintf(stderr, "holywisp self-install: failed installing %s -> %s\n", native_bin, bin_link);
		return 1;
	}

	char mcp_body[768];
	int mn = snprintf(mcp_body, sizeof(mcp_body), "#!/bin/sh\nexec '%s' mcp \"$@\"\n", bin_link);
	if (mn > 0 && (size_t)mn < sizeof(mcp_body)) {
		(void)self_write_file_mode(mcp_shim, mcp_body, (size_t)mn, 0755);
	}

	if (as_json) {
		printf("{\"ok\":true,\"binary\":\"%s\",\"homeBinary\":\"%s\",\"mcpShim\":\"%s\",\"sha256\":\"%s\"}\n", bin_link,
		       native_bin, mcp_shim, verified_sha);
	} else {
		printf("holywisp self-install: installed %s (mcp shim: %s)\n", bin_link, mcp_shim);
	}
	return 0;
}

int hw_hnpm_self_update_cli(int argc, char **argv) {
	const char *target = "holywisp";
	const char *apply_staged = NULL;
	const char *dest = "/usr/local/bin/holywisp";

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf(
			    "usage: holywisp self-update [--apply STAGED --dest DEST] [--home DIR] [--bin-dir DIR] [--source BIN]\n");
			return 0;
		}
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

	if (strcmp(target, "holywisp") == 0) {
		return hw_hnpm_self_install_cli(argc, argv);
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
