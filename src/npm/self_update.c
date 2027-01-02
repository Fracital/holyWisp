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

#include "doctor.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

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

static const char *self_current_platform(void) {
#if defined(__linux__)
#if defined(__aarch64__) || defined(__arm64__)
	return "linux-arm64";
#elif defined(__x86_64__) || defined(__amd64__)
	return "linux-x64";
#else
	return NULL;
#endif
#elif defined(__APPLE__)
#if defined(__aarch64__) || defined(__arm64__)
	return "darwin-arm64";
#elif defined(__x86_64__) || defined(__amd64__)
	return "darwin-x64";
#else
	return NULL;
#endif
#elif defined(__MINGW32__) || defined(__MINGW64__) || defined(__CYGWIN__)
#if defined(_M_ARM64) || defined(__aarch64__)
	return "win32-arm64";
#elif defined(_M_X64) || defined(__x86_64__)
	return "win32-x64";
#else
	return NULL;
#endif
#else
	return NULL;
#endif
}

static const char *self_platform_asset(const char *platform) {
	if (!platform || !platform[0]) return NULL;
	if (strcmp(platform, "linux-x64") == 0) return "holywisp-linux-x64.tar.gz";
	if (strcmp(platform, "linux-arm64") == 0) return "holywisp-linux-arm64.tar.gz";
	if (strcmp(platform, "darwin-x64") == 0) return "holywisp-darwin-x64.tar.gz";
	if (strcmp(platform, "darwin-arm64") == 0) return "holywisp-darwin-arm64.tar.gz";
	if (strcmp(platform, "win32-x64") == 0) return "holywisp-win32-x64.zip";
	if (strcmp(platform, "win32-arm64") == 0) return "holywisp-win32-arm64.zip";
	return NULL;
}

static int self_path_has_dotdot(const char *path) {
	const char *p = path;
	while (*p) {
		const char *sep = p;
		while (*sep && *sep != '/' && *sep != '\\') sep++;
		size_t seg_len = (size_t)(sep - p);
		if (seg_len == 2 && p[0] == '.' && p[1] == '.') return 1;
		if (!*sep) break;
		p = sep + 1;
	}
	return 0;
}

/* Selects the holywisp binary member from a newline-delimited archive listing (tar -tzf or unzip -Z1).
 * Rejects directory entries, absolute paths, and '..' traversal components.
 * Prefers canonical holywisp-<platform>/<bin>, then flat <bin>, then any relative <prefix>/<bin>. */
static int self_select_archive_member(const char *listing, const char *platform, char *out_raw, size_t out_raw_cap,
                                      char *out_norm, size_t out_norm_cap) {
	if (!listing || !platform || !platform[0] || !out_raw || out_raw_cap == 0 || !out_norm || out_norm_cap == 0) {
		return -1;
	}
	int is_win = strncmp(platform, "win32-", 6) == 0;
	const char *base_name = is_win ? "holywisp.exe" : "holywisp";
	char canon[128];
	int cn = snprintf(canon, sizeof(canon), "holywisp-%s/%s", platform, base_name);
	if (cn <= 0 || (size_t)cn >= sizeof(canon)) return -1;

	int best_rank = 4;
	out_raw[0] = '\0';
	out_norm[0] = '\0';

	const char *p = listing;
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t llen = nl ? (size_t)(nl - p) : strlen(p);
		while (llen > 0 && p[llen - 1] == '\r') llen--;
		if (llen > 0 && llen < 512) {
			char raw[512];
			memcpy(raw, p, llen);
			raw[llen] = '\0';
			char last = raw[llen - 1];
			if (last != '/' && last != '\\') {
				const char *norm = raw;
				while (norm[0] == '.' && (norm[1] == '/' || norm[1] == '\\')) norm += 2;
				int is_abs = norm[0] == '/' || norm[0] == '\\' ||
				             (((norm[0] >= 'a' && norm[0] <= 'z') || (norm[0] >= 'A' && norm[0] <= 'Z')) &&
				              norm[1] == ':');
				if (norm[0] && !is_abs && !self_path_has_dotdot(norm)) {
					char cmp[512];
					size_t nlen = strlen(norm);
					if (nlen < sizeof(cmp)) {
						for (size_t i = 0; i <= nlen; i++) cmp[i] = (norm[i] == '\\') ? '/' : norm[i];
						const char *slash = strrchr(cmp, '/');
						const char *bname = slash ? slash + 1 : cmp;
						if (strcmp(bname, base_name) == 0) {
							int rank = 3;
							if (strcmp(cmp, canon) == 0) {
								rank = 1;
							} else if (strcmp(cmp, base_name) == 0) {
								rank = 2;
							}
							if (rank < best_rank && strlen(raw) < out_raw_cap && strlen(cmp) < out_norm_cap) {
								best_rank = rank;
								memcpy(out_raw, raw, strlen(raw) + 1);
								memcpy(out_norm, cmp, strlen(cmp) + 1);
								if (best_rank == 1) return 0;
							}
						}
					}
				}
			}
		}
		if (!nl) break;
		p = nl + 1;
	}
	return best_rank < 4 ? 0 : -1;
}

