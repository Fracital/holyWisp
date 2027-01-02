/*
 * server/bake.h implementation: atomic versioned prebake pipeline runner.
 */
#include "bake.h"

#include <stdio.h>
#include <string.h>

void hw_bake_spec_defaults(hw_bake_spec *spec) {
	if (!spec) return;
	memset(spec, 0, sizeof(*spec));
	spec->ensure_node_modules = 1;
	spec->lightningcss = 1;
	spec->minify = 1;
	spec->compress = 1;
}

#if defined(__linux__) || defined(__APPLE__)

#include "holywisp/hw.h"
#include "holywisp/log.h"

#include "bundler.h"
#include "site.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static _Atomic unsigned long g_bake_seq = 0;

static inline void bake_copy_str_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strnlen(src, cap - 1);
	if (n > 0) memcpy(dst, src, n);
	dst[n] = '\0';
}

static inline int bake_join_path(char *dst, size_t cap, const char *dir, size_t dlen, const char *name, size_t nlen) {
	if (dlen + 1 + nlen >= cap) return -1;
	memcpy(dst, dir, dlen);
	dst[dlen] = '/';
	memcpy(dst + dlen + 1, name, nlen);
	dst[dlen + 1 + nlen] = '\0';
	return 0;
}

static inline int bake_is_dot_or_dotdot(const char *nm) {
	return nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0'));
}

static const uint8_t BAKE_LOWER_LUT[256] = {
    0,   1,   2,   3,   4,   5,   6,   7,   8,   9,   10,  11,  12,  13,  14,  15,  16,  17,  18,  19,  20,  21,  22,
    23,  24,  25,  26,  27,  28,  29,  30,  31,  32,  33,  34,  35,  36,  37,  38,  39,  40,  41,  42,  43,  44,  45,
    46,  47,  48,  49,  50,  51,  52,  53,  54,  55,  56,  57,  58,  59,  60,  61,  62,  63,  64,  'a', 'b', 'c', 'd',
    'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z', 91,
    92,  93,  94,  95,  96,  'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o', 'p', 'q', 'r',
    's', 't', 'u', 'v', 'w', 'x', 'y', 'z', 123, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134, 135, 136, 137,
    138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148, 149, 150, 151, 152, 153, 154, 155, 156, 157, 158, 159, 160,
    161, 162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172, 173, 174, 175, 176, 177, 178, 179, 180, 181, 182, 183,
    184, 185, 186, 187, 188, 189, 190, 191, 192, 193, 194, 195, 196, 197, 198, 199, 200, 201, 202, 203, 204, 205, 206,
    207, 208, 209, 210, 211, 212, 213, 214, 215, 216, 217, 218, 219, 220, 221, 222, 223, 224, 225, 226, 227, 228, 229,
    230, 231, 232, 233, 234, 235, 236, 237, 238, 239, 240, 241, 242, 243, 244, 245, 246, 247, 248, 249, 250, 251, 252,
    253, 254, 255,
};

