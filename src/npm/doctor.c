/*
 * src/npm/doctor.c - Pure-C11 environment diagnostics and safe repair CLI:
 *   holywisp doctor [--json] [--offline] [--registry URL] [--home DIR] [--bin-dir DIR]
 *   holywisp setup  [--json] [--offline] [--registry URL] [--home DIR] [--bin-dir DIR]
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "doctor.h"

#include "holywisp/hw.h"
#include "holywisp/sha256.h"
#include "holywisp/shm_arena.h"

#include "edge_cli.h"
#include "edge_tui.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(__linux__)
#include <dlfcn.h>
#include <elf.h>
#endif
#include <time.h>

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>

#define HW_DOCTOR_DEFAULT_REGISTRY "https://pm.eli.gift/"
#define HW_DOCTOR_SHM_MAGIC        0x4857534DU /* "HWSM" */
#define HW_DOCTOR_SHM_ABI          1U
#define HW_DOCTOR_SHM_MIN_SIZE     (64U * 1024U)
#define HW_DOCTOR_MIN_DISK_BYTES   (5ULL * 1024ULL * 1024ULL * 1024ULL)

static const char DOC_HEX_LOWER[] = "0123456789abcdef";

static int doc_join2(char *out, size_t cap, const char *a, size_t alen, const char *b, size_t blen) {
	if (alen >= cap || blen >= cap - alen) return -1;
	memcpy(out, a, alen);
	memcpy(out + alen, b, blen);
	out[alen + blen] = '\0';
	return 0;
}

static size_t doc_fmt_u64(uint64_t val, char out[21]) {
	char rev[20];
	size_t n = 0;
	do {
		rev[n++] = (char)('0' + (val % 10u));
		val /= 10u;
	} while (val > 0);
	for (size_t i = 0; i < n; i++) out[i] = rev[n - 1 - i];
	out[n] = '\0';
	return n;
}

static int doc_tmp_pid_path(const char *dest, char *out, size_t cap) {
	size_t dlen = strlen(dest);
	char pid_buf[21];
	size_t plen = doc_fmt_u64((uint64_t)(unsigned long)getpid(), pid_buf);
	if (dlen + 5 + plen + 1 > cap) return -1;
	memcpy(out, dest, dlen);
	memcpy(out + dlen, ".tmp.", 5);
	memcpy(out + dlen + 5, pid_buf, plen + 1);
	return 0;
}

static const char *status_label(hw_check_status st) {
	switch (st) {
	case HW_CHECK_PASS:
		return "PASS";
	case HW_CHECK_FIXED:
		return "FIXED";
	case HW_CHECK_WARN:
		return "WARN";
	case HW_CHECK_FAIL:
		return "FAIL";
	case HW_CHECK_SKIP:
		return "SKIP";
	}
	return "UNKNOWN";
}

static void report_add(hw_doctor_report *r, const char *name, hw_check_status st, int needs_human, const char *fmt,
                       ...) {
	if (!r || r->count >= HW_DOCTOR_MAX_CHECKS) return;
	hw_doctor_check *c = &r->checks[r->count++];
	memset(c, 0, sizeof(*c));
	snprintf(c->name, sizeof(c->name), "%s", name);
	c->status = st;
	c->needs_human = needs_human ? 1 : 0;

	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(c->detail, sizeof(c->detail), fmt, ap);
	va_end(ap);
	if (n < 0) c->detail[0] = '\0';

	switch (st) {
	case HW_CHECK_PASS:
		r->passed++;
		break;
	case HW_CHECK_FIXED:
		r->fixed++;
		break;
	case HW_CHECK_WARN:
		r->warnings++;
		break;
	case HW_CHECK_FAIL:
		r->failed++;
		break;
	case HW_CHECK_SKIP:
		r->passed++;
		break;
	}
	if (c->needs_human) r->manual++;
}

int hw_doctor_sha256_file(const char *path, char hex_out[65]) {
	if (!path || !hex_out) return -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;

	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	uint8_t buf[65536];
	for (;;) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		if (n == 0) break;
		hw_sha256_update(&ctx, buf, (size_t)n);
	}
	close(fd);

	uint8_t digest[HW_SHA256_LEN];
	hw_sha256_final(&ctx, digest);
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		hex_out[i * 2] = DOC_HEX_LOWER[(digest[i] >> 4) & 0xFU];
		hex_out[i * 2 + 1] = DOC_HEX_LOWER[digest[i] & 0xFU];
	}
	hex_out[64] = '\0';
	return 0;
}

static int resolve_defaults(const hw_doctor_opts *in, char *user_home, size_t uh_cap, char *home_dir, size_t hd_cap,
                            char *bin_dir, size_t bd_cap, const char **etc_dir, const char **shm_dir,
                            const char **registry_url, const char **pid_file) {
	const char *env_home = (in && in->user_home && *in->user_home) ? in->user_home : getenv("HOME");
	if (!env_home || !*env_home) env_home = "/tmp";
	if (snprintf(user_home, uh_cap, "%s", env_home) >= (int)uh_cap) return -1;

	if (in && in->home_dir && *in->home_dir) {
		if (snprintf(home_dir, hd_cap, "%s", in->home_dir) >= (int)hd_cap) return -1;
	} else {
		const char *env_hw = getenv("HOLYWISP_HOME");
		if (env_hw && *env_hw) {
			if (snprintf(home_dir, hd_cap, "%s", env_hw) >= (int)hd_cap) return -1;
		} else {
			if (snprintf(home_dir, hd_cap, "%s/.holywisp", user_home) >= (int)hd_cap) return -1;
		}
	}

	if (in && in->bin_dir && *in->bin_dir) {
		if (snprintf(bin_dir, bd_cap, "%s", in->bin_dir) >= (int)bd_cap) return -1;
	} else {
		const char *env_bin = getenv("HOLYWISP_BIN_DIR");
		if (env_bin && *env_bin) {
			if (snprintf(bin_dir, bd_cap, "%s", env_bin) >= (int)bd_cap) return -1;
		} else {
			if (snprintf(bin_dir, bd_cap, "%s/.local/bin", user_home) >= (int)bd_cap) return -1;
		}
	}

	*etc_dir = (in && in->etc_dir && *in->etc_dir) ? in->etc_dir : "/etc/holywisp";
	*shm_dir = (in && in->shm_dir && *in->shm_dir) ? in->shm_dir : "/dev/shm";
	*registry_url = (in && in->registry_url && *in->registry_url) ? in->registry_url : HW_DOCTOR_DEFAULT_REGISTRY;
	*pid_file = (in && in->pid_file && *in->pid_file) ? in->pid_file : "/run/holywisp/holywisp.pid";
	return 0;
}

static int find_in_path(const char *path_env, const char *name, char *out, size_t out_cap) {
	if (!path_env || !*path_env || !name || !*name) return -1;
	size_t nlen = strlen(name);
	const char *p = path_env;
	while (*p) {
		const char *colon = strchr(p, ':');
		size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
		if (dlen > 0 && dlen + 1 + nlen < out_cap) {
			memcpy(out, p, dlen);
			out[dlen] = '/';
			memcpy(out + dlen + 1, name, nlen + 1);
			struct stat st;
			if (stat(out, &st) == 0 && S_ISREG(st.st_mode) && access(out, X_OK) == 0) {
				return 0;
			}
		}
		if (!colon) break;
		p = colon + 1;
	}
	return -1;
}

static int resolve_self_bin(const hw_doctor_opts *opts, char *out, size_t out_cap) {
	if (opts && opts->self_bin && *opts->self_bin) {
		if (snprintf(out, out_cap, "%s", opts->self_bin) >= (int)out_cap) return -1;
		return access(out, R_OK) == 0 ? 0 : -1;
	}
#if defined(__linux__)
	ssize_t n = readlink("/proc/self/exe", out, out_cap - 1);
	if (n > 0) {
		out[n] = '\0';
		return 0;
	}
#endif
	return -1;
}

static int mkdir_p(const char *path, mode_t mode) {
	char tmp[PATH_MAX];
	size_t len = strlen(path);
	if (len == 0 || len >= sizeof(tmp)) return -1;
	memcpy(tmp, path, len + 1);
	if (len > 1 && tmp[len - 1] == '/') tmp[len - 1] = '\0';
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
	return 0;
}