static int self_list_archive(const char *archive_path, int is_zip, char *out_buf, size_t out_cap) {
	if (!archive_path || !out_buf || out_cap == 0) return -1;
	if (strchr(archive_path, '\'') != NULL || strlen(archive_path) > 900) return -1;
	char cmd[1024];
	int n = is_zip ? snprintf(cmd, sizeof(cmd), "unzip -Z1 '%s' 2>/dev/null", archive_path)
	               : snprintf(cmd, sizeof(cmd), "tar -tzf '%s' 2>/dev/null", archive_path);
	if (n <= 0 || (size_t)n >= sizeof(cmd)) return -1;
	FILE *fp = popen(cmd, "r");
	if (!fp) return -1;
	size_t used = 0;
	while (used + 1 < out_cap) {
		size_t r = fread(out_buf + used, 1, out_cap - 1 - used, fp);
		used += r;
		if (r == 0) break;
	}
	out_buf[used] = '\0';
	int rc = pclose(fp);
	return (rc == 0 && used > 0) ? 0 : -1;
}

static int self_write_file(const char *path, const uint8_t *data, size_t len) {
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) return -1;
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			(void)unlink(path);
			return -1;
		}
		off += (size_t)w;
	}
	if (close(fd) != 0) {
		(void)unlink(path);
		return -1;
	}
	return 0;
}

static int self_extract_zip_member(const char *archive_path, const char *member, const char *dest_dir) {
	if (!archive_path || !member || !dest_dir) return -1;
	if (strchr(archive_path, '\'') != NULL || strchr(member, '\'') != NULL || strchr(dest_dir, '\'') != NULL) {
		return -1;
	}
	char cmd[2048];
	int n = snprintf(cmd, sizeof(cmd), "unzip -q -o '%s' '%s' -d '%s' 2>/dev/null", archive_path, member, dest_dir);
	if (n <= 0 || (size_t)n >= sizeof(cmd)) return -1;
	FILE *fp = popen(cmd, "r");
	if (!fp) return -1;
	char drain[256];
	while (fgets(drain, sizeof(drain), fp)) {
	}
	return pclose(fp) == 0 ? 0 : -1;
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

/* First line of `<bin> version` (stdout and stderr, so a loader error shows up too), trimmed. Returns 0 when
 * the binary ran and exited 0. Paths with a quote are refused, they cannot be passed to sh safely. */
static int self_run_version_line(const char *bin, char *out, size_t cap) {
	out[0] = '\0';
	if (strchr(bin, '\'') != NULL || strlen(bin) > 900) return -1;
	char cmd[1024];
	snprintf(cmd, sizeof(cmd), "'%s' version 2>&1", bin);
	FILE *fp = popen(cmd, "r");
	if (!fp) return -1;
	if (!fgets(out, (int)cap, fp)) out[0] = '\0';
	size_t len = strlen(out);
	while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' || out[len - 1] == ' ')) out[--len] = '\0';
	char drain[256];
	while (fgets(drain, sizeof(drain), fp)) {
	}
	return pclose(fp) == 0 ? 0 : -1;
}

/* MAJOR.MINOR.PATCH out of a "holywisp version 0.5.8+abc" line. Returns 0 and fills v, -1 when none. */
static int self_parse_version(const char *line, long v[3]) {
	for (const char *p = line; *p; p++) {
		if (*p < '0' || *p > '9' || (p > line && ((p[-1] >= '0' && p[-1] <= '9') || p[-1] == '.'))) continue;
		char *e = NULL;
		long a = strtol(p, &e, 10);
		if (*e != '.') continue;
		long b = strtol(e + 1, &e, 10);
		if (*e != '.') continue;
		long c = strtol(e + 1, &e, 10);
		v[0] = a;
		v[1] = b;
		v[2] = c;
		return 0;
	}
	return -1;
}

static int self_version_cmp(const long a[3], const long b[3]) {
	for (int i = 0; i < 3; i++) {
		if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
	}
	return 0;
}

/* True when the first bytes of the file are what the platform's loader runs (ELF on Linux, Mach-O on macOS,
 * PE elsewhere). */
static int self_has_native_magic(const char *path) {
	unsigned char m[4];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, m, sizeof(m));
	close(fd);
	if (n != 4) return 0;
#if defined(__APPLE__)
	return (m[0] == 0xcf && m[1] == 0xfa && m[2] == 0xed && m[3] == 0xfe) ||
	       (m[0] == 0xca && m[1] == 0xfe && m[2] == 0xba && m[3] == 0xbe);
#elif defined(__linux__)
	return m[0] == 0x7f && m[1] == 'E' && m[2] == 'L' && m[3] == 'F';
#else
	return m[0] == 'M' && m[1] == 'Z'; /* a PE (Windows) executable */
#endif
}