static const uint8_t BAKE_IDENT_LUT[256] = {
    ['0'] = 2, ['1'] = 2, ['2'] = 2, ['3'] = 2, ['4'] = 2, ['5'] = 2, ['6'] = 2, ['7'] = 2, ['8'] = 2, ['9'] = 2,
    ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
    ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
    ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['_'] = 1, ['a'] = 1, ['b'] = 1, ['c'] = 1,
    ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1, ['m'] = 1,
    ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1,
    ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

static void set_err(char *err, size_t cap, const char *fmt, ...) HW_PRINTF(3, 4);

static void set_err(char *err, size_t cap, const char *fmt, ...) {
	if (!err || cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, cap, fmt, ap);
	va_end(ap);
}

int hw_bake_find_in_path(const char *tool, char *out, size_t cap) {
	if (!tool || !*tool) return 0;
	if (strchr(tool, '/')) {
		if (access(tool, X_OK) == 0) {
			if (out && cap > 0) bake_copy_str_trunc(out, cap, tool);
			return 1;
		}
		return 0;
	}
	const char *path = getenv("PATH");
	if (!path || !*path) return 0;

	size_t tlen = strlen(tool);
	const char *p = path;
	while (*p) {
		const char *colon = strchr(p, ':');
		size_t dir_len = colon ? (size_t)(colon - p) : strlen(p);
		char cand[PATH_MAX];
		int ok_path = (dir_len == 0) ? bake_join_path(cand, sizeof(cand), ".", 1, tool, tlen)
		                             : bake_join_path(cand, sizeof(cand), p, dir_len, tool, tlen);
		if (ok_path == 0 && access(cand, X_OK) == 0) {
			if (out && cap > 0) bake_copy_str_trunc(out, cap, cand);
			return 1;
		}
		if (!colon) break;
		p = colon + 1;
	}
	return 0;
}

static int mkdir_p(const char *dir) {
	char tmp[PATH_MAX];
	size_t len = strlen(dir);
	if (len == 0 || len >= sizeof(tmp)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(tmp, dir, len + 1);
	while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';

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

static int rm_rf(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
	if (!S_ISDIR(st.st_mode)) return unlink(path);

	DIR *d = opendir(path);
	if (!d) return -1;
	size_t plen = strlen(path);
	struct dirent *ent;
	int rc = 0;
	while ((ent = readdir(d)) != NULL) {
		if (bake_is_dot_or_dotdot(ent->d_name)) continue;
		char child[PATH_MAX];
		if (bake_join_path(child, sizeof(child), path, plen, ent->d_name, strlen(ent->d_name)) != 0) {
			rc = -1;
			continue;
		}
		if (rm_rf(child) != 0) rc = -1;
	}
	closedir(d);
	if (rmdir(path) != 0) rc = -1;
	return rc;
}

static int copy_file(const char *src, const char *dst, mode_t mode) {
	int in_fd = open(src, O_RDONLY);
	if (in_fd < 0) return -1;
	int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777);
	if (out_fd < 0) {
		close(in_fd);
		return -1;
	}
	uint8_t buf[65536];
	int rc = 0;
	for (;;) {
		ssize_t r = read(in_fd, buf, sizeof(buf));
		if (r < 0) {
			if (errno == EINTR) continue;
			rc = -1;
			break;
		}
		if (r == 0) break;
		size_t off = 0;
		while (off < (size_t)r) {
			ssize_t w = write(out_fd, buf + off, (size_t)r - off);
			if (w < 0) {
				if (errno == EINTR) continue;
				rc = -1;
				break;
			}
			off += (size_t)w;
		}
		if (rc != 0) break;
	}
	if (close(out_fd) != 0) rc = -1;
	close(in_fd);
	return rc;
}

static int copy_tree_depth(const char *src, const char *dst, int depth) {
	if (depth > 32) {
		errno = ELOOP;
		return -1;
	}
	struct stat st;
	if (lstat(src, &st) != 0) return -1;
	if (S_ISREG(st.st_mode)) return copy_file(src, dst, st.st_mode);
	if (S_ISLNK(st.st_mode)) {
		char target[PATH_MAX];
		ssize_t n = readlink(src, target, sizeof(target) - 1);
		if (n < 0) return -1;
		target[n] = '\0';
		return symlink(target, dst);
	}
	if (!S_ISDIR(st.st_mode)) return 0;
	if (mkdir(dst, st.st_mode & 0777) != 0 && errno != EEXIST) return -1;

	DIR *d = opendir(src);
	if (!d) return -1;
	size_t slen = strlen(src);
	size_t dlen = strlen(dst);
	struct dirent *ent;
	int rc = 0;
	while ((ent = readdir(d)) != NULL) {
		const char *nm = ent->d_name;
		if (bake_is_dot_or_dotdot(nm)) continue;
		if (depth == 0 && (strcmp(nm, ".git") == 0 || strcmp(nm, "node_modules") == 0 ||
		                   strcmp(nm, ".hw-baked") == 0)) {
			continue;
		}
		size_t nlen = strlen(nm);
		char s_child[PATH_MAX];
		char d_child[PATH_MAX];
		if (bake_join_path(s_child, sizeof(s_child), src, slen, nm, nlen) != 0 ||
		    bake_join_path(d_child, sizeof(d_child), dst, dlen, nm, nlen) != 0) {
			rc = -1;
			break;
		}
		if (copy_tree_depth(s_child, d_child, depth + 1) != 0) {
			rc = -1;
			break;
		}
	}
	closedir(d);
	return rc;
}

static int copy_tree(const char *src, const char *dst) {
	return copy_tree_depth(src, dst, 0);
}

static int dir_is_empty(const char *path) {
	DIR *d = opendir(path);
	if (!d) return 1;
	struct dirent *ent;
	int empty = 1;
	while ((ent = readdir(d)) != NULL) {
		if (bake_is_dot_or_dotdot(ent->d_name)) continue;
		empty = 0;
		break;
	}
	closedir(d);
	return empty;
}

#define BAKE_MAX_ENV_VARS 128

typedef struct bake_env_kv {
	char key[128];
	char val[1024];
} bake_env_kv;

typedef struct bake_env_list {
	bake_env_kv items[BAKE_MAX_ENV_VARS];
	size_t count;
} bake_env_list;

static int is_forbidden_env_key(const char *k) {
	switch (k[0]) {
	case 'L':
		return memcmp(k, "LD_", 3) == 0;
	case 'D':
		return memcmp(k, "DYLD_", 5) == 0;
	case 'I':
		return strcmp(k, "IFS") == 0;
	case 'B':
		return strcmp(k, "BASH_ENV") == 0 || strcmp(k, "BASHOPTS") == 0;
	case 'E':
		return strcmp(k, "ENV") == 0;
	case 'C':
		return strcmp(k, "CDPATH") == 0;
	case 'S':
		return strcmp(k, "SHELLOPTS") == 0;
	default:
		return 0;
	}
}

int hw_bake_parse_env_file(const char *env_file, hw_bake_env_cb cb, void *ud, char *err, size_t err_cap) {
	if (!env_file || !*env_file) {
		set_err(err, err_cap, "env_file path is empty");
		return -1;
	}
	int fd = open(env_file, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		set_err(err, err_cap, "open(%s) failed: %s", env_file, strerror(errno));
		return -1;
	}
	struct stat st;
	if (fstat(fd, &st) != 0 || st.st_size < 0 || st.st_size > 256 * 1024) {
		close(fd);
		set_err(err, err_cap, "env_file %s is unreadable or exceeds 256 KiB", env_file);
		return -1;
	}
	size_t sz = (size_t)st.st_size;
	char *buf = malloc(sz + 1);
	if (!buf) {
		close(fd);
		set_err(err, err_cap, "out of memory reading env_file %s", env_file);
		return -1;
	}
	size_t nread = 0;
	while (nread < sz) {
		ssize_t r = read(fd, buf + nread, sz - nread);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) {
			close(fd);
			free(buf);
			set_err(err, err_cap, "read(%s) failed", env_file);
			return -1;
		}
		nread += (size_t)r;
	}
	close(fd);
	buf[nread] = '\0';
	if (memchr(buf, '\0', nread) != NULL) {
		free(buf);
		set_err(err, err_cap, "env_file %s contains embedded NUL byte", env_file);
		return -1;
	}

	int count = 0;
	int line_no = 0;
	size_t pos = 0;
	while (pos < nread) {
		line_no++;
		size_t ls = pos;
		const char *nl = memchr(buf + pos, '\n', nread - pos);
		size_t le = nl ? (size_t)(nl - buf) : nread;
		pos = nl ? (le + 1) : nread;
		if (le > ls && buf[le - 1] == '\r') le--;

		while (ls < le && (buf[ls] == ' ' || buf[ls] == '\t')) ls++;
		if (ls >= le || buf[ls] == '#') continue;

		if (le - ls > 7 && memcmp(buf + ls, "export", 6) == 0 && (buf[ls + 6] == ' ' || buf[ls + 6] == '\t')) {
			ls += 7;
			while (ls < le && (buf[ls] == ' ' || buf[ls] == '\t')) ls++;
		}

		const char *eqp = memchr(buf + ls, '=', le - ls);
		if (!eqp) {
			free(buf);
			set_err(err, err_cap, "%s:%d: missing '=' in env assignment", env_file, line_no);
			return -1;
		}
		size_t eq = (size_t)(eqp - buf);

		size_t ke = eq;
		while (ke > ls && (buf[ke - 1] == ' ' || buf[ke - 1] == '\t')) ke--;
		size_t klen = ke - ls;
		if (klen == 0 || klen >= 128) {
			free(buf);
			set_err(err, err_cap, "%s:%d: invalid env variable name", env_file, line_no);
			return -1;
		}
		char key[128];
		if (BAKE_IDENT_LUT[(unsigned char)buf[ls]] != 1) {
			free(buf);
			set_err(err, err_cap, "%s:%d: invalid character in env variable name", env_file, line_no);
			return -1;
		}
		key[0] = buf[ls];
		for (size_t i = 1; i < klen; i++) {
			unsigned char c = (unsigned char)buf[ls + i];
			if (!BAKE_IDENT_LUT[c]) {
				free(buf);
				set_err(err, err_cap, "%s:%d: invalid character in env variable name", env_file, line_no);
				return -1;
			}
			key[i] = (char)c;
		}
		key[klen] = '\0';
		if (is_forbidden_env_key(key)) {
			free(buf);
			set_err(err, err_cap, "%s:%d: forbidden env variable '%s'", env_file, line_no, key);
			return -1;
		}

		size_t vs = eq + 1;
		while (vs < le && (buf[vs] == ' ' || buf[vs] == '\t')) vs++;
		char val[1024];
		size_t vlen = 0;
		if (vs < le && (buf[vs] == '"' || buf[vs] == '\'')) {
			char q = buf[vs++];
			int closed = 0;
			while (vs < le) {
				char ch = buf[vs++];
				if (ch == q) {
					closed = 1;
					break;
				}
				if (q == '"' && ch == '\\' && vs < le) {
					char esc = buf[vs++];
					if (esc == 'n') {
						ch = '\n';
					} else if (esc == 'r') {
						ch = '\r';
					} else if (esc == 't') {
						ch = '\t';
					} else {
						ch = esc;
					}
				}
				if ((unsigned char)ch < 0x20 && ch != '\t' && ch != '\n') {
					free(buf);
					set_err(err, err_cap, "%s:%d: control character in env value", env_file, line_no);
					return -1;
				}
				if (vlen + 1 >= sizeof(val)) {
					free(buf);
					set_err(err, err_cap, "%s:%d: env value for '%s' exceeds 1023 bytes", env_file, line_no, key);
					return -1;
				}
				val[vlen++] = ch;
			}
			if (!closed) {
				free(buf);
				set_err(err, err_cap, "%s:%d: unterminated quoted env value", env_file, line_no);
				return -1;
			}
			while (vs < le && (buf[vs] == ' ' || buf[vs] == '\t')) vs++;
			if (vs < le && buf[vs] != '#') {
				free(buf);
				set_err(err, err_cap, "%s:%d: trailing characters after quoted env value", env_file, line_no);
				return -1;
			}
		} else {
			size_t ve = le;
			for (size_t i = vs; i < le; i++) {
				if (buf[i] == '#' && i > vs && (buf[i - 1] == ' ' || buf[i - 1] == '\t')) {
					ve = i;
					break;
				}
			}
			while (ve > vs && (buf[ve - 1] == ' ' || buf[ve - 1] == '\t')) ve--;
			if (ve - vs >= sizeof(val)) {
				free(buf);
				set_err(err, err_cap, "%s:%d: env value for '%s' exceeds 1023 bytes", env_file, line_no, key);
				return -1;
			}
			for (size_t i = vs; i < ve; i++) {
				unsigned char c = (unsigned char)buf[i];
				if (c < 0x20 && c != '\t') {
					free(buf);
					set_err(err, err_cap, "%s:%d: control character in env value", env_file, line_no);
					return -1;
				}
				val[vlen++] = (char)c;
			}
		}
		val[vlen] = '\0';
		if (cb && cb(key, val, ud) != 0) {
			free(buf);
			set_err(err, err_cap, "%s:%d: too many env entries", env_file, line_no);
			return -1;
		}
		count++;
	}

	free(buf);
	return count;
}

static int collect_env_cb(const char *key, const char *val, void *ud) {
	bake_env_list *list = (bake_env_list *)ud;
	for (size_t i = 0; i < list->count; i++) {
		if (strcmp(list->items[i].key, key) == 0) {
			snprintf(list->items[i].val, sizeof(list->items[i].val), "%s", val);
			return 0;
		}
	}
	if (list->count >= BAKE_MAX_ENV_VARS) return -1;
	snprintf(list->items[list->count].key, sizeof(list->items[list->count].key), "%s", key);
	snprintf(list->items[list->count].val, sizeof(list->items[list->count].val), "%s", val);
	list->count++;
	return 0;
}

static int run_exec_env(const char *cwd, const char *env_out, const char *env_src, const bake_env_list *extra_env,
                        char *const argv[], char *err, size_t err_cap) {
	pid_t pid = fork();
	if (pid < 0) {
		set_err(err, err_cap, "fork failed for %s: %s", argv[0], strerror(errno));
		return -1;
	}
	if (pid == 0) {
		if (cwd && *cwd && chdir(cwd) != 0) _exit(126);
		if (env_out && *env_out) setenv("HOLYWISP_BAKE_OUT", env_out, 1);
		if (env_src && *env_src) setenv("HOLYWISP_BAKE_SRC", env_src, 1);
		if (extra_env) {
			for (size_t i = 0; i < extra_env->count; i++) {
				setenv(extra_env->items[i].key, extra_env->items[i].val, 1);
			}
		}
		// Operator-configured build tool from validated manifest file (not network input).
		execvp(argv[0], argv); // NOLINT(clang-analyzer-optin.taint.GenericTaint)
		_exit(127);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0) {
		if (errno == EINTR) continue;
		set_err(err, err_cap, "waitpid failed for %s: %s", argv[0], strerror(errno));
		return -1;
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		if (WIFEXITED(status)) {
			set_err(err, err_cap, "command '%s' exited with status %d", argv[0], WEXITSTATUS(status));
		} else if (WIFSIGNALED(status)) {
			set_err(err, err_cap, "command '%s' killed by signal %d", argv[0], WTERMSIG(status));
		} else {
			set_err(err, err_cap, "command '%s' failed", argv[0]);
		}
		return -1;
	}
	return 0;
}

static int run_exec(const char *cwd, const char *env_out, const char *env_src, char *const argv[], char *err,
                    size_t err_cap) {
	return run_exec_env(cwd, env_out, env_src, NULL, argv, err, err_cap);
}

static int has_ext_ci_len(const char *path, size_t plen, const char *ext, size_t elen) {
	if (plen < elen) return 0;
	const char *tail = path + plen - elen;
	for (size_t i = 0; i < elen; i++) {
		if (BAKE_LOWER_LUT[(unsigned char)tail[i]] != (unsigned char)ext[i]) return 0;
	}
	return 1;
}

static int has_ext_ci(const char *path, const char *ext) {
	return has_ext_ci_len(path, strlen(path), ext, strlen(ext));
}

static int is_compressible(const char *path) {
	size_t plen = strlen(path);
	return has_ext_ci_len(path, plen, ".js", 3) || has_ext_ci_len(path, plen, ".css", 4) ||
	       has_ext_ci_len(path, plen, ".mjs", 4) || has_ext_ci_len(path, plen, ".svg", 4) ||
	       has_ext_ci_len(path, plen, ".html", 5) || has_ext_ci_len(path, plen, ".wasm", 5) ||
	       has_ext_ci_len(path, plen, ".json", 5);
}

typedef int (*walk_file_fn)(const char *path, void *ud, char *err, size_t err_cap);

static int walk_dir(const char *dir, walk_file_fn fn, void *ud, char *err, size_t err_cap) {
	DIR *d = opendir(dir);
	if (!d) {
		set_err(err, err_cap, "opendir(%s) failed: %s", dir, strerror(errno));
		return -1;
	}
	size_t dlen = strlen(dir);
	struct dirent *ent;
	int rc = 0;
	while ((ent = readdir(d)) != NULL) {
		if (bake_is_dot_or_dotdot(ent->d_name)) continue;
		char child[PATH_MAX];
		if (bake_join_path(child, sizeof(child), dir, dlen, ent->d_name, strlen(ent->d_name)) != 0) {
			set_err(err, err_cap, "path too long under %s", dir);
			rc = -1;
			break;
		}
		unsigned char dt = ent->d_type;
		int is_dir = (dt == DT_DIR);
		int is_reg = (dt == DT_REG);
		if (dt == DT_UNKNOWN) {
			struct stat st;
			if (lstat(child, &st) != 0) continue;
			is_dir = S_ISDIR(st.st_mode);
			is_reg = S_ISREG(st.st_mode);
		}
		if (is_dir) {
			if (walk_dir(child, fn, ud, err, err_cap) != 0) {
				rc = -1;
				break;
			}
		} else if (is_reg) {
			if (fn(child, ud, err, err_cap) != 0) {
				rc = -1;
				break;
			}
		}
	}
	closedir(d);
	return rc;
}

struct lcss_ctx {
	char bin[PATH_MAX];
};

static int run_lightningcss_file(const char *path, void *ud, char *err, size_t err_cap) {
	if (!has_ext_ci(path, ".css")) return 0;
	const struct lcss_ctx *ctx = (const struct lcss_ctx *)ud;
	char tmp[PATH_MAX];
	int n = snprintf(tmp, sizeof(tmp), "%s.lcss.tmp", path);
	if (n <= 0 || (size_t)n >= sizeof(tmp)) {
		set_err(err, err_cap, "path too long for lightningcss: %s", path);
		return -1;
	}
	// Preserve Safari prefixes such as -webkit-backdrop-filter and -webkit-user-select.
	char targets[] = ">= 0.25%, safari >= 15, ios_saf >= 15";
	char flag_minify[] = "--minify";
	char flag_targets[] = "--targets";
	char flag_out[] = "-o";
	char bin_copy[PATH_MAX];
	char path_copy[PATH_MAX];
	snprintf(bin_copy, sizeof(bin_copy), "%s", ctx->bin);
	snprintf(path_copy, sizeof(path_copy), "%s", path);
	char *argv[] = {bin_copy, flag_minify, flag_targets, targets, path_copy, flag_out, tmp, NULL};
	if (run_exec(NULL, NULL, NULL, argv, err, err_cap) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		set_err(err, err_cap, "rename(%s -> %s) failed: %s", tmp, path, strerror(errno));
		unlink(tmp);
		return -1;
	}
	return 0;
}

static int minify_file_cb(const char *path, void *ud, char *err, size_t err_cap) {
	(void)ud;
	size_t plen = strlen(path);
	int kind = 0; // 1 = html, 2 = js, 3 = css
	if ((plen > 5 && has_ext_ci_len(path, plen, ".html", 5)) || (plen > 4 && has_ext_ci_len(path, plen, ".htm", 4))) {
		kind = 1;
	} else if ((plen > 3 && has_ext_ci_len(path, plen, ".js", 3)) ||
	           (plen > 4 && has_ext_ci_len(path, plen, ".mjs", 4)) ||
	           (plen > 4 && has_ext_ci_len(path, plen, ".cjs", 4))) {
		kind = 2;
	} else if (plen > 4 && has_ext_ci_len(path, plen, ".css", 4)) {
		kind = 3;
	} else {
		return 0;
	}

	int rfd = open(path, O_RDONLY | O_CLOEXEC);
	if (rfd < 0) {
		set_err(err, err_cap, "open(%s) for minify failed: %s", path, strerror(errno));
		return -1;
	}
	struct stat st;
	if (fstat(rfd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 64L * 1024L * 1024L) {
		close(rfd);
		return 0;
	}

	size_t in_len = (size_t)st.st_size;
	uint8_t *in_buf = malloc(in_len + 1);
	uint8_t *out_buf = malloc(in_len + 16);
	if (!in_buf || !out_buf) {
		free(in_buf);
		free(out_buf);
		close(rfd);
		set_err(err, err_cap, "out of memory minifying %s", path);
		return -1;
	}
	size_t rd = 0;
	while (rd < in_len) {
		ssize_t r = read(rfd, in_buf + rd, in_len - rd);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) {
			free(in_buf);
			free(out_buf);
			close(rfd);
			set_err(err, err_cap, "read(%s) for minify failed", path);
			return -1;
		}
		rd += (size_t)r;
	}
	close(rfd);
	in_buf[in_len] = 0;

	size_t out_len = 0;
	int rc = -1;
	if (kind == 1) {
		rc = hw_minify_html(in_buf, in_len, out_buf, in_len + 16, &out_len);
	} else if (kind == 2) {
		rc = hw_minify_js(in_buf, in_len, out_buf, in_len + 16, &out_len);
	} else {
		rc = hw_minify_css(in_buf, in_len, out_buf, in_len + 16, &out_len);
	}
	free(in_buf);

	if (rc == 0 && out_len <= in_len) {
		char tmp[PATH_MAX];
		int tn = snprintf(tmp, sizeof(tmp), "%s.min.tmp", path);
		if (tn <= 0 || (size_t)tn >= sizeof(tmp)) {
			free(out_buf);
			set_err(err, err_cap, "minify temp path too long for %s", path);
			return -1;
		}
		int wfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, st.st_mode & 0777);
		if (wfd < 0) {
			free(out_buf);
			set_err(err, err_cap, "open(%s) for minify write failed: %s", tmp, strerror(errno));
			return -1;
		}
		size_t wr = 0;
		while (wr < out_len) {
			ssize_t w = write(wfd, out_buf + wr, out_len - wr);
			if (w < 0 && errno == EINTR) continue;
			if (w <= 0) {
				close(wfd);
				unlink(tmp);
				free(out_buf);
				set_err(err, err_cap, "write(%s) for minify failed", tmp);
				return -1;
			}
			wr += (size_t)w;
		}
		if (close(wfd) != 0) {
			unlink(tmp);
			free(out_buf);
			set_err(err, err_cap, "write(%s) for minify failed", tmp);
			return -1;
		}
		if (rename(tmp, path) != 0) {
			unlink(tmp);
			free(out_buf);
			set_err(err, err_cap, "rename(%s -> %s) failed: %s", tmp, path, strerror(errno));
			return -1;
		}
	}
	free(out_buf);
	return 0;
}