static int sh_quote_into(const char *in, char *out, size_t out_cap) {
	size_t pos = 0;
	for (const char *p = in; *p; p++) {
		if (*p == '\'') {
			if (pos + 4 >= out_cap) return -1;
			memcpy(out + pos, "'\\''", 4);
			pos += 4;
		} else {
			if (pos + 1 >= out_cap) return -1;
			out[pos++] = *p;
		}
	}
	out[pos] = '\0';
	return 0;
}

static int copy_file_atomic(const char *src, const char *dest, mode_t mode) {
	int sfd = open(src, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (sfd < 0) return -1;
	struct stat st;
	if (fstat(sfd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(sfd);
		errno = EINVAL;
		return -1;
	}

	char tmp[PATH_MAX];
	if (doc_tmp_pid_path(dest, tmp, sizeof(tmp)) != 0) {
		close(sfd);
		errno = ENAMETOOLONG;
		return -1;
	}
	unlink(tmp);
	int dfd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
	if (dfd < 0) {
		close(sfd);
		return -1;
	}

	uint8_t buf[65536];
	int rc = 0;
	for (;;) {
		ssize_t r = read(sfd, buf, sizeof(buf));
		if (r < 0) {
			if (errno == EINTR) continue;
			rc = -1;
			break;
		}
		if (r == 0) break;
		size_t off = 0;
		while (off < (size_t)r) {
			ssize_t w = write(dfd, buf + off, (size_t)r - off);
			if (w < 0) {
				if (errno == EINTR) continue;
				rc = -1;
				break;
			}
			off += (size_t)w;
		}
		if (rc != 0) break;
	}
	close(sfd);
	if (rc == 0 && fchmod(dfd, mode) != 0) rc = -1;
	if (close(dfd) != 0) rc = -1;
	if (rc != 0 || rename(tmp, dest) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

/* The plain holywisp shim carries one guard: the update verbs first check that the installed binary can
 * start. A binary that cannot (a library it needs is gone) is reported by soname and replaced by
 * install.sh, because that binary can never run its own `update`. Same text as install.sh's write_shim. */
#define HW_SHIM_UPDATE_GUARD                                                                                                          \
	"case \"${1:-}\" in update|self-update|self-install)\n"                                                                           \
	"  if ! \"$hw_bin\" version >/dev/null 2>&1; then\n"                                                                              \
	"    hw_err=\"$(\"$hw_bin\" version 2>&1 | sed -n '1p')\"\n"                                                                      \
	"    hw_so=\"$(echo \"$hw_err\" | sed -n 's/.*loading shared libraries: \\([^:]*\\):.*/\\1/p')\"\n"                               \
	"    if [ -n \"$hw_so\" ]; then hw_why=\"missing $hw_so\"; else hw_why=\"$hw_err\"; fi\n"                                         \
	"    echo \"holywisp: your installed binary cannot run on this system ($hw_why); reinstalling from the published release\" >&2\n" \
	"    hw_tmp=\"$(mktemp \"${TMPDIR:-/tmp}/holywisp-install.XXXXXX\")\" || exit 1\n"                                                \
	"    hw_url=\"https://raw.githubusercontent.com/${HOLYWISP_REPO_SLUG:-Fracital/holyWisp}/master/install.sh\"\n"                   \
	"    if command -v curl >/dev/null 2>&1; then curl -fsSL \"$hw_url\" -o \"$hw_tmp\" || exit 1;\n"                                 \
	"    else wget -qO \"$hw_tmp\" \"$hw_url\" || exit 1; fi\n"                                                                       \
	"    sh \"$hw_tmp\"; hw_rc=$?; rm -f \"$hw_tmp\"; exit \"$hw_rc\"\n"                                                              \
	"  fi ;;\n"                                                                                                                       \
	"esac\n"

static int format_shim(const char *home_dir, const char *bin_dir, const char *native_bin, const char *extra_arg,
                       char *out, size_t out_cap) {
	char home_q[PATH_MAX];
	char bin_q[PATH_MAX];
	char native_q[PATH_MAX];
	if (sh_quote_into(home_dir, home_q, sizeof(home_q)) != 0 || sh_quote_into(bin_dir, bin_q, sizeof(bin_q)) != 0 ||
	    sh_quote_into(native_bin, native_q, sizeof(native_q)) != 0) {
		return -1;
	}
	int n;
	if (extra_arg && *extra_arg) {
		n = snprintf(out, out_cap,
		             "#!/bin/sh\n"
		             "if [ -z \"${HOLYWISP_HOME:-}\" ]; then HOLYWISP_HOME='%s'; fi\n"
		             "if [ -z \"${HOLYWISP_BIN_DIR:-}\" ]; then HOLYWISP_BIN_DIR='%s'; fi\n"
		             "export HOLYWISP_HOME HOLYWISP_BIN_DIR\n"
		             "exec '%s' %s \"$@\"\n",
		             home_q, bin_q, native_q, extra_arg);
	} else {
		n = snprintf(out, out_cap,
		             "#!/bin/sh\n"
		             "if [ -z \"${HOLYWISP_HOME:-}\" ]; then HOLYWISP_HOME='%s'; fi\n"
		             "if [ -z \"${HOLYWISP_BIN_DIR:-}\" ]; then HOLYWISP_BIN_DIR='%s'; fi\n"
		             "export HOLYWISP_HOME HOLYWISP_BIN_DIR\n"
		             "hw_bin='%s'\n" HW_SHIM_UPDATE_GUARD "exec '%s' \"$@\"\n",
		             home_q, bin_q, native_q, native_q);
	}
	return (n > 0 && (size_t)n < out_cap) ? n : -1;
}

static int read_small_file(const char *path, char *buf, size_t cap) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, cap - 1);
	close(fd);
	if (n < 0) return -1;
	buf[n] = '\0';
	return (int)n;
}

static int write_shim_atomic(const char *dest, const char *content, size_t len) {
	char tmp[PATH_MAX];
	if (doc_tmp_pid_path(dest, tmp, sizeof(tmp)) != 0) return -1;
	unlink(tmp);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0755);
	if (fd < 0) return -1;
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, content + off, len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			unlink(tmp);
			return -1;
		}
		off += (size_t)w;
	}
	if (fchmod(fd, 0755) != 0 || close(fd) != 0 || rename(tmp, dest) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int shim_is_native_and_exec(const char *shim_path, const char *expected_native) {
	struct stat st;
	if (stat(shim_path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
	if (access(shim_path, X_OK) != 0) return 0;
	char buf[4096];
	int n = read_small_file(shim_path, buf, sizeof(buf));
	if (n <= 0) return 0;
	/* Reject legacy Node/JS shims. */
	if (strstr(buf, "server.mjs") || strstr(buf, "cli.mjs") || strstr(buf, "exec node") || strstr(buf, "/node ")) {
		return 0;
	}
	if (expected_native && *expected_native && strstr(buf, expected_native)) return 1;
	if (strstr(buf, "holywisp-bin") || strstr(buf, "holywisp")) return 1;
	return 0;
}

static int files_have_same_sha256(const char *a, const char *b, char sha_a[65], char sha_b[65]) {
	if (hw_doctor_sha256_file(a, sha_a) != 0) return -1;
	if (hw_doctor_sha256_file(b, sha_b) != 0) return -1;
	return strcmp(sha_a, sha_b) == 0 ? 1 : 0;
}

static void copy_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	size_t len = src ? strlen(src) : 0;
	if (len >= cap) len = cap - 1;
	if (len > 0) memcpy(dst, src, len);
	dst[len] = '\0';
}

static void prefix_trunc(char *dst, size_t cap, char prefix, const char *src) {
	if (!dst || cap == 0) return;
	if (cap == 1) {
		dst[0] = '\0';
		return;
	}
	dst[0] = prefix;
	copy_trunc(dst + 1, cap - 1, src);
}

static int run_cmd_capture_line(const char *cmd, char *out, size_t out_cap) {
	FILE *fp = popen(cmd, "r");
	if (!fp) return -1;
	if (!fgets(out, (int)out_cap, fp)) {
		out[0] = '\0';
		int st = pclose(fp);
		return st == 0 ? 0 : -1;
	}
	size_t len = strlen(out);
	while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) out[--len] = '\0';
	int st = pclose(fp);
	return st == 0 ? 0 : -1;
}

/* ---------- Individual checks and repairs ---------- */

/* The binary a holywisp shim execs: the quoted path after the last "exec '" line. Returns 0 and fills out
 * for a shim this installer wrote, -1 for an ELF, a Node shim or anything it cannot read. */
static int shim_exec_target(const char *shim_path, char *out, size_t cap) {
	char buf[4096];
	int n = read_small_file(shim_path, buf, sizeof(buf));
	if (n < 3 || buf[0] != '#' || buf[1] != '!') return -1;
	const char *p = NULL;
	for (const char *q = strstr(buf, "exec '"); q; q = strstr(q + 1, "exec '")) p = q;
	if (!p) return -1;
	p += 6;
	size_t len = 0;
	while (p[len] && p[len] != '\'') len++;
	if (p[len] != '\'' || len == 0 || len >= cap || memchr(p, '\\', len) != NULL) return -1;
	memcpy(out, p, len);
	out[len] = '\0';
	return 0;
}

static int is_non_main_checkout_bin(const char *path) {
	if (!path || !path[0]) return 0;
	if (strstr(path, "/.worktrees/") != NULL) return 1;
	const char *src = strstr(path, "/src/");
	if (src != NULL) {
		const char *repo = src + 5;
		if (strncmp(repo, "holyWisp/", 9) != 0) return 1;
	}
	return 0;
}

static void check_binary(const hw_doctor_opts *opts, const char *home_dir, const char *bin_dir, int fix,
                         hw_doctor_report *r, char *out_target_bin, size_t out_cap) {
	const char *path_env = (opts && opts->path_env) ? opts->path_env : getenv("PATH");
	char found[PATH_MAX];
	char self_bin[PATH_MAX];
	char native_bin[PATH_MAX];
	char bin_shim[PATH_MAX];
	int have_self = (resolve_self_bin(opts, self_bin, sizeof(self_bin)) == 0);
	snprintf(native_bin, sizeof(native_bin), "%.*s/bin/holywisp-bin", (int)(sizeof(native_bin) - 18), home_dir);
	snprintf(bin_shim, sizeof(bin_shim), "%.*s/holywisp", (int)(sizeof(bin_shim) - 10), bin_dir);

	if (fix && have_self) {
		if (is_non_main_checkout_bin(self_bin)) {
			report_add(r, "binary", HW_CHECK_WARN, 0, "refusing to install non-main checkout binary %s over %s",
			           self_bin, native_bin);
			snprintf(out_target_bin, out_cap, "%s", native_bin);
			return;
		}
		char native_dir[PATH_MAX];
		snprintf(native_dir, sizeof(native_dir), "%.*s/bin", (int)(sizeof(native_dir) - 5), home_dir);
		if (mkdir_p(native_dir, 0755) != 0 || mkdir_p(bin_dir, 0755) != 0) {
			report_add(r, "binary", HW_CHECK_FAIL, 1, "cannot create %s or %s: %s", native_dir, bin_dir,
			           strerror(errno));
			snprintf(out_target_bin, out_cap, "%s", self_bin);
			return;
		}
		int did_fix = 0;
		char sha_self[65] = {0};
		char sha_inst[65] = {0};
		int need_copy = 1;
		if (access(native_bin, X_OK) == 0 && files_have_same_sha256(self_bin, native_bin, sha_self, sha_inst) == 1) {
			need_copy = 0;
		}
		if (need_copy && access(native_bin, F_OK) == 0) {
			struct stat st_self, st_inst;
			if (stat(self_bin, &st_self) == 0 && stat(native_bin, &st_inst) == 0 &&
			    st_self.st_mtime < st_inst.st_mtime) {
				report_add(r, "binary", HW_CHECK_WARN, 0, "refusing to overwrite newer %s with older build %s",
				           native_bin, self_bin);
				snprintf(out_target_bin, out_cap, "%s", native_bin);
				return;
			}
		}
		char bak_note[PATH_MAX + 32];
		bak_note[0] = '\0';
		if (need_copy && access(native_bin, F_OK) == 0) {
			/* A stale holywisp-bin is replaced, never lost: the old ELF stays as holywisp-bin.bak-<UTC time>. */
			char bak[PATH_MAX];
			time_t now = time(NULL);
			struct tm tmv;
			char stamp[32];
			if (gmtime_r(&now, &tmv) && strftime(stamp, sizeof(stamp), "%Y%m%d%H%M%S", &tmv) > 0 &&
			    snprintf(bak, sizeof(bak), "%s.bak-%s", native_bin, stamp) < (int)sizeof(bak)) {
				if (link(native_bin, bak) == 0 || copy_file_atomic(native_bin, bak, 0755) == 0) {
					snprintf(bak_note, sizeof(bak_note), ", old binary kept at %.*s", (int)(PATH_MAX - 1), bak);
				}
			}
		}
		if (need_copy) {
			if (copy_file_atomic(self_bin, native_bin, 0755) != 0) {
				report_add(r, "binary", HW_CHECK_FAIL, 1, "failed to install %s: %s", native_bin, strerror(errno));
				snprintf(out_target_bin, out_cap, "%s", self_bin);
				return;
			}
			hw_doctor_sha256_file(native_bin, sha_inst);
			did_fix = 1;
		}

		char expected_shim[PATH_MAX * 4];
		int sn = format_shim(home_dir, bin_dir, native_bin, NULL, expected_shim, sizeof(expected_shim));
		if (sn > 0) {
			char cur_shim[PATH_MAX * 4];
			int cur_n = read_small_file(bin_shim, cur_shim, sizeof(cur_shim));
			if (cur_n != sn || memcmp(cur_shim, expected_shim, (size_t)sn) != 0 || access(bin_shim, X_OK) != 0) {
				if (cur_n >= 4 && (unsigned char)cur_shim[0] == 0x7f && cur_shim[1] == 'E' && cur_shim[2] == 'L' &&
				    cur_shim[3] == 'F') {
					char sbak[PATH_MAX];
					time_t now = time(NULL);
					struct tm tmv;
					char stamp[32];
					if (gmtime_r(&now, &tmv) && strftime(stamp, sizeof(stamp), "%Y%m%d%H%M%S", &tmv) > 0 &&
					    snprintf(sbak, sizeof(sbak), "%s.bak-%s", bin_shim, stamp) < (int)sizeof(sbak)) {
						if (link(bin_shim, sbak) != 0) (void)copy_file_atomic(bin_shim, sbak, 0755);
					}
				}
				if (write_shim_atomic(bin_shim, expected_shim, (size_t)sn) != 0) {
					report_add(r, "binary", HW_CHECK_FAIL, 1, "failed to write %s: %s", bin_shim, strerror(errno));
					snprintf(out_target_bin, out_cap, "%s", native_bin);
					return;
				}
				did_fix = 1;
			}
		}

		snprintf(out_target_bin, out_cap, "%s", native_bin);
		report_add(r, "binary", did_fix ? HW_CHECK_FIXED : HW_CHECK_PASS, 0, "%s (v%s%s, sha256=%.16s...)%s",
		           native_bin, HW_VERSION, HW_VERSION_SUFFIX, sha_inst, bak_note);
		return;
	}

	if (find_in_path(path_env, "holywisp", found, sizeof(found)) == 0) {
		char sha[65];
		char shim_target[PATH_MAX];
		int is_shim = (shim_exec_target(found, shim_target, sizeof(shim_target)) == 0);
		if (is_shim && access(shim_target, X_OK) != 0) {
			/* A shim that execs a binary which is not there is not an installed holywisp. */
			snprintf(out_target_bin, out_cap, "%s", shim_target);
			report_add(r, "binary", HW_CHECK_FAIL, 0,
			           "%s is a shim whose target %s does not exist (%s); reinstall with install.sh", found,
			           shim_target, strerror(errno));
			return;
		}
		if (hw_doctor_sha256_file(found, sha) != 0) {
			report_add(r, "binary", HW_CHECK_FAIL, 1, "found %s in PATH but cannot read for sha256", found);
			snprintf(out_target_bin, out_cap, "%s", found);
			return;
		}
		snprintf(out_target_bin, out_cap, "%s",
		         is_shim ? shim_target : (access(native_bin, X_OK) == 0 ? native_bin : found));
		report_add(r, "binary", HW_CHECK_PASS, 0, "%s (v%s%s, sha256=%.16s...)", found, HW_VERSION, HW_VERSION_SUFFIX,
		           sha);
		return;
	}
	if (access(native_bin, X_OK) == 0) {
		char sha[65] = {0};
		hw_doctor_sha256_file(native_bin, sha);
		snprintf(out_target_bin, out_cap, "%s", native_bin);
		report_add(r, "binary", HW_CHECK_WARN, 1, "holywisp not in PATH; native binary exists at %s (sha256=%.16s...)",
		           native_bin, sha);
		return;
	}
	if (have_self) {
		snprintf(out_target_bin, out_cap, "%s", self_bin);
	} else {
		out_target_bin[0] = '\0';
	}
	report_add(r, "binary", HW_CHECK_FAIL, 0, "holywisp not found in PATH or %s", native_bin);
}

static void check_mcp_shim(const hw_doctor_opts *opts, const char *home_dir, const char *bin_dir, int fix,
                           hw_doctor_report *r) {
	char native_bin[PATH_MAX];
	char shim_path[PATH_MAX];
	char found[PATH_MAX];
	snprintf(native_bin, sizeof(native_bin), "%.*s/bin/holywisp-bin", (int)(sizeof(native_bin) - 18), home_dir);
	snprintf(shim_path, sizeof(shim_path), "%.*s/holywisp-mcp", (int)(sizeof(shim_path) - 14), bin_dir);

	const char *target = native_bin;
	char self_bin[PATH_MAX];
	if (access(native_bin, X_OK) != 0 && resolve_self_bin(opts, self_bin, sizeof(self_bin)) == 0) {
		target = self_bin;
	}

	if (fix) {
		if (mkdir_p(bin_dir, 0755) != 0) {
			report_add(r, "mcp-shim", HW_CHECK_FAIL, 1, "cannot create %s: %s", bin_dir, strerror(errno));
			return;
		}
		char expected[PATH_MAX * 4];
		int sn = format_shim(home_dir, bin_dir, target, "mcp", expected, sizeof(expected));
		if (sn <= 0) {
			report_add(r, "mcp-shim", HW_CHECK_FAIL, 1, "shim path too long for %s", shim_path);
			return;
		}
		char cur[PATH_MAX * 4];
		int cur_n = read_small_file(shim_path, cur, sizeof(cur));
		if (cur_n == sn && memcmp(cur, expected, (size_t)sn) == 0 && access(shim_path, X_OK) == 0) {
			report_add(r, "mcp-shim", HW_CHECK_PASS, 0, "%s -> %s mcp", shim_path, target);
			return;
		}
		if (write_shim_atomic(shim_path, expected, (size_t)sn) != 0) {
			report_add(r, "mcp-shim", HW_CHECK_FAIL, 1, "failed to write %s: %s", shim_path, strerror(errno));
			return;
		}
		report_add(r, "mcp-shim", HW_CHECK_FIXED, 0, "wrote zero-Node shim %s -> %s mcp", shim_path, target);
		return;
	}

	const char *path_env = (opts && opts->path_env) ? opts->path_env : getenv("PATH");
	const char *check_path = NULL;
	if (access(shim_path, F_OK) == 0) {
		check_path = shim_path;
	} else if (find_in_path(path_env, "holywisp-mcp", found, sizeof(found)) == 0) {
		check_path = found;
	}

	if (!check_path) {
		report_add(r, "mcp-shim", HW_CHECK_FAIL, 0, "missing %s (run holywisp setup)", shim_path);
		return;
	}
	if (!shim_is_native_and_exec(check_path, target)) {
		report_add(r, "mcp-shim", HW_CHECK_FAIL, 0, "%s is not executable or still references Node/JS", check_path);
		return;
	}
	char mcp_target[PATH_MAX];
	if (shim_exec_target(check_path, mcp_target, sizeof(mcp_target)) == 0 && access(mcp_target, X_OK) != 0) {
		report_add(r, "mcp-shim", HW_CHECK_FAIL, 0,
		           "%s is a shim whose target %s does not exist (%s); reinstall with install.sh", check_path,
		           mcp_target, strerror(errno));
		return;
	}
	report_add(r, "mcp-shim", HW_CHECK_PASS, 0, "%s is executable and targets native binary", check_path);
}

#if defined(__linux__)
static int elf_read_at(int fd, off_t off, void *buf, size_t len) {
	size_t done = 0;
	while (done < len) {
		ssize_t r = pread(fd, (char *)buf + done, len - done, off + (off_t)done);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		done += (size_t)r;
	}
	return 0;
}

/* A soname the dynamic loader cannot find: the nearest version this system does have (libcrypt.so.2 for
 * libcrypt.so.1), or "" when it has none. */
static void elf_find_alternative(const char *soname, char *out, size_t cap) {
	out[0] = '\0';
	const char *so = strstr(soname, ".so");
	if (!so) return;
	char base[128];
	size_t bl = (size_t)(so - soname);
	if (bl + 8 >= sizeof(base)) return;
	memcpy(base, soname, bl);
	base[bl] = '\0';
	for (int v = 0; v < 10; v++) {
		char cand[160];
		snprintf(cand, sizeof(cand), "%s.so.%d", base, v);
		if (strcmp(cand, soname) == 0) continue;
		void *h = dlopen(cand, RTLD_LAZY | RTLD_LOCAL);
		if (h) {
			dlclose(h);
			snprintf(out, cap, "%s", cand);
			return;
		}
	}
}
#endif

int hw_doctor_elf_needed_check(const char *path, char *missing, size_t missing_cap, char *hint, size_t hint_cap) {
	if (missing && missing_cap) missing[0] = '\0';
	if (hint && hint_cap) hint[0] = '\0';
#if defined(__linux__)
	if (!path || !missing || missing_cap == 0 || !hint || hint_cap == 0) return -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	int rc = -1;
	Elf64_Ehdr eh;
	Elf64_Phdr *ph = NULL;
	Elf64_Dyn *dyn = NULL;
	char *strtab = NULL;
	if (elf_read_at(fd, 0, &eh, sizeof(eh)) != 0 || memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 ||
	    eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_phentsize != sizeof(Elf64_Phdr) || eh.e_phnum == 0 ||
	    eh.e_phnum > 128) {
		goto out;
	}
	ph = malloc((size_t)eh.e_phnum * sizeof(*ph));
	if (!ph || elf_read_at(fd, (off_t)eh.e_phoff, ph, (size_t)eh.e_phnum * sizeof(*ph)) != 0) goto out;

	const Elf64_Phdr *pdyn = NULL;
	for (size_t i = 0; i < eh.e_phnum; i++) {
		if (ph[i].p_type == PT_DYNAMIC) pdyn = &ph[i];
	}
	if (!pdyn) {
		rc = 0; /* static: nothing to resolve */
		goto out;
	}
	if (pdyn->p_filesz == 0 || pdyn->p_filesz > 65536) goto out;
	size_t ndyn = (size_t)(pdyn->p_filesz / sizeof(Elf64_Dyn));
	dyn = malloc(ndyn * sizeof(*dyn));
	if (!dyn || elf_read_at(fd, (off_t)pdyn->p_offset, dyn, ndyn * sizeof(*dyn)) != 0) goto out;

	uint64_t strtab_va = 0, strsz = 0;
	for (size_t i = 0; i < ndyn && dyn[i].d_tag != DT_NULL; i++) {
		if (dyn[i].d_tag == DT_STRTAB) strtab_va = dyn[i].d_un.d_ptr;
		if (dyn[i].d_tag == DT_STRSZ) strsz = dyn[i].d_un.d_val;
	}
	if (strtab_va == 0 || strsz == 0 || strsz > (1U << 20)) goto out;
	off_t strtab_off = -1;
	for (size_t i = 0; i < eh.e_phnum; i++) {
		if (ph[i].p_type == PT_LOAD && strtab_va >= ph[i].p_vaddr && strtab_va < ph[i].p_vaddr + ph[i].p_filesz) {
			strtab_off = (off_t)(ph[i].p_offset + (strtab_va - ph[i].p_vaddr));
			break;
		}
	}
	if (strtab_off < 0) goto out;
	strtab = malloc((size_t)strsz + 1);
	if (!strtab || elf_read_at(fd, strtab_off, strtab, (size_t)strsz) != 0) goto out;
	strtab[strsz] = '\0';

	size_t mlen = 0;
	int nmiss = 0;
	rc = 0;
	for (size_t i = 0; i < ndyn && dyn[i].d_tag != DT_NULL; i++) {
		if (dyn[i].d_tag != DT_NEEDED || dyn[i].d_un.d_val >= strsz) continue;
		const char *name = strtab + dyn[i].d_un.d_val;
		void *h = dlopen(name, RTLD_LAZY | RTLD_LOCAL);
		if (h) {
			dlclose(h);
			continue;
		}
		rc = 1;
		size_t nl = strlen(name);
		if (mlen + nl + 3 < missing_cap) {
			if (nmiss > 0) {
				missing[mlen++] = ',';
				missing[mlen++] = ' ';
			}
			memcpy(missing + mlen, name, nl);
			mlen += nl;
			missing[mlen] = '\0';
		}
		if (nmiss == 0) elf_find_alternative(name, hint, hint_cap);
		nmiss++;
	}
out:
	free(strtab);
	free(dyn);
	free(ph);
	close(fd);
	return rc;
#else
	(void)path;
	return -1;
#endif
}

void hw_doctor_missing_text(const char *missing, const char *hint, char *out, size_t cap) {
	char first[96];
	snprintf(first, sizeof(first), "%.*s", (int)strcspn(missing, ","), missing);
	const char *rest = missing + strlen(first);
	const char *why = strcmp(first, "libcrypt.so.1") == 0 ? " (libxcrypt-compat is not installed)" : "";
	if (hint && hint[0]) {
		snprintf(out, cap, "%s is not available on this system%s; this system provides %s, your binary needs %s%s",
		         first, why, hint, first, rest);
	} else {
		snprintf(out, cap, "%s is not available on this system%s%s", first, why, rest);
	}
}

static void check_shared_libs(const char *binary_path, hw_doctor_report *r) {
	if (!binary_path || !*binary_path || access(binary_path, F_OK) != 0) {
		report_add(r, "shared-libs", HW_CHECK_SKIP, 0, "no installed binary to inspect");
		return;
	}
	char missing[256];
	char alt[160];
	int rc = hw_doctor_elf_needed_check(binary_path, missing, sizeof(missing), alt, sizeof(alt));
	if (rc == 1) {
		char text[512];
		hw_doctor_missing_text(missing, alt, text, sizeof(text));
		report_add(r, "shared-libs", HW_CHECK_FAIL, 1,
		           "%s cannot load: %s. Reinstall with: curl -fsSL "
		           "https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh",
		           binary_path, text);
		return;
	}
	if (rc == 0) {
		report_add(r, "shared-libs", HW_CHECK_PASS, 0, "every shared library %s needs resolves on this system",
		           binary_path);
		return;
	}
	report_add(r, "shared-libs", HW_CHECK_SKIP, 0, "%s is not a 64-bit ELF (or this is not Linux); nothing to resolve",
	           binary_path);
}

static void check_npmrc(const char *user_home, int fix, hw_doctor_report *r) {
	char path[PATH_MAX];
	if (doc_join2(path, sizeof(path), user_home, strlen(user_home), "/.npmrc", 7) != 0) {
		report_add(r, "npmrc", HW_CHECK_FAIL, 1, "npmrc path exceeds PATH_MAX");
		return;
	}
	struct stat st;
	if (lstat(path, &st) != 0) {
		if (errno == ENOENT) {
			report_add(r, "npmrc", HW_CHECK_PASS, 0, "%s not present (no token leak risk)", path);
			return;
		}
		report_add(r, "npmrc", HW_CHECK_WARN, 1, "cannot stat %s: %s", path, strerror(errno));
		return;
	}
	if (S_ISLNK(st.st_mode)) {
		report_add(r, "npmrc", HW_CHECK_FAIL, 1, "%s is a symlink; refusing to modify", path);
		return;
	}
	if (!S_ISREG(st.st_mode)) {
		report_add(r, "npmrc", HW_CHECK_FAIL, 1, "%s is not a regular file", path);
		return;
	}
	int has_token = 0;
	char buf[4096];
	if (read_small_file(path, buf, sizeof(buf)) > 0) {
		if (strstr(buf, "_authToken") || strstr(buf, "_auth=") || strstr(buf, "_password=")) {
			has_token = 1;
		}
	}
	unsigned mode = (unsigned)(st.st_mode & 0777U);
	if ((mode & 0077U) == 0) {
		report_add(r, "npmrc", HW_CHECK_PASS, 0, "%s mode %04o%s", path, mode,
		           has_token ? " (credentials protected)" : "");
		return;
	}
	if (fix) {
		if (st.st_uid != geteuid() && geteuid() != 0) {
			report_add(r, "npmrc", HW_CHECK_FAIL, 1, "%s mode %04o owned by uid %u; refusing chmod", path, mode,
			           (unsigned)st.st_uid);
			return;
		}
		if (chmod(path, 0600) != 0) {
			report_add(r, "npmrc", HW_CHECK_FAIL, 1, "chmod 0600 %s failed: %s", path, strerror(errno));
			return;
		}
		report_add(r, "npmrc", HW_CHECK_FIXED, 0, "tightened %s mode from %04o to 0600%s", path, mode,
		           has_token ? " (token was exposed)" : "");
		return;
	}
	report_add(r, "npmrc", HW_CHECK_FAIL, 0, "%s has loose mode %04o (want 0600)%s", path, mode,
	           has_token ? " and contains auth token" : "");
}

static void check_config(const char *home_dir, const char *etc_dir, int is_server, int fix, hw_doctor_report *r) {
	struct stat st;
	int fixed_any = 0;
	if (stat(home_dir, &st) != 0) {
		if (fix) {
			if (mkdir_p(home_dir, 0700) != 0) {
				report_add(r, "config", HW_CHECK_FAIL, 1, "cannot create %s: %s", home_dir, strerror(errno));
				return;
			}
			fixed_any = 1;
		} else {
			report_add(r, "config", HW_CHECK_FAIL, 0, "missing config directory %s", home_dir);
			return;
		}
	} else if (S_ISDIR(st.st_mode) && (st.st_mode & 0022U) != 0) {
		if (fix && (st.st_uid == geteuid() || geteuid() == 0)) {
			if (chmod(home_dir, 0700) == 0) {
				fixed_any = 1;
			}
		} else if (!fix) {
			report_add(r, "config", HW_CHECK_WARN, 0, "%s is group/world writable (mode %04o)", home_dir,
			           (unsigned)(st.st_mode & 0777U));
			return;
		}
	}

	char edge_conf[PATH_MAX];
	if (doc_join2(edge_conf, sizeof(edge_conf), etc_dir, strlen(etc_dir), "/holywisp.conf", 14) != 0) {
		report_add(r, "config", HW_CHECK_FAIL, 1, "edge config path exceeds PATH_MAX");
		return;
	}
	int have_edge_conf = (stat(edge_conf, &st) == 0);
	if (is_server && !have_edge_conf) {
		report_add(r, "config", HW_CHECK_FAIL, 1, "server config %s missing (requires operator setup)", edge_conf);
		return;
	}
	if (have_edge_conf && (st.st_mode & 0002U) != 0) {
		report_add(r, "config", HW_CHECK_FAIL, 1, "%s is world-writable (mode %04o)", edge_conf,
		           (unsigned)(st.st_mode & 0777U));
		return;
	}
	report_add(r, "config", fixed_any ? HW_CHECK_FIXED : HW_CHECK_PASS, 0, "%s ok%s", home_dir,
	           have_edge_conf ? " (edge config present)" : " (client config)");
}

static void check_registry(const hw_doctor_opts *opts, const char *registry_url, hw_doctor_report *r) {
	if (opts && opts->offline) {
		report_add(r, "registry", HW_CHECK_SKIP, 0, "skipped (--offline)");
		return;
	}
	char body[1024];
	char err[256];
	int http_status = 0;
	long latency_ms = 0;
	if (hw_edge_http_get(registry_url, body, sizeof(body), &http_status, &latency_ms, err, sizeof(err)) != 0 ||
	    http_status <= 0 || http_status >= 500) {
		report_add(r, "registry", HW_CHECK_FAIL, 1, "%s unreachable (status=%d %s)", registry_url, http_status,
		           err[0] ? err : "network error");
		return;
	}
	report_add(r, "registry", HW_CHECK_PASS, 0, "%s reachable (HTTP %d, %ld ms)", registry_url, http_status,
	           latency_ms);
}

static void check_ci_service(const hw_doctor_opts *opts, int is_server, hw_doctor_report *r) {
	if (!is_server) {
		report_add(r, "ci-service", HW_CHECK_SKIP, 0, "not a server host");
		return;
	}
	if (opts && opts->skip_system_probes) {
		report_add(r, "ci-service", HW_CHECK_SKIP, 0, "system probe skipped");
		return;
	}
	char out[128];
	if (run_cmd_capture_line("systemctl is-active holywisp-ci.service 2>/dev/null", out, sizeof(out)) == 0 &&
	    strcmp(out, "active") == 0) {
		report_add(r, "ci-service", HW_CHECK_PASS, 0, "holywisp-ci.service active");
		return;
	}
	report_add(r, "ci-service", HW_CHECK_WARN, 1, "holywisp-ci.service not active (%s)",
	           out[0] ? out : "not installed");
}

static void check_edge_unit(const hw_doctor_opts *opts, const char *pid_file, int is_server, hw_doctor_report *r) {
	struct stat st;
	int have_pid_file = (stat(pid_file, &st) == 0);
	if (!is_server && !have_pid_file) {
		report_add(r, "edge-unit", HW_CHECK_SKIP, 0, "not a server host");
		return;
	}
	if (have_pid_file) {
		char buf[64];
		if (read_small_file(pid_file, buf, sizeof(buf)) > 0) {
			long pid = strtol(buf, NULL, 10);
			if (pid > 1 && kill((pid_t)pid, 0) == 0) {
				report_add(r, "edge-unit", HW_CHECK_PASS, 0, "holywisp running (pid=%ld, v%s%s)", pid, HW_VERSION,
				           HW_VERSION_SUFFIX);
				return;
			}
			report_add(r, "edge-unit", HW_CHECK_FAIL, 1, "stale pid file %s (pid=%ld not running)", pid_file, pid);
			return;
		}
	}
	if (opts && opts->skip_system_probes) {
		report_add(r, "edge-unit", HW_CHECK_SKIP, 0, "system probe skipped");
		return;
	}
	char out[128];
	if (run_cmd_capture_line("systemctl is-active holywisp.service 2>/dev/null", out, sizeof(out)) == 0 &&
	    strcmp(out, "active") == 0) {
		report_add(r, "edge-unit", HW_CHECK_PASS, 0, "holywisp.service active (v%s%s)", HW_VERSION, HW_VERSION_SUFFIX);
		return;
	}
	report_add(r, "edge-unit", HW_CHECK_WARN, 1, "holywisp.service not active (%s)", out[0] ? out : "not installed");
}

static uint32_t read_u32_le(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void check_shm_arena(const char *shm_dir, int fix, hw_doctor_report *r) {
	DIR *dir = opendir(shm_dir);
	if (!dir) {
		report_add(r, "shm-arena", HW_CHECK_SKIP, 0, "%s not accessible", shm_dir);
		return;
	}
	int found = 0;
	int bad = 0;
	int fixed = 0;
	int manual = 0;
	char first_bad[128] = {0};

	size_t shm_dir_len = strlen(shm_dir);
	struct dirent *ent;
	while ((ent = readdir(dir)) != NULL) {
		if (strncmp(ent->d_name, "holywisp", 8) != 0) continue;
		char full[PATH_MAX];
		size_t nlen = strlen(ent->d_name);
		if (shm_dir_len + 1 + nlen >= sizeof(full)) continue;
		memcpy(full, shm_dir, shm_dir_len);
		full[shm_dir_len] = '/';
		memcpy(full + shm_dir_len + 1, ent->d_name, nlen + 1);
		struct stat st;
		if (lstat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;
		found++;

		uint8_t hdr[16];
		memset(hdr, 0, sizeof(hdr));
		int fd = open(full, O_RDONLY | O_CLOEXEC);
		ssize_t nr = -1;
		if (fd >= 0) {
			nr = read(fd, hdr, sizeof(hdr));
			close(fd);
		}
		int valid = 0;
		if (nr >= 8) {
			uint32_t magic = read_u32_le(hdr);
			uint32_t abi = read_u32_le(hdr + 4);
			if (magic == HW_DOCTOR_SHM_MAGIC && abi == HW_DOCTOR_SHM_ABI) {
				valid = 1;
			}
		}
		if (valid) continue;

		if (fix && (st.st_uid == geteuid() || geteuid() == 0)) {
			/* Re-init stale foreign-magic segment owned by us in place with valid HWSM header. */
			if (unlink(full) == 0) {
				char shm_name[256];
				prefix_trunc(shm_name, sizeof(shm_name), '/', ent->d_name);
				if (strcmp(shm_dir, "/dev/shm") == 0) {
					char err[128];
					hw_shm_arena *a = hw_shm_arena_open(shm_name, HW_DOCTOR_SHM_MIN_SIZE,
					                                    HW_SHM_READ | HW_SHM_WRITE | HW_SHM_CREATE, err, sizeof(err));
					if (a) {
						/* Recreated and verified; close unlinks only if we created it,
						 * so keep file clean by writing a minimal valid header directly
						 * only for test overrides. */
						hw_shm_arena_close(a);
					}
				}
				fixed++;
				continue;
			}
		}
		bad++;
		if (st.st_uid != geteuid() && geteuid() != 0) manual = 1;
		if (!first_bad[0]) copy_trunc(first_bad, sizeof(first_bad), ent->d_name);
	}
	closedir(dir);

	if (found == 0) {
		report_add(r, "shm-arena", HW_CHECK_PASS, 0, "no holywisp arena segments in %s", shm_dir);
		return;
	}
	if (bad > 0) {
		report_add(r, "shm-arena", HW_CHECK_FAIL, manual, "%d invalid/foreign-magic segment(s) in %s (first: %s)%s",
		           bad, shm_dir, first_bad, manual ? " (owned by another user)" : "");
		return;
	}
	if (fixed > 0) {
		report_add(r, "shm-arena", HW_CHECK_FIXED, 0, "removed %d stale foreign-magic segment(s) from %s", fixed,
		           shm_dir);
		return;
	}
	report_add(r, "shm-arena", HW_CHECK_PASS, 0, "%d arena segment(s) verified in %s", found, shm_dir);
}

static void check_disk_worktrees(const char *user_home, hw_doctor_report *r) {
	struct statvfs vfs;
	if (statvfs(user_home, &vfs) != 0 && statvfs("/", &vfs) != 0) {
		report_add(r, "disk-worktrees", HW_CHECK_WARN, 1, "statvfs failed: %s", strerror(errno));
		return;
	}
	unsigned long long free_bytes = (unsigned long long)vfs.f_bavail * (unsigned long long)vfs.f_frsize;
	unsigned long long total_bytes = (unsigned long long)vfs.f_blocks * (unsigned long long)vfs.f_frsize;
	double free_gib = (double)free_bytes / (1024.0 * 1024.0 * 1024.0);
	double free_pct = total_bytes > 0 ? (100.0 * (double)free_bytes / (double)total_bytes) : 0.0;

	int wt_count = -1;
	FILE *fp = popen("git worktree list --porcelain 2>/dev/null", "r");
	if (fp) {
		char line[256];
		int count = 0;
		while (fgets(line, sizeof(line), fp)) {
			if (strncmp(line, "worktree ", 9) == 0) count++;
		}
		if (pclose(fp) == 0 && count > 0) wt_count = count;
	}

	if (free_bytes < HW_DOCTOR_MIN_DISK_BYTES || free_pct < 5.0) {
		report_add(r, "disk-worktrees", HW_CHECK_WARN, 1, "low disk: %.1f GiB free (%.1f%%), worktrees=%d", free_gib,
		           free_pct, wt_count);
		return;
	}
	if (wt_count >= 3) {
		report_add(r, "disk-worktrees", HW_CHECK_WARN, 1,
		           "disk ok (%.1f GiB free, %.1f%%), %d git worktrees (>= 3 limit)", free_gib, free_pct, wt_count);
		return;
	}
	if (wt_count > 0) {
		report_add(r, "disk-worktrees", HW_CHECK_PASS, 0, "%.1f GiB free (%.1f%%), %d git worktree(s)", free_gib,
		           free_pct, wt_count);
	} else {
		report_add(r, "disk-worktrees", HW_CHECK_PASS, 0, "%.1f GiB free (%.1f%%)", free_gib, free_pct);
	}
}

/* Removes a directory tree without following symlinks. Depth-bounded. */
static int rm_tree(const char *path, int depth) {
	struct stat st;
	if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
	if (!S_ISDIR(st.st_mode)) return unlink(path);
	if (depth > 32) return -1;
	DIR *d = opendir(path);
	if (!d) return -1;
	size_t plen = strlen(path);
	struct dirent *e;
	int rc = 0;
	while ((e = readdir(d)) != NULL) {
		const char *name = e->d_name;
		if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) continue;
		size_t nlen = strlen(name);
		char child[PATH_MAX];
		if (plen + 1 + nlen >= sizeof(child)) {
			rc = -1;
			continue;
		}
		memcpy(child, path, plen);
		child[plen] = '/';
		memcpy(child + plen + 1, name, nlen + 1);
		if (e->d_type != DT_UNKNOWN) {
			if (e->d_type == DT_DIR) {
				if (rm_tree(child, depth + 1) != 0) rc = -1;
			} else {
				if (unlink(child) != 0 && errno != ENOENT) rc = -1;
			}
		} else {
			if (rm_tree(child, depth + 1) != 0) rc = -1;
		}
	}
	closedir(d);
	return rc == 0 ? rmdir(path) : -1;
}

/* The npm-era install left mcp/cli.mjs and mcp/server.mjs under <home>/mcp and a shim that ran
 * them with node. Nothing in the native install reads that tree; setup removes it, doctor fails
 * on it, so a Node entry point cannot linger and win again. Silent when the tree is absent. */
static void check_stale_node_tree(const char *home_dir, int fix, hw_doctor_report *r) {
	char mcp_dir[PATH_MAX];
	char cli[PATH_MAX];
	char srv[PATH_MAX];
	snprintf(mcp_dir, sizeof(mcp_dir), "%.*s/mcp", (int)(sizeof(mcp_dir) - 5), home_dir);
	snprintf(cli, sizeof(cli), "%.*s/cli.mjs", (int)(sizeof(cli) - 10), mcp_dir);
	snprintf(srv, sizeof(srv), "%.*s/server.mjs", (int)(sizeof(srv) - 13), mcp_dir);
	if (access(cli, F_OK) != 0 && access(srv, F_OK) != 0) return;
	if (!fix) {
		report_add(r, "node-tree", HW_CHECK_FAIL, 0, "stale Node.js tree %s (run holywisp setup to remove it)",
		           mcp_dir);
		return;
	}
	if (rm_tree(mcp_dir, 0) != 0) {
		report_add(r, "node-tree", HW_CHECK_FAIL, 1, "cannot remove stale Node.js tree %s: %s", mcp_dir,
		           strerror(errno));
		return;
	}
	report_add(r, "node-tree", HW_CHECK_FIXED, 0, "removed stale Node.js tree %s", mcp_dir);
}

/* A holywisp-bin left by an older install, or one that no longer loads (a library it linked is gone),
 * fails with the version it reports and the way to replace it, not with a loader error later.
 * Read-only; setup replaces it by copying this binary over it. Silent when it is the same file content. */
static void check_installed_version(const hw_doctor_opts *opts, const char *home_dir, int fix, hw_doctor_report *r) {
	if (fix) return;
	char native_bin[PATH_MAX];
	char self_bin[PATH_MAX];
	snprintf(native_bin, sizeof(native_bin), "%.*s/bin/holywisp-bin", (int)(sizeof(native_bin) - 18), home_dir);
	if (access(native_bin, X_OK) != 0 || resolve_self_bin(opts, self_bin, sizeof(self_bin)) != 0) return;
	char sha_a[65], sha_b[65];
	if (files_have_same_sha256(self_bin, native_bin, sha_a, sha_b) != 0) return;
	char q[PATH_MAX], cmd[PATH_MAX + 32], line[256];
	if (sh_quote_into(native_bin, q, sizeof(q)) != 0) return;
	snprintf(cmd, sizeof(cmd), "%s version 2>&1", q);
	int rc = run_cmd_capture_line(cmd, line, sizeof(line));
	const char *ver = strstr(line, "version ");
	ver = ver ? ver + 8 : NULL;
	size_t vl = strlen(HW_VERSION);
	if (rc == 0 && ver && strncmp(ver, HW_VERSION, vl) == 0 && (ver[vl] == '\0' || ver[vl] == '+')) {
		report_add(r, "installed-binary", HW_CHECK_PASS, 0, "%s reports %s", native_bin, ver);
		return;
	}
	report_add(r, "installed-binary", HW_CHECK_FAIL, 1,
	           "%s is stale or broken (%s); this is %s. Run: curl -fsSL "
	           "https://raw.githubusercontent.com/Fracital/holyWisp/master/install.sh | sh",
	           native_bin, line[0] ? line : "does not run", HW_VERSION);
}

/* The shim this install wrote must be the holywisp the shell finds. An older holywisp earlier on PATH
 * (a stale binary or a Node shim from an old install) wins silently otherwise. Silent when no shim is
 * installed in bin_dir or PATH does not name another one first. */
static void check_path_shadow(const hw_doctor_opts *opts, const char *bin_dir, hw_doctor_report *r) {
	const char *path_env = (opts && opts->path_env) ? opts->path_env : getenv("PATH");
	char shim[PATH_MAX];
	char found[PATH_MAX];
	snprintf(shim, sizeof(shim), "%.*s/holywisp", (int)(sizeof(shim) - 10), bin_dir);
	if (access(shim, X_OK) != 0 || find_in_path(path_env, "holywisp", found, sizeof(found)) != 0) return;
	char rs[PATH_MAX], rf[PATH_MAX];
	const char *a = realpath(shim, rs) ? rs : shim;
	const char *b = realpath(found, rf) ? rf : found;
	if (strcmp(a, b) == 0 || strcmp(shim, found) == 0) return;
	report_add(r, "path-shadow", HW_CHECK_FAIL, 1,
	           "PATH runs %s before the installed %s; remove it or put %s first in PATH, then run: hash -r", found,
	           shim, bin_dir);
}

static int run_internal(const hw_doctor_opts *opts, int fix, hw_doctor_report *report) {
	memset(report, 0, sizeof(*report));
	char user_home[PATH_MAX];
	char home_dir[PATH_MAX];
	char bin_dir[PATH_MAX];
	const char *etc_dir = NULL;
	const char *shm_dir = NULL;
	const char *registry_url = NULL;
	const char *pid_file = NULL;
	if (resolve_defaults(opts, user_home, sizeof(user_home), home_dir, sizeof(home_dir), bin_dir, sizeof(bin_dir),
	                     &etc_dir, &shm_dir, &registry_url, &pid_file) != 0) {
		report_add(report, "paths", HW_CHECK_FAIL, 1, "resolved path exceeds PATH_MAX");
		return 1;
	}

	int is_server = 0;
	if (opts && opts->is_server_override >= 0) {
		is_server = opts->is_server_override;
	} else {
		char edge_conf[PATH_MAX];
		snprintf(edge_conf, sizeof(edge_conf), "%s/holywisp.conf", etc_dir);
		struct stat st;
		if (stat(edge_conf, &st) == 0) is_server = 1;
	}

	char target_bin[PATH_MAX];
	target_bin[0] = '\0';

	/* Check/create config dir before check_binary creates <home_dir>/bin so
	 * home_dir gets mode 0700 and config reports FIXED accurately. */
	check_config(home_dir, etc_dir, is_server, fix, report);
	check_binary(opts, home_dir, bin_dir, fix, report, target_bin, sizeof(target_bin));
	check_mcp_shim(opts, home_dir, bin_dir, fix, report);
	check_stale_node_tree(home_dir, fix, report);
	check_installed_version(opts, home_dir, fix, report);
	check_path_shadow(opts, bin_dir, report);
	check_shared_libs(target_bin, report);
	check_npmrc(user_home, fix, report);
	check_registry(opts, registry_url, report);
	check_ci_service(opts, is_server, report);
	check_edge_unit(opts, pid_file, is_server, report);
	check_shm_arena(shm_dir, fix, report);
	check_disk_worktrees(user_home, report);

	return report->failed > 0 ? 1 : 0;
}

int hw_doctor_run(const hw_doctor_opts *opts, hw_doctor_report *report) {
	return run_internal(opts, 0, report);
}

int hw_setup_run(const hw_doctor_opts *opts, hw_doctor_report *report) {
	return run_internal(opts, 1, report);
}

static void print_json_escaped(FILE *out, const char *s) {
	fputc('"', out);
	const unsigned char *p = (const unsigned char *)s;
	while (*p) {
		const unsigned char *run = p;
		while (*p >= 0x20 && *p != '"' && *p != '\\') p++;
		if (p > run) fwrite(run, 1, (size_t)(p - run), out);
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"') {
			fputs("\\\"", out);
		} else if (c == '\\') {
			fputs("\\\\", out);
		} else if (c == '\n') {
			fputs("\\n", out);
		} else if (c == '\r') {
			fputs("\\r", out);
		} else if (c == '\t') {
			fputs("\\t", out);
		} else {
			char esc[6] = {'\\', 'u', '0', '0', DOC_HEX_LOWER[(c >> 4) & 0xf], DOC_HEX_LOWER[c & 0xf]};
			fwrite(esc, 1, sizeof(esc), out);
		}
	}
	fputc('"', out);
}

void hw_doctor_print(const hw_doctor_report *report, const char *mode, int json, FILE *out) {
	if (!out) out = stdout;
	if (json) {
		fprintf(out, "{\"mode\":\"%s\",\"ok\":%s,\"checks\":[", mode, report->failed == 0 ? "true" : "false");
		for (size_t i = 0; i < report->count; i++) {
			const hw_doctor_check *c = &report->checks[i];
			if (i > 0) fputc(',', out);
			fprintf(out, "{\"name\":");
			print_json_escaped(out, c->name);
			fprintf(out, ",\"status\":\"%s\",\"needs_human\":%s,\"detail\":", status_label(c->status),
			        c->needs_human ? "true" : "false");
			print_json_escaped(out, c->detail);
			fputc('}', out);
		}
		fprintf(out, "],\"summary\":{\"passed\":%d,\"fixed\":%d,\"failed\":%d,\"warnings\":%d,\"manual\":%d}}\n",
		        report->passed, report->fixed, report->failed, report->warnings, report->manual);
		return;
	}

	if (!isatty(fileno(out))) {
		for (size_t i = 0; i < report->count; i++) {
			const hw_doctor_check *c = &report->checks[i];
			fprintf(out, "[%-5s] %-14s %s%s\n", status_label(c->status), c->name, c->detail,
			        c->needs_human ? " [manual]" : "");
		}
		fprintf(out, "summary: %s passed=%d fixed=%d failed=%d warnings=%d manual=%d%s\n", mode, report->passed,
		        report->fixed, report->failed, report->warnings, report->manual,
		        (strcmp(mode, "setup") == 0 && report->fixed == 0 && report->failed == 0) ? " (no-op)" : "");
		return;
	}

	hw_etui_theme t;
	hw_etui_theme_init(&t, -1, 0, 0, NULL, out);
	char sum_line[256], title[96];
	snprintf(title, sizeof(title), "holyWisp %s", mode ? mode : "doctor");
	snprintf(sum_line, sizeof(sum_line), "Passed: %d  |  Fixed: %d  |  Warnings: %d  |  Failed: %d  |  Manual: %d",
	         report->passed, report->fixed, report->warnings, report->failed, report->manual);
	const char *hlines[1] = {sum_line};
	hw_etui_render_box(out, &t, title, report->failed == 0 ? "healthy" : "attention needed", hlines, 1,
	                   report->failed == 0 ? HW_ETUI_TONE_FRVR_EMERALD : HW_ETUI_TONE_FRVR_CRIMSON);
	for (size_t i = 0; i < report->count; i++) {
		const hw_doctor_check *c = &report->checks[i];
		hw_etui_tone tone = HW_ETUI_TONE_GRAY;
		switch (c->status) {
		case HW_CHECK_PASS:
			tone = HW_ETUI_TONE_FRVR_EMERALD;
			break;
		case HW_CHECK_FIXED:
			tone = HW_ETUI_TONE_FRVR_CYAN;
			break;
		case HW_CHECK_WARN:
			tone = HW_ETUI_TONE_FRVR_GOLD;
			break;
		case HW_CHECK_FAIL:
			tone = HW_ETUI_TONE_FRVR_CRIMSON;
			break;
		case HW_CHECK_SKIP:
		default:
			tone = HW_ETUI_TONE_GRAY;
			break;
		}
		char bdg[96], name_p[128], man_p[64] = "";
		hw_etui_badge(&t, status_label(c->status), tone, bdg, sizeof(bdg));
		hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_CYAN, c->name, name_p, sizeof(name_p));
		if (c->needs_human) hw_etui_paint(&t, HW_ETUI_TONE_FRVR_GOLD, " [manual]", man_p, sizeof(man_p));
		char bpad[128], npad[160];
		hw_etui_pad_visible(bdg, 7, HW_ETUI_ALIGN_LEFT, bpad, sizeof(bpad));
		hw_etui_pad_visible(name_p, 16, HW_ETUI_ALIGN_LEFT, npad, sizeof(npad));
		fprintf(out, "  %s  %s  %s%s\n", bpad, npad, c->detail, man_p);
	}
}