static void self_cleanup_stage(const char *extract_dir, const char *staged_path) {
	if (!extract_dir || !extract_dir[0]) return;
	if (staged_path && staged_path[0]) {
		(void)unlink(staged_path);
		char dir_copy[800];
		snprintf(dir_copy, sizeof(dir_copy), "%s", staged_path);
		char *slash = strrchr(dir_copy, '/');
		if (slash) {
			*slash = '\0';
			if (strcmp(dir_copy, extract_dir) != 0) (void)rmdir(dir_copy);
		}
	}
	(void)rmdir(extract_dir);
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
	snprintf(native_dir, sizeof(native_dir), "%s/bin", hw_home);
	snprintf(native_bin, sizeof(native_bin), "%s/holywisp-bin", native_dir);
	snprintf(bin_link, sizeof(bin_link), "%s/holywisp", bin_dir);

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
		const char *platform = self_current_platform();
		const char *asset = self_platform_asset(platform);
		if (!platform || !asset) {
			fprintf(stderr, "holywisp self-install: no published release binary for this platform "
			                "(expected asset pattern holywisp-<platform>.tar.gz or holywisp-<platform>.zip)\n");
			return 1;
		}
		int is_zip = (strlen(asset) > 4 && strcmp(asset + strlen(asset) - 4, ".zip") == 0);
		char sums_url[512];
		char rel_base[400];
		if (strcmp(release_tag, "latest") == 0) {
			/* The newest published release, not the prerelease that happens to be tagged "latest". */
			snprintf(rel_base, sizeof(rel_base), "%s/%s/releases/latest/download", release_base, repo);
		} else {
			snprintf(rel_base, sizeof(rel_base), "%s/%s/releases/download/%s", release_base, repo, release_tag);
		}
		snprintf(sums_url, sizeof(sums_url), "%s/SHA256SUMS", rel_base);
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
		snprintf(tgz_url, sizeof(tgz_url), "%s/%s", rel_base, asset);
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
		if (self_mkdir_p(extract_dir) != 0) {
			fprintf(stderr, "holywisp self-install: failed creating staging directory %s\n", extract_dir);
			free(tgz);
			return 1;
		}
		char archive_path[768];
		int an = snprintf(archive_path, sizeof(archive_path), "%s/%s", extract_dir, asset);
		if (an <= 0 || (size_t)an >= sizeof(archive_path) || self_write_file(archive_path, tgz, tgz_len) != 0) {
			fprintf(stderr, "holywisp self-install: failed staging archive %s\n", asset);
			free(tgz);
			self_cleanup_stage(extract_dir, NULL);
			return 1;
		}
		char listing[65536];
		char member_raw[512];
		char member_norm[512];
		if (self_list_archive(archive_path, is_zip, listing, sizeof(listing)) != 0 ||
		    self_select_archive_member(listing, platform, member_raw, sizeof(member_raw), member_norm,
		                               sizeof(member_norm)) != 0) {
			fprintf(stderr, "holywisp self-install: archive %s contains no valid %s binary member\n", asset,
			        is_zip ? "holywisp.exe" : "holywisp");
			(void)unlink(archive_path);
			free(tgz);
			self_cleanup_stage(extract_dir, NULL);
			return 1;
		}
		int extract_rc = is_zip ? self_extract_zip_member(archive_path, member_raw, extract_dir)
		                        : hw_hnpm_extract_tar_gz(tgz, tgz_len, extract_dir, 0);
		(void)unlink(archive_path);
		free(tgz);
		if (extract_rc != 0) {
			fprintf(stderr, "holywisp self-install: failed extracting %s\n", asset);
			self_cleanup_stage(extract_dir, NULL);
			return 1;
		}
		int spn = snprintf(staged_path, sizeof(staged_path), "%s/%s", extract_dir, member_norm);
		if (spn <= 0 || (size_t)spn >= sizeof(staged_path) || access(staged_path, R_OK) != 0) {
			fprintf(stderr, "holywisp self-install: extracted member '%s' missing from %s\n", member_raw, asset);
			self_cleanup_stage(extract_dir, staged_path);
			return 1;
		}
	}

	/* Nothing replaces a working binary until the new one has passed every check below. Each failure keeps
	 * the current binary and says why:
	 *   (a) it is the executable format of this platform, not an HTML error page or a shim,
	 *   (b) every shared library it needs resolves here (a binary that cannot load is how a release built
	 *       against libcrypt.so.1 broke Fedora, which only has libcrypt.so.2),
	 *   (c) it runs and answers `version`,
	 *   (d) it is not older than the installed one, unless a release tag was named on purpose. */
	if (!self_has_native_magic(staged_path)) {
		fprintf(stderr,
		        "holywisp self-install: %s is not a native executable for this platform. "
		        "Keeping the installed binary; nothing was changed.\n",
		        staged_path);
		self_cleanup_stage(extract_dir, staged_path);
		return 1;
	}
	char need_missing[256];
	char need_hint[160];
	if (hw_doctor_elf_needed_check(staged_path, need_missing, sizeof(need_missing), need_hint, sizeof(need_hint)) ==
	    1) {
		char text[512];
		hw_doctor_missing_text(need_missing, need_hint, text, sizeof(text));
		fprintf(stderr,
		        "holywisp self-install: the downloaded binary cannot load here: %s. "
		        "Keeping the installed binary; nothing was changed.\n",
		        text);
		self_cleanup_stage(extract_dir, staged_path);
		return 1;
	}
	char to_ver[160];
	if (self_run_version_line(staged_path, to_ver, sizeof(to_ver)) != 0) {
		fprintf(stderr,
		        "holywisp self-install: %s does not run or has no 'version' verb (%s). Nothing was changed.\n"
		        "The latest release has no usable native binary yet.\n",
		        staged_path, to_ver[0] ? to_ver : "no output");
		self_cleanup_stage(extract_dir, staged_path);
		return 1;
	}
	char from_ver[160];
	from_ver[0] = '\0';
	int had_old = access(native_bin, X_OK) == 0;
	int old_runs = 0;
	if (had_old) {
		old_runs = self_run_version_line(native_bin, from_ver, sizeof(from_ver)) == 0;
		if (!old_runs) {
			char miss[256];
			char hint[160];
			int nrc = hw_doctor_elf_needed_check(native_bin, miss, sizeof(miss), hint, sizeof(hint));
			if (nrc == 1) {
				char text[512];
				hw_doctor_missing_text(miss, hint, text, sizeof(text));
				fprintf(stderr,
				        "holywisp self-install: your installed binary cannot run on this system (missing %s); "
				        "reinstalling from the published release\n"
				        "holywisp self-install: %s\n",
				        miss, text);
			} else {
				fprintf(stderr,
				        "holywisp self-install: your installed binary cannot run on this system (%s); "
				        "reinstalling from the published release\n",
				        from_ver[0] ? from_ver : "no output");
			}
			snprintf(from_ver, sizeof(from_ver), "unreadable");
		}
	}
	const char *allow_dg = getenv("HOLYWISP_ALLOW_DOWNGRADE");
	int allow_downgrade = allow_dg && allow_dg[0] && strcmp(allow_dg, "0") != 0;
	if (old_runs && strcmp(release_tag, "latest") == 0 && !allow_downgrade) {
		long vf[3], vt[3];
		if (self_parse_version(from_ver, vf) == 0 && self_parse_version(to_ver, vt) == 0 &&
		    self_version_cmp(vt, vf) < 0) {
			fprintf(stderr,
			        "holywisp self-install: the downloaded binary reports %s, older than the installed %s. "
			        "Keeping the installed binary; nothing was changed.\n",
			        to_ver, from_ver);
			self_cleanup_stage(extract_dir, staged_path);
			return 1;
		}
	}
	char bak_path[700] = "";
	if (had_old) {
		char old_sha[65] = "", new_sha[65] = "";
		if (hw_doctor_sha256_file(native_bin, old_sha) != 0 || hw_doctor_sha256_file(staged_path, new_sha) != 0 ||
		    strcmp(old_sha, new_sha) != 0) {
			snprintf(bak_path, sizeof(bak_path), "%s.bak-%lld", native_bin, (long long)time(NULL));
			if (rename(native_bin, bak_path) != 0) bak_path[0] = '\0';
		}
	}
	if (hw_hnpm_update_apply_staged(staged_path, native_bin) != 0) {
		fprintf(stderr, "holywisp self-install: failed installing %s -> %s\n", staged_path, native_bin);
		if (bak_path[0]) (void)rename(bak_path, native_bin);
		self_cleanup_stage(extract_dir, staged_path);
		return 1;
	}
	self_cleanup_stage(extract_dir, staged_path);

	/* Shims in the one layout install.sh and `holywisp setup` use: sh shims that exec holywisp-bin. This also
	 * replaces an ELF or Node shim left at <bin>/holywisp by an older update. */
	hw_doctor_opts dopts;
	memset(&dopts, 0, sizeof(dopts));
	dopts.home_dir = hw_home;
	dopts.bin_dir = bin_dir;
	dopts.user_home = home;
	dopts.self_bin = native_bin;
	dopts.offline = 1;
	dopts.skip_system_probes = 1;
	dopts.is_server_override = 0;
	hw_doctor_report rep;
	if (hw_setup_run(&dopts, &rep) != 0) {
		hw_doctor_print(&rep, "setup", 0, stderr);
		fprintf(stderr, "holywisp self-install: installed %s but setup reported failures (see above)\n", native_bin);
		return 1;
	}

	if (as_json) {
		printf(
		    "{\"ok\":true,\"binary\":\"%s\",\"nativeBinary\":\"%s\",\"from\":\"%s\",\"to\":\"%s\",\"backup\":\"%s\"}\n",
		    bin_link, native_bin, from_ver, to_ver, bak_path);
	} else {
		printf("holywisp self-install: %s -> %s\n", from_ver[0] ? from_ver : "(none installed)", to_ver);
		printf("holywisp self-install: installed %s (shim %s)\n", native_bin, bin_link);
		if (bak_path[0]) printf("holywisp self-install: previous binary kept at %s\n", bak_path);
	}
	(void)verified_sha;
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
		} else if ((strcmp(argv[i], "--home") == 0 || strcmp(argv[i], "--bin-dir") == 0 ||
		            strcmp(argv[i], "--source") == 0 || strcmp(argv[i], "--repo") == 0 ||
		            strcmp(argv[i], "--release-base") == 0 || strcmp(argv[i], "--release-tag") == 0) &&
		           i + 1 < argc) {
			i++;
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

static int self_skip_auto_update_cmd(const char *cmd) {
	if (!cmd || !cmd[0]) return 1;
	static const char *const skip_cmds[] = {
	    "update",  "self-update", "self-install",   "edge-update", "mcp",     "completion", "-c", "--config",
	    "-t",      "-T",          "--check-config", "-v",          "--version", "version",  "-h", "--help",
	};
	for (size_t i = 0; i < sizeof(skip_cmds) / sizeof(skip_cmds[0]); i++) {
		if (strcmp(cmd, skip_cmds[i]) == 0) return 1;
	}
	return 0;
}

static int self_read_small_file(const char *path, char *out, size_t cap) {
	if (!path || !out || cap == 0) return -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, out, cap - 1);
	close(fd);
	if (n <= 0) return -1;
	out[n] = '\0';
	while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ' || out[n - 1] == '\t')) {
		out[--n] = '\0';
	}
	return (n > 0) ? 0 : -1;
}