struct compress_ctx {
	int has_zstd;
	int has_brotli;
	int has_gzip;
	char zstd_bin[PATH_MAX];
	char brotli_bin[PATH_MAX];
	char gzip_bin[PATH_MAX];
};

static int compress_file_cb(const char *path, void *ud, char *err, size_t err_cap) {
	if (!is_compressible(path)) return 0;
	struct stat st;
	if (stat(path, &st) != 0 || st.st_size == 0) return 0;

	const struct compress_ctx *ctx = (const struct compress_ctx *)ud;
	char path_copy[PATH_MAX];
	snprintf(path_copy, sizeof(path_copy), "%s", path);

	if (ctx->has_zstd) {
		char out[PATH_MAX];
		int n = snprintf(out, sizeof(out), "%s.zst", path);
		if (n > 0 && (size_t)n < sizeof(out)) {
			char bin[PATH_MAX];
			char f1[] = "-q";
			char f2[] = "-f";
			char f3[] = "-11";
			char f4[] = "-o";
			snprintf(bin, sizeof(bin), "%s", ctx->zstd_bin);
			char *argv[] = {bin, f1, f2, f3, path_copy, f4, out, NULL};
			if (run_exec(NULL, NULL, NULL, argv, err, err_cap) != 0) return -1;
		}
	}
	if (ctx->has_brotli) {
		char out[PATH_MAX];
		int n = snprintf(out, sizeof(out), "%s.br", path);
		if (n > 0 && (size_t)n < sizeof(out)) {
			char bin[PATH_MAX];
			char f1[] = "-q";
			char f2[] = "6";
			char f3[] = "-f";
			char f4[] = "-o";
			snprintf(bin, sizeof(bin), "%s", ctx->brotli_bin);
			char *argv[] = {bin, f1, f2, f3, path_copy, f4, out, NULL};
			if (run_exec(NULL, NULL, NULL, argv, err, err_cap) != 0) return -1;
		}
	}
	if (ctx->has_gzip) {
		char bin[PATH_MAX];
		char f1[] = "-9";
		char f2[] = "-k";
		char f3[] = "-f";
		snprintf(bin, sizeof(bin), "%s", ctx->gzip_bin);
		char *argv[] = {bin, f1, f2, f3, path_copy, NULL};
		if (run_exec(NULL, NULL, NULL, argv, err, err_cap) != 0) return -1;
	}
	return 0;
}