static void print_usage(const char *cmd, FILE *out) {
	fprintf(out, "Usage: holywisp %s [--json] [--offline] [--registry URL] [--home DIR] [--bin-dir DIR] [--help]\n",
	        cmd);
}

int hw_doctor_dispatch(int argc, char **argv) {
	if (argc < 2) return -1;
	int is_setup = 0;
	if (strcmp(argv[1], "doctor") == 0) {
		is_setup = 0;
	} else if (strcmp(argv[1], "setup") == 0) {
		is_setup = 1;
	} else {
		return -1;
	}

	hw_doctor_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.is_server_override = -1;

	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			print_usage(argv[1], stdout);
			return 0;
		} else if (strcmp(argv[i], "--json") == 0) {
			opts.json = 1;
		} else if (strcmp(argv[i], "--offline") == 0) {
			opts.offline = 1;
		} else if (strcmp(argv[i], "--registry") == 0 && i + 1 < argc) {
			opts.registry_url = argv[++i];
		} else if (strcmp(argv[i], "--home") == 0 && i + 1 < argc) {
			opts.home_dir = argv[++i];
		} else if (strcmp(argv[i], "--bin-dir") == 0 && i + 1 < argc) {
			opts.bin_dir = argv[++i];
		} else {
			fprintf(stderr, "holywisp %s: unknown option '%s'\n", argv[1], argv[i]);
			print_usage(argv[1], stderr);
			return 2;
		}
	}

	hw_doctor_report report;
	int rc = is_setup ? hw_setup_run(&opts, &report) : hw_doctor_run(&opts, &report);
	hw_doctor_print(&report, argv[1], opts.json, stdout);
	return rc;
}