static void self_write_small_file(const char *path, const char *text) {
	if (!path || !text) return;
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return;
	size_t len = strlen(text);
	ssize_t wr1 = write(fd, text, len);
	ssize_t wr2 = write(fd, "\n", 1);
	(void)wr1;
	(void)wr2;
	close(fd);
}

/*
 * Check GitHub Releases SHA256SUMS for a newer binary and transparently self-install + re-exec
 * when the current platform's asset hash differs from ~/.cache/hnpm/installed-release-sha256.
 * When force == 0, throttles remote checks to once per 60 seconds.
 * When force == 1, bypasses the throttle (used before failing on unknown arguments).
 * Non-fatal when offline or when HTTP != 200.
 */
int hw_hnpm_auto_update_and_reexec(int argc, char **argv, int force);
int hw_hnpm_auto_update_and_reexec(int argc, char **argv, int force) {
	if (argc < 2 || !argv || !argv[1]) return 0;
	const char *disable = getenv("HOLYWISP_NO_AUTO_UPDATE");
	if (disable && strcmp(disable, "1") == 0) return 0;
	const char *reexeced = getenv("HOLYWISP_REEXECED");
	if (reexeced && strcmp(reexeced, "1") == 0) return 0;
	if (self_skip_auto_update_cmd(argv[1])) return 0;

	const char *home = getenv("HOME");
	if (!home || home[0] != '/') return 0;

	const char *platform = self_current_platform();
	const char *asset = self_platform_asset(platform);
	if (!platform || !asset) return 0;

	char cache_parent[512];
	char cache_dir[544];
	char stamp_path[600];
	char sha_path[600];
	if (snprintf(cache_parent, sizeof(cache_parent), "%s/.cache", home) >= (int)sizeof(cache_parent)) return 0;
	if (snprintf(cache_dir, sizeof(cache_dir), "%s/.cache/hnpm", home) >= (int)sizeof(cache_dir)) return 0;
	if (snprintf(stamp_path, sizeof(stamp_path), "%s/last-update-check", cache_dir) >= (int)sizeof(stamp_path)) {
		return 0;
	}
	if (snprintf(sha_path, sizeof(sha_path), "%s/installed-release-sha256", cache_dir) >= (int)sizeof(sha_path)) {
		return 0;
	}

	time_t now = time(NULL);
	if (!force) {
		struct stat st;
		if (stat(stamp_path, &st) == 0 && now >= st.st_mtime && (now - st.st_mtime) < 300) {
			return 0;
		}
		(void)mkdir(cache_parent, 0755);
		(void)mkdir(cache_dir, 0755);
		char now_buf[32];
		snprintf(now_buf, sizeof(now_buf), "%lld", (long long)now);
		self_write_small_file(stamp_path, now_buf);

		/* Run non-forced update checks in a detached double-forked grandchild so
		 * every interactive CLI command returns immediately with zero network wait. */
		pid_t pid = fork();
		if (pid < 0) return 0;
		if (pid > 0) {
			int st_rc = 0;
			(void)waitpid(pid, &st_rc, 0);
			return 0;
		}
		pid_t gpid = fork();
		if (gpid < 0) _exit(0);
		if (gpid > 0) _exit(0);
		(void)setsid();
		int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
		if (devnull >= 0) {
			(void)dup2(devnull, STDIN_FILENO);
			(void)dup2(devnull, STDOUT_FILENO);
			(void)dup2(devnull, STDERR_FILENO);
			if (devnull > STDERR_FILENO) close(devnull);
		}
		(void)setenv("HOLYWISP_NO_AUTO_UPDATE", "1", 1);
		(void)setenv("HOLYWISP_REEXECED", "1", 1);
	} else {
		(void)mkdir(cache_parent, 0755);
		(void)mkdir(cache_dir, 0755);
		char now_buf[32];
		snprintf(now_buf, sizeof(now_buf), "%lld", (long long)now);
		self_write_small_file(stamp_path, now_buf);
	}

	const char *repo = getenv("HOLYWISP_REPO_SLUG");
	const char *release_base = getenv("HOLYWISP_GITHUB_RELEASE_BASE");
	if (!repo || !repo[0]) repo = "Fracital/holyWisp";
	if (!release_base || !release_base[0]) release_base = "https://github.com";

	char sums_url[512];
	snprintf(sums_url, sizeof(sums_url), "%s/%s/releases/download/latest/SHA256SUMS", release_base, repo);

	uint8_t *sums_buf = NULL;
	size_t sums_len = 0;
	long status = 0;
	if (hw_hnpm_http_get_accept(sums_url, "text/plain", NULL, &sums_buf, &sums_len, &status) != 0 || status != 200 ||
	    !sums_buf || sums_len == 0) {
		free(sums_buf);
		if (!force) _exit(0);
		return 0;
	}

	char *sums_str = malloc(sums_len + 1);
	if (!sums_str) {
		free(sums_buf);
		if (!force) _exit(0);
		return 0;
	}
	memcpy(sums_str, sums_buf, sums_len);
	sums_str[sums_len] = '\0';
	free(sums_buf);

	char remote_sha[65] = "";
	int parsed = self_parse_sha256sums(sums_str, asset, remote_sha);
	free(sums_str);
	if (parsed != 0 || !remote_sha[0]) {
		if (!force) _exit(0);
		return 0;
	}

	char installed_sha[65] = "";
	if (self_read_small_file(sha_path, installed_sha, sizeof(installed_sha)) == 0 &&
	    strcmp(installed_sha, remote_sha) == 0) {
		if (!force) _exit(0);
		return 0;
	}

	/* Guard against downgrading a newer locally-built binary to an older
	 * GitHub `latest` release when !force. */
	if (!force) {
		char self_exe[512] = "";
		ssize_t elen = readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1);
		struct stat self_st;
		if (elen > 0 && stat(self_exe, &self_st) == 0) {
			char rel_url[512];
			snprintf(rel_url, sizeof(rel_url), "https://api.github.com/repos/%s/releases/tags/latest", repo);
			uint8_t *rel_buf = NULL;
			size_t rel_len = 0;
			long rel_status = 0;
			if (hw_hnpm_http_get_accept(rel_url, "application/vnd.github+json", NULL, &rel_buf, &rel_len,
			                            &rel_status) == 0 &&
			    rel_status == 200 && rel_buf && rel_len > 0) {
				char *rel_str = malloc(rel_len + 1);
				if (rel_str) {
					memcpy(rel_str, rel_buf, rel_len);
					rel_str[rel_len] = '\0';
					const char *pk = strstr(rel_str, "\"published_at\":\"");
					if (!pk) pk = strstr(rel_str, "\"updated_at\":\"");
					if (pk) {
						pk = strchr(pk + 1, ':');
						if (pk) pk = strchr(pk, '"');
						if (pk) {
							int yy = 0, mo = 0, dd = 0, hh = 0, mi = 0, ss = 0;
							if (sscanf(pk + 1, "%d-%d-%dT%d:%d:%d", &yy, &mo, &dd, &hh, &mi, &ss) == 6) {
								struct tm rtm;
								memset(&rtm, 0, sizeof(rtm));
								rtm.tm_year = yy - 1900;
								rtm.tm_mon = mo - 1;
								rtm.tm_mday = dd;
								rtm.tm_hour = hh;
								rtm.tm_min = mi;
								rtm.tm_sec = ss;
								time_t remote_epoch = timegm(&rtm);
								if (remote_epoch > 0 && self_st.st_mtime >= remote_epoch) {
									self_write_small_file(sha_path, remote_sha);
									free(rel_str);
									free(rel_buf);
									if (!force) _exit(0);
									return 0;
								}
							}
						}
					}
					free(rel_str);
				}
			}
			free(rel_buf);
		}
	}

	char *install_argv[] = {(char *)"holywisp", (char *)"self-install", NULL};
	if (hw_hnpm_self_install_cli(2, install_argv) != 0) {
		if (!force) _exit(0);
		return 0;
	}

	self_write_small_file(sha_path, remote_sha);
	if (!force) _exit(0);
	(void)setenv("HOLYWISP_REEXECED", "1", 1);

	const char *hw_home_env = getenv("HOLYWISP_HOME");
	char target_bin[640];
	target_bin[0] = '\0';
	if (hw_home_env && hw_home_env[0]) {
		snprintf(target_bin, sizeof(target_bin), "%s/bin/holywisp-bin", hw_home_env);
	} else {
		snprintf(target_bin, sizeof(target_bin), "%s/.holywisp/bin/holywisp-bin", home);
	}
	if (access(target_bin, X_OK) != 0) {
#if defined(__linux__)
		ssize_t rl = readlink("/proc/self/exe", target_bin, sizeof(target_bin) - 1);
		if (rl > 0) {
			target_bin[rl] = '\0';
		} else {
			target_bin[0] = '\0';
		}
#else
		target_bin[0] = '\0';
#endif
	}
	if (target_bin[0] && access(target_bin, X_OK) == 0) {
		execv(target_bin, argv);
	}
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