static int pkg_needs_node_modules(const char *src_dir) {
	size_t slen = strlen(src_dir);
	static const char *const locks[] = {"package-lock.json", "pnpm-lock.yaml", "yarn.lock", "bun.lock"};
	for (size_t i = 0; i < sizeof(locks) / sizeof(locks[0]); i++) {
		char lp[PATH_MAX];
		struct stat st;
		if (bake_join_path(lp, sizeof(lp), src_dir, slen, locks[i], strlen(locks[i])) == 0 && stat(lp, &st) == 0 &&
		    S_ISREG(st.st_mode)) {
			return 1;
		}
	}

	char pkg_path[PATH_MAX];
	if (bake_join_path(pkg_path, sizeof(pkg_path), src_dir, slen, "package.json", 12) != 0) return 0;
	int fd = open(pkg_path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	size_t want = 65535;
	struct stat st;
	if (fstat(fd, &st) == 0 && st.st_size >= 0 && (size_t)st.st_size < want) want = (size_t)st.st_size;
	char *buf = malloc(want + 1);
	if (!buf) {
		close(fd);
		return 0;
	}
	size_t n = 0;
	while (n < want) {
		ssize_t r = read(fd, buf + n, want - n);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		n += (size_t)r;
	}
	close(fd);
	buf[n] = '\0';
	int has_deps = (strstr(buf, "\"dependencies\"") != NULL || strstr(buf, "\"devDependencies\"") != NULL);
	free(buf);
	return has_deps;
}

static int ensure_project_node_modules(const char *src_dir, char *err, size_t err_cap) {
	if (!src_dir || !*src_dir) return 0;
	if (!pkg_needs_node_modules(src_dir)) return 0;

	char nm_key[32] = "";
	int nm_hit = 0;
	char nm_err[256] = "";
	if (hw_nm_cache_ensure(src_dir, NULL, 1, nm_key, sizeof(nm_key), &nm_hit, nm_err, sizeof(nm_err)) == 0) {
		return 0;
	}

	char npm_bin[PATH_MAX];
	if (!hw_bake_find_in_path("npm", npm_bin, sizeof(npm_bin))) {
		set_err(err, err_cap, "node_modules install failed (%s) and npm is not on PATH",
		        nm_err[0] ? nm_err : "cache miss");
		return -1;
	}
	char a_in[] = "install";
	char a_off[] = "--prefer-offline";
	char a_aud[] = "--no-audit";
	char a_fnd[] = "--no-fund";
	char *argv[] = {npm_bin, a_in, a_off, a_aud, a_fnd, NULL};
	return run_exec(src_dir, NULL, src_dir, argv, err, err_cap);
}

int hw_bake_ensure_bootstrap(const char *out_dir, char *err, size_t err_cap) {
	if (!out_dir || !*out_dir) {
		set_err(err, err_cap, "bake output directory is empty");
		return -1;
	}
	if (mkdir_p(out_dir) != 0) {
		set_err(err, err_cap, "mkdir_p(%s) failed: %s", out_dir, strerror(errno));
		return -1;
	}
	char cur_link[PATH_MAX];
	int cn = snprintf(cur_link, sizeof(cur_link), "%s/current", out_dir);
	if (cn <= 0 || (size_t)cn >= sizeof(cur_link)) {
		set_err(err, err_cap, "bootstrap current symlink path too long");
		return -1;
	}
	struct stat st;
	if (stat(cur_link, &st) == 0 && S_ISDIR(st.st_mode)) return 0;

	char boot_dir[PATH_MAX];
	int bn = snprintf(boot_dir, sizeof(boot_dir), "%s/.bootstrap", out_dir);
	if (bn <= 0 || (size_t)bn >= sizeof(boot_dir)) {
		set_err(err, err_cap, "bootstrap directory path too long");
		return -1;
	}
	if (mkdir(boot_dir, 0755) != 0 && errno != EEXIST) {
		set_err(err, err_cap, "mkdir(%s) failed: %s", boot_dir, strerror(errno));
		return -1;
	}

	unsigned long seq = atomic_fetch_add_explicit(&g_bake_seq, 1, memory_order_relaxed);
	char tmp_link[PATH_MAX];
	int tn = snprintf(tmp_link, sizeof(tmp_link), "%s/.bootstrap-tmp-%lld-%lu", out_dir, (long long)getpid(), seq);
	if (tn <= 0 || (size_t)tn >= sizeof(tmp_link)) {
		set_err(err, err_cap, "bootstrap temp symlink path too long");
		return -1;
	}
	unlink(tmp_link);
	if (symlink(".bootstrap", tmp_link) != 0) {
		set_err(err, err_cap, "symlink(%s -> .bootstrap) failed: %s", tmp_link, strerror(errno));
		return -1;
	}
	if (rename(tmp_link, cur_link) != 0) {
		set_err(err, err_cap, "rename(%s -> %s) failed: %s", tmp_link, cur_link, strerror(errno));
		unlink(tmp_link);
		return -1;
	}
	return 0;
}

static int stage_extra_subdirs(const char *src_dir, const char *build_dir, char *err, size_t err_cap) {
	if (!src_dir || !*src_dir) return 0;
	// Abstract Refract Roblox sub-app: stage top-level `<src_dir>/blox` -> `<build_dir>/blox`
	// whenever `<src_dir>/blox/blox.html` exists and was not already emitted into `dist/blox/`.
	char blox_html[PATH_MAX];
	int hn = snprintf(blox_html, sizeof(blox_html), "%s/blox/blox.html", src_dir);
	struct stat st;
	if (hn > 0 && (size_t)hn < sizeof(blox_html) && stat(blox_html, &st) == 0 && S_ISREG(st.st_mode)) {
		char dst_blox_html[PATH_MAX];
		int dhn = snprintf(dst_blox_html, sizeof(dst_blox_html), "%s/blox/blox.html", build_dir);
		if (dhn > 0 && (size_t)dhn < sizeof(dst_blox_html) && stat(dst_blox_html, &st) != 0) {
			char src_blox[PATH_MAX];
			char dst_blox[PATH_MAX];
			int sn = snprintf(src_blox, sizeof(src_blox), "%s/blox", src_dir);
			int dn = snprintf(dst_blox, sizeof(dst_blox), "%s/blox", build_dir);
			if (sn <= 0 || (size_t)sn >= sizeof(src_blox) || dn <= 0 || (size_t)dn >= sizeof(dst_blox)) {
				set_err(err, err_cap, "blox staging path too long");
				return -1;
			}
			if (copy_tree(src_blox, dst_blox) != 0) {
				set_err(err, err_cap, "failed to copy %s into %s: %s", src_blox, dst_blox, strerror(errno));
				return -1;
			}
		}
	}
	return 0;
}

static int bake_execute(const hw_bake_spec *spec, int prefer_dist_without_cmd, char *err, size_t err_cap) {
	if (!spec || !spec->out_dir || !spec->out_dir[0]) {
		set_err(err, err_cap, "bake output directory is empty");
		return -1;
	}

	const char *out_base = spec->out_dir;
	const char *src_dir = (spec->src_dir && spec->src_dir[0]) ? spec->src_dir : NULL;

	bake_env_list *extra_env = NULL;
	if (spec->env_file && spec->env_file[0]) {
		extra_env = calloc(1, sizeof(*extra_env));
		if (!extra_env) {
			set_err(err, err_cap, "out of memory allocating bake env table");
			return -1;
		}
		if (hw_bake_parse_env_file(spec->env_file, collect_env_cb, extra_env, err, err_cap) < 0) {
			free(extra_env);
			return -1;
		}
	}

	if (mkdir_p(out_base) != 0) {
		free(extra_env);
		set_err(err, err_cap, "failed to create output directory %s: %s", out_base, strerror(errno));
		return -1;
	}

	if (spec->ensure_node_modules && src_dir) {
		if (ensure_project_node_modules(src_dir, err, err_cap) != 0) {
			free(extra_env);
			return -1;
		}
	}

	long long epoch = (long long)time(NULL);
	long long pid = (long long)getpid();
	unsigned long seq = atomic_fetch_add_explicit(&g_bake_seq, 1, memory_order_relaxed);
	char rel_build[128];
	snprintf(rel_build, sizeof(rel_build), ".build-%lld-%lld-%lu", epoch, pid, seq);

	char build_dir[PATH_MAX];
	int bn = snprintf(build_dir, sizeof(build_dir), "%s/%s", out_base, rel_build);
	if (bn <= 0 || (size_t)bn >= sizeof(build_dir)) {
		free(extra_env);
		set_err(err, err_cap, "build directory path too long");
		return -1;
	}
	if (mkdir(build_dir, 0755) != 0) {
		free(extra_env);
		set_err(err, err_cap, "mkdir(%s) failed: %s", build_dir, strerror(errno));
		return -1;
	}

	// Step 1: run build_cmd in src_dir (or copy src_dir/dist / src_dir when no command is set).
	if (spec->build_cmd && spec->build_cmd[0]) {
		char sh[] = "/bin/sh";
		char flag_c[] = "-c";
		char cmd_copy[512];
		snprintf(cmd_copy, sizeof(cmd_copy), "%s", spec->build_cmd);
		char *argv[] = {sh, flag_c, cmd_copy, NULL};
		if (run_exec_env(src_dir, build_dir, src_dir, extra_env, argv, err, err_cap) != 0) {
			free(extra_env);
			rm_rf(build_dir);
			return -1;
		}
		// If the build tool emitted into <src_dir>/dist (or build/ or out/) rather than $HOLYWISP_BAKE_OUT,
		// copy that output into the versioned build directory.
		if (dir_is_empty(build_dir) && src_dir) {
			static const char *const out_cands[] = {"dist", "build", "out"};
			for (size_t ci = 0; ci < sizeof(out_cands) / sizeof(out_cands[0]); ci++) {
				char cand_dir[PATH_MAX];
				int dn = snprintf(cand_dir, sizeof(cand_dir), "%s/%s", src_dir, out_cands[ci]);
				struct stat st;
				if (dn > 0 && (size_t)dn < sizeof(cand_dir) && stat(cand_dir, &st) == 0 && S_ISDIR(st.st_mode)) {
					if (copy_tree(cand_dir, build_dir) != 0) {
						free(extra_env);
						set_err(err, err_cap, "failed to copy %s into %s: %s", cand_dir, build_dir, strerror(errno));
						rm_rf(build_dir);
						return -1;
					}
					break;
				}
			}
		}
	} else if (src_dir) {
		const char *copy_src = src_dir;
		char dist_dir[PATH_MAX];
		if (prefer_dist_without_cmd) {
			int dn = snprintf(dist_dir, sizeof(dist_dir), "%s/dist", src_dir);
			struct stat st;
			if (dn > 0 && (size_t)dn < sizeof(dist_dir) && stat(dist_dir, &st) == 0 && S_ISDIR(st.st_mode)) {
				copy_src = dist_dir;
			}
		}
		if (copy_tree(copy_src, build_dir) != 0) {
			free(extra_env);
			set_err(err, err_cap, "failed to copy %s into %s: %s", copy_src, build_dir, strerror(errno));
			rm_rf(build_dir);
			return -1;
		}
	}
	free(extra_env);

	if (stage_extra_subdirs(src_dir, build_dir, err, err_cap) != 0) {
		rm_rf(build_dir);
		return -1;
	}

	// Step 2: optional lightningcss pass targeting Safari >= 15 / iOS Safari >= 15.
	if (spec->lightningcss) {
		struct lcss_ctx lctx;
		if (hw_bake_find_in_path("lightningcss", lctx.bin, sizeof(lctx.bin))) {
			if (walk_dir(build_dir, run_lightningcss_file, &lctx, err, err_cap) != 0) {
				rm_rf(build_dir);
				return -1;
			}
		} else {
			HW_INFO("bake", "prebake-lightningcss enabled but lightningcss not found on PATH; skipping");
		}
	}

	// Step 3: optional @sysce/estrogen obfuscation pass.
	if (spec->estrogen) {
		char est_bin[PATH_MAX];
		if (hw_bake_find_in_path("estrogen", est_bin, sizeof(est_bin))) {
			char *argv[] = {est_bin, build_dir, NULL};
			if (run_exec(NULL, build_dir, src_dir, argv, err, err_cap) != 0) {
				rm_rf(build_dir);
				return -1;
			}
		} else {
			HW_INFO("bake", "prebake-estrogen enabled but estrogen not found on PATH; skipping");
		}
	}

	// Step 3.5: native C11 HTML/JS/CSS minification (default-on before precompression).
	if (spec->minify) {
		if (walk_dir(build_dir, minify_file_cb, NULL, err, err_cap) != 0) {
			rm_rf(build_dir);
			return -1;
		}
	}

	// Step 4: optional precompression sidecars (.zst, .br, .gz).
	if (spec->compress) {
		struct compress_ctx cctx;
		memset(&cctx, 0, sizeof(cctx));
		cctx.has_zstd = hw_bake_find_in_path("zstd", cctx.zstd_bin, sizeof(cctx.zstd_bin));
		cctx.has_brotli = hw_bake_find_in_path("brotli", cctx.brotli_bin, sizeof(cctx.brotli_bin));
		cctx.has_gzip = hw_bake_find_in_path("gzip", cctx.gzip_bin, sizeof(cctx.gzip_bin));
		if (cctx.has_zstd || cctx.has_brotli || cctx.has_gzip) {
			if (walk_dir(build_dir, compress_file_cb, &cctx, err, err_cap) != 0) {
				rm_rf(build_dir);
				return -1;
			}
		}
	}

	// Step 5: atomically swap <out>/current symlink via temporary symlink + rename(2).
	char tmp_link[PATH_MAX];
	char cur_link[PATH_MAX];
	int tn = snprintf(tmp_link, sizeof(tmp_link), "%s/.current-tmp-%lld-%lld-%lu", out_base, epoch, pid, seq);
	int cn = snprintf(cur_link, sizeof(cur_link), "%s/current", out_base);
	if (tn <= 0 || (size_t)tn >= sizeof(tmp_link) || cn <= 0 || (size_t)cn >= sizeof(cur_link)) {
		set_err(err, err_cap, "symlink path too long");
		rm_rf(build_dir);
		return -1;
	}
	unlink(tmp_link);
	if (symlink(rel_build, tmp_link) != 0) {
		set_err(err, err_cap, "symlink(%s -> %s) failed: %s", tmp_link, rel_build, strerror(errno));
		rm_rf(build_dir);
		return -1;
	}
	if (rename(tmp_link, cur_link) != 0) {
		set_err(err, err_cap, "rename(%s -> %s) failed: %s", tmp_link, cur_link, strerror(errno));
		unlink(tmp_link);
		rm_rf(build_dir);
		return -1;
	}

	return 0;
}

int hw_bake_site_dir(const hw_bake_spec *spec, char *err, size_t err_cap) {
	return bake_execute(spec, 1, err, err_cap);
}

int hw_bake_run(const char *manifest_path, char *err, size_t err_cap) {
	if (!manifest_path || !*manifest_path) {
		set_err(err, err_cap, "manifest path is empty");
		return -1;
	}

	hw_site site;
	if (hw_site_load_file_ex(manifest_path, &site, 1, err, err_cap) != 0) return -1;

	const char *out_base = site.prebake_out[0] ? site.prebake_out : site.root;
	if (!out_base[0]) {
		set_err(err, err_cap, "manifest has neither prebake-out nor root");
		return -1;
	}

	hw_bake_spec spec;
	hw_bake_spec_defaults(&spec);
	spec.src_dir = site.prebake_src[0] ? site.prebake_src : NULL;
	spec.out_dir = out_base;
	spec.build_cmd = site.prebake_cmd[0] ? site.prebake_cmd : NULL;
	spec.ensure_node_modules = 0;
	spec.lightningcss = site.prebake_lightningcss;
	spec.estrogen = site.prebake_estrogen;
	spec.minify = site.prebake_minify;
	spec.compress = site.prebake_compress;
	return bake_execute(&spec, 0, err, err_cap);
}

#else

int hw_bake_parse_env_file(const char *env_file, hw_bake_env_cb cb, void *ud, char *err, size_t err_cap) {
	(void)env_file;
	(void)cb;
	(void)ud;
	if (err && err_cap > 0) snprintf(err, err_cap, "holywisp bake is not supported on this platform");
	return -1;
}

int hw_bake_ensure_bootstrap(const char *out_dir, char *err, size_t err_cap) {
	(void)out_dir;
	if (err && err_cap > 0) snprintf(err, err_cap, "holywisp bake is not supported on this platform");
	return -1;
}

int hw_bake_site_dir(const hw_bake_spec *spec, char *err, size_t err_cap) {
	(void)spec;
	if (err && err_cap > 0) snprintf(err, err_cap, "holywisp bake is not supported on this platform");
	return -1;
}

int hw_bake_find_in_path(const char *tool, char *out, size_t cap) {
	(void)tool;
	if (out && cap > 0) out[0] = '\0';
	return 0;
}

int hw_bake_run(const char *manifest_path, char *err, size_t err_cap) {
	(void)manifest_path;
	if (err && err_cap > 0) snprintf(err, err_cap, "holywisp bake is not supported on this platform");
	return -1;
}

#endif
