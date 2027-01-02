/*
 * src/env/env_registry.c - Persistent JSON registry for holyWisp development environments.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "holywisp/env.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#define ENV_JSON_MAX_BYTES 65536

static const uint8_t ENV_IDENT_LUT[256] = {
    ['-'] = 2, ['.'] = 2, ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1, ['6'] = 1, ['7'] = 1,
    ['8'] = 1, ['9'] = 1, ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1, ['G'] = 1, ['H'] = 1,
    ['I'] = 1, ['J'] = 1, ['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1,
    ['S'] = 1, ['T'] = 1, ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1, ['_'] = 2, ['a'] = 1,
    ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1,
    ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1, ['u'] = 1,
    ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

static const int8_t ENV_HEX_DEC[256] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,
    -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 10, 11, 12, 13, 14, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
};

static const uint8_t ENV_JSON_ESC[256] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    ['"'] = 1, ['\\'] = 1,
};

static const uint8_t ENV_WS_LUT[256] = {[' '] = 1, ['\t'] = 1, ['\n'] = 1, ['\r'] = 1};

static inline void env_copy_str_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strnlen(src, cap - 1);
	if (n > 0) memcpy(dst, src, n);
	dst[n] = '\0';
}

static void set_err(char *err, size_t err_cap, const char *fmt, ...) {
	if (!err || err_cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, err_cap, fmt, ap);
	va_end(ap);
}

static int mkdir_p(const char *path, mode_t mode) {
	if (!path || !path[0]) {
		errno = EINVAL;
		return -1;
	}
	char tmp[HW_ENV_PATH_MAX];
	size_t len = strlen(path);
	if (len >= sizeof(tmp)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(tmp, path, len + 1);
	while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';

	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
	struct stat st;
	if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
		errno = ENOTDIR;
		return -1;
	}
	return 0;
}

void hw_env_state_dir(char *out, size_t cap) {
	if (!out || cap == 0) return;
	const char *env_dir = getenv("HOLYWISP_ENV_STATE_DIR");
	if (env_dir && env_dir[0]) {
		snprintf(out, cap, "%s", env_dir);
		return;
	}
	const char *home = getenv("HOME");
	if (home && home[0]) {
		snprintf(out, cap, "%s/.local/share/holywisp/envs", home);
		return;
	}
	snprintf(out, cap, "/tmp/holywisp-envs");
}

void hw_env_default_rootfs_dir(char *out, size_t cap) {
	if (!out || cap == 0) return;
	const char *env_rootfs = getenv("HOLYWISP_ENV_ROOTFS_DIR");
	if (env_rootfs && env_rootfs[0]) {
		snprintf(out, cap, "%s", env_rootfs);
		return;
	}
	char base[HW_ENV_PATH_MAX];
	hw_env_state_dir(base, sizeof(base));
	int n = snprintf(out, cap, "%s/rootfs/debian13-trixie", base);
	if (n < 0 || (size_t)n >= cap) out[cap - 1] = '\0';
}

int hw_env_valid_ident(const char *s, size_t max_len) {
	if (!s || !s[0] || max_len == 0) return 0;
	if (ENV_IDENT_LUT[(unsigned char)s[0]] != 1) return 0;
	unsigned char prev = (unsigned char)s[0];
	for (size_t len = 1;; len++) {
		unsigned char c = (unsigned char)s[len];
		if (c == '\0') return 1;
		if (len >= max_len || !ENV_IDENT_LUT[c]) return 0;
		if (c == '.' && prev == '.') return 0;
		prev = c;
	}
}

int hw_env_parse_os(const char *os, hw_env_os *out) {
	if (!os || !os[0]) return -1;
	hw_env_os parsed = HW_ENV_OS_LINUX;
	if (strcasecmp(os, "linux") == 0) {
		parsed = HW_ENV_OS_LINUX;
	} else if (strcasecmp(os, "windows") == 0) {
		parsed = HW_ENV_OS_WINDOWS;
	} else if (strcasecmp(os, "macos") == 0) {
		parsed = HW_ENV_OS_MACOS;
	} else {
		return -1;
	}
	if (out) *out = parsed;
	return 0;
}

static const char *os_canonical_name(hw_env_os os) {
	switch (os) {
	case HW_ENV_OS_WINDOWS:
		return "windows";
	case HW_ENV_OS_MACOS:
		return "macos";
	case HW_ENV_OS_LINUX:
	default:
		return "linux";
	}
}

static const char *os_default_arch(hw_env_os os) {
	switch (os) {
	case HW_ENV_OS_WINDOWS:
		return "x86";
	case HW_ENV_OS_MACOS:
		return "arm64";
	case HW_ENV_OS_LINUX:
	default:
		return "x86_64";
	}
}

static inline void json_append_raw_n(hw_buf *out, const char *s, size_t n) {
	if (n > 0) (void)hw_buf_append(out, s, n);
}

static void json_append_escaped(hw_buf *out, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	(void)hw_buf_append_u8(out, '"');
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
		while (*p) {
			const unsigned char *run = p;
			while (*p && !ENV_JSON_ESC[*p]) p++;
			if (p > run) json_append_raw_n(out, (const char *)run, (size_t)(p - run));
			if (!*p) break;
			unsigned char c = *p++;
			switch (c) {
			case '"':
				json_append_raw_n(out, "\\\"", 2);
				break;
			case '\\':
				json_append_raw_n(out, "\\\\", 2);
				break;
			case '\b':
				json_append_raw_n(out, "\\b", 2);
				break;
			case '\f':
				json_append_raw_n(out, "\\f", 2);
				break;
			case '\n':
				json_append_raw_n(out, "\\n", 2);
				break;
			case '\r':
				json_append_raw_n(out, "\\r", 2);
				break;
			case '\t':
				json_append_raw_n(out, "\\t", 2);
				break;
			default: {
				char esc[6] = {'\\', 'u', '0', '0', HEX[c >> 4], HEX[c & 15]};
				json_append_raw_n(out, esc, 6);
				break;
			}
			}
		}
	}
	(void)hw_buf_append_u8(out, '"');
}

static void json_kv_str_n(hw_buf *out, const char *key, size_t klen, const char *val, int comma) {
	if (comma) (void)hw_buf_append_u8(out, ',');
	(void)hw_buf_append_u8(out, '"');
	json_append_raw_n(out, key, klen);
	json_append_raw_n(out, "\":", 2);
	json_append_escaped(out, val);
}

static void json_kv_i64_n(hw_buf *out, const char *key, size_t klen, int64_t val, int comma) {
	if (comma) (void)hw_buf_append_u8(out, ',');
	(void)hw_buf_append_u8(out, '"');
	json_append_raw_n(out, key, klen);
	json_append_raw_n(out, "\":", 2);
	char tmp[24];
	char num[24];
	size_t n = 0;
	uint64_t mag;
	if (val < 0) {
		num[n++] = '-';
		mag = (uint64_t)(-(val + 1)) + 1u;
	} else {
		mag = (uint64_t)val;
	}
	size_t d = 0;
	do {
		tmp[d++] = (char)('0' + (mag % 10u));
		mag /= 10u;
	} while (mag > 0);
	while (d > 0) num[n++] = tmp[--d];
	json_append_raw_n(out, num, n);
}

#define ENV_KV_S(out, k, v, c) json_kv_str_n((out), (k), sizeof(k) - 1, (v), (c))
#define ENV_KV_I(out, k, v, c) json_kv_i64_n((out), (k), sizeof(k) - 1, (v), (c))

void hw_env_record_to_json(const hw_env_record *rec, hw_buf *out) {
	if (!rec || !out) return;
	(void)hw_buf_append_u8(out, '{');
	ENV_KV_S(out, "id", rec->id, 0);
	ENV_KV_S(out, "owner", rec->owner, 1);
	ENV_KV_S(out, "device", rec->device, 1);
	ENV_KV_S(out, "os", rec->os, 1);
	ENV_KV_S(out, "arch", rec->arch, 1);
	ENV_KV_S(out, "preset", rec->preset, 1);
	ENV_KV_S(out, "host", rec->host, 1);
	ENV_KV_I(out, "slot", rec->slot, 1);
	ENV_KV_S(out, "private_ip", rec->private_ip, 1);
	ENV_KV_I(out, "ssh_port", rec->ssh_port, 1);
	ENV_KV_I(out, "dev_port", rec->dev_port, 1);
	ENV_KV_S(out, "int_url", rec->int_url, 1);
	ENV_KV_S(out, "vibeos_url", rec->vibeos_url, 1);
	ENV_KV_S(out, "rootfs_dir", rec->rootfs_dir, 1);
	ENV_KV_S(out, "upper_dir", rec->upper_dir, 1);
	ENV_KV_S(out, "work_dir", rec->work_dir, 1);
	ENV_KV_S(out, "merged_dir", rec->merged_dir, 1);
	ENV_KV_S(out, "snapshots_dir", rec->snapshots_dir, 1);
	ENV_KV_S(out, "remote_session_id", rec->remote_session_id, 1);
	ENV_KV_S(out, "repo", rec->repo, 1);
	ENV_KV_S(out, "repoPath", rec->repo_path, 1);
	ENV_KV_S(out, "toolchain", rec->toolchain, 1);
	ENV_KV_S(out, "vibeSessUrl", rec->vibe_sess_url, 1);
	ENV_KV_S(out, "agyHostUrl", rec->agy_host_url, 1);
	ENV_KV_S(out, "state", rec->state, 1);
	ENV_KV_I(out, "dev_pid", rec->dev_pid, 1);
	ENV_KV_I(out, "ssh_pid", rec->ssh_pid, 1);
	ENV_KV_I(out, "isolated_net", rec->isolated_net, 1);
	ENV_KV_I(out, "created_at", rec->created_at, 1);
	ENV_KV_I(out, "updated_at", rec->updated_at, 1);
	(void)hw_buf_append_u8(out, '}');
}

static inline void skip_ws(const char **pp) {
	const char *p = *pp;
	while (ENV_WS_LUT[(unsigned char)*p]) p++;
	*pp = p;
}

static inline int parse_hex4(const char *p, unsigned int *val_out) {
	int d0 = ENV_HEX_DEC[(unsigned char)p[0]];
	int d1 = ENV_HEX_DEC[(unsigned char)p[1]];
	int d2 = ENV_HEX_DEC[(unsigned char)p[2]];
	int d3 = ENV_HEX_DEC[(unsigned char)p[3]];
	if ((d0 | d1 | d2 | d3) < 0) return -1;
	*val_out = (unsigned int)((d0 << 12) | (d1 << 8) | (d2 << 4) | d3);
	return 0;
}

static int parse_json_string(const char **pp, char *dst, size_t dst_cap) {
	const char *p = *pp;
	if (*p != '"') return -1;
	p++;
	size_t w = 0;
	while (*p && *p != '"') {
		unsigned char ch = (unsigned char)*p++;
		if (ch == '\\') {
			char esc = *p++;
			if (!esc) return -1;
			switch (esc) {
			case '"':
				ch = '"';
				break;
			case '\\':
				ch = '\\';
				break;
			case '/':
				ch = '/';
				break;
			case 'b':
				ch = '\b';
				break;
			case 'f':
				ch = '\f';
				break;
			case 'n':
				ch = '\n';
				break;
			case 'r':
				ch = '\r';
				break;
			case 't':
				ch = '\t';
				break;
			case 'u': {
				unsigned int code = 0;
				if (parse_hex4(p, &code) != 0) return -1;
				p += 4;
				ch = (code < 0x80) ? (unsigned char)code : '?';
				break;
			}
			default:
				return -1;
			}
		}
		if (dst && dst_cap > 0 && w + 1 < dst_cap) dst[w++] = (char)ch;
	}
	if (*p != '"') return -1;
	if (dst && dst_cap > 0) dst[w] = '\0';
	*pp = p + 1;
	return 0;
}

static int parse_json_i64(const char **pp, int64_t *val_out) {
	const char *p = *pp;
	char *end = NULL;
	errno = 0;
	long long v = strtoll(p, &end, 10);
	if (end == p || errno == ERANGE) return -1;
	*val_out = (int64_t)v;
	*pp = end;
	return 0;
}

static int skip_json_value(const char **pp) {
	skip_ws(pp);
	const char *p = *pp;
	if (*p == '"') return parse_json_string(pp, NULL, 0);
	if (*p == '-' || (*p >= '0' && *p <= '9')) {
		int64_t dummy = 0;
		if (parse_json_i64(pp, &dummy) != 0) return -1;
		// Skip optional fractional or exponent part if present.
		p = *pp;
		while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
		*pp = p;
		return 0;
	}
	if (strncmp(p, "true", 4) == 0) {
		*pp = p + 4;
		return 0;
	}
	if (strncmp(p, "false", 5) == 0) {
		*pp = p + 5;
		return 0;
	}
	if (strncmp(p, "null", 4) == 0) {
		*pp = p + 4;
		return 0;
	}
	return -1;
}

static int parse_record_json(const char *json, hw_env_record *out) {
	if (!json || !out) return -1;
	memset(out, 0, sizeof(*out));
	const char *p = json;
	skip_ws(&p);
	if (*p != '{') return -1;
	p++;

	for (;;) {
		skip_ws(&p);
		if (*p == '}') return 0;

		char key[64];
		if (parse_json_string(&p, key, sizeof(key)) != 0) return -1;
		skip_ws(&p);
		if (*p != ':') return -1;
		p++;
		skip_ws(&p);

		int64_t num = 0;
		switch (key[0]) {
		case 'a':
			if (strcmp(key, "arch") == 0) {
				if (parse_json_string(&p, out->arch, sizeof(out->arch)) != 0) return -1;
			} else if (strcmp(key, "agyHostUrl") == 0 || strcmp(key, "agy_host_url") == 0) {
				if (parse_json_string(&p, out->agy_host_url, sizeof(out->agy_host_url)) != 0) return -1;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'c':
			if (strcmp(key, "created_at") == 0) {
				if (parse_json_i64(&p, &num) != 0) return -1;
				out->created_at = num;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'd':
			if (strcmp(key, "device") == 0) {
				if (parse_json_string(&p, out->device, sizeof(out->device)) != 0) return -1;
			} else if (strcmp(key, "dev_port") == 0) {
				if (parse_json_i64(&p, &num) != 0) return -1;
				out->dev_port = (uint16_t)num;
			} else if (strcmp(key, "dev_pid") == 0) {
				if (parse_json_i64(&p, &num) != 0) return -1;
				out->dev_pid = (int)num;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'h':
			if (strcmp(key, "host") == 0) {
				if (parse_json_string(&p, out->host, sizeof(out->host)) != 0) return -1;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'i':
			if (strcmp(key, "id") == 0) {
				if (parse_json_string(&p, out->id, sizeof(out->id)) != 0) return -1;
			} else if (strcmp(key, "int_url") == 0) {
				if (parse_json_string(&p, out->int_url, sizeof(out->int_url)) != 0) return -1;
			} else if (strcmp(key, "isolated_net") == 0) {
				if (parse_json_i64(&p, &num) != 0) return -1;
				out->isolated_net = num ? 1 : 0;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'm':
			if (strcmp(key, "merged_dir") == 0) {
				if (parse_json_string(&p, out->merged_dir, sizeof(out->merged_dir)) != 0) return -1;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'o':
			if (strcmp(key, "owner") == 0) {
				if (parse_json_string(&p, out->owner, sizeof(out->owner)) != 0) return -1;
			} else if (strcmp(key, "os") == 0) {
				if (parse_json_string(&p, out->os, sizeof(out->os)) != 0) return -1;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'p':
			if (strcmp(key, "preset") == 0) {
				if (parse_json_string(&p, out->preset, sizeof(out->preset)) != 0) return -1;
			} else if (strcmp(key, "private_ip") == 0) {
				if (parse_json_string(&p, out->private_ip, sizeof(out->private_ip)) != 0) return -1;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'r':
			if (strcmp(key, "rootfs_dir") == 0) {
				if (parse_json_string(&p, out->rootfs_dir, sizeof(out->rootfs_dir)) != 0) return -1;
			} else if (strcmp(key, "remote_session_id") == 0) {
				if (parse_json_string(&p, out->remote_session_id, sizeof(out->remote_session_id)) != 0) return -1;
			} else if (strcmp(key, "repo") == 0) {
				if (parse_json_string(&p, out->repo, sizeof(out->repo)) != 0) return -1;
			} else if (strcmp(key, "repoPath") == 0 || strcmp(key, "repo_path") == 0) {
				if (parse_json_string(&p, out->repo_path, sizeof(out->repo_path)) != 0) return -1;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 's':
			if (strcmp(key, "state") == 0) {
				if (parse_json_string(&p, out->state, sizeof(out->state)) != 0) return -1;
			} else if (strcmp(key, "slot") == 0) {
				if (parse_json_i64(&p, &num) != 0) return -1;
				out->slot = (int)num;
			} else if (strcmp(key, "ssh_port") == 0) {
				if (parse_json_i64(&p, &num) != 0) return -1;
				out->ssh_port = (uint16_t)num;
			} else if (strcmp(key, "ssh_pid") == 0) {
				if (parse_json_i64(&p, &num) != 0) return -1;
				out->ssh_pid = (int)num;
			} else if (strcmp(key, "snapshots_dir") == 0) {
				if (parse_json_string(&p, out->snapshots_dir, sizeof(out->snapshots_dir)) != 0) return -1;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 't':
			if (strcmp(key, "toolchain") == 0) {
				if (parse_json_string(&p, out->toolchain, sizeof(out->toolchain)) != 0) return -1;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'u':
			if (strcmp(key, "upper_dir") == 0) {
				if (parse_json_string(&p, out->upper_dir, sizeof(out->upper_dir)) != 0) return -1;
			} else if (strcmp(key, "updated_at") == 0) {
				if (parse_json_i64(&p, &num) != 0) return -1;
				out->updated_at = num;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'v':
			if (strcmp(key, "vibeos_url") == 0) {
				if (parse_json_string(&p, out->vibeos_url, sizeof(out->vibeos_url)) != 0) return -1;
			} else if (strcmp(key, "vibeSessUrl") == 0 || strcmp(key, "vibe_sess_url") == 0) {
				if (parse_json_string(&p, out->vibe_sess_url, sizeof(out->vibe_sess_url)) != 0) return -1;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		case 'w':
			if (strcmp(key, "work_dir") == 0) {
				if (parse_json_string(&p, out->work_dir, sizeof(out->work_dir)) != 0) return -1;
			} else {
				if (skip_json_value(&p) != 0) return -1;
			}
			break;
		default:
			if (skip_json_value(&p) != 0) return -1;
			break;
		}

		skip_ws(&p);
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '}') return 0;
		return -1;
	}
}

static int record_json_path(const char *id, char *out, size_t cap) {
	char state_dir[HW_ENV_PATH_MAX];
	hw_env_state_dir(state_dir, sizeof(state_dir));
	int n = snprintf(out, cap, "%s/%s.json", state_dir, id);
	if (n < 0 || (size_t)n >= cap) return -1;
	return 0;
}

static int write_all(int fd, const uint8_t *data, size_t len) {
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

int hw_env_registry_save(const hw_env_record *rec, char *err, size_t err_cap) {
	if (!rec || !hw_env_valid_ident(rec->id, HW_ENV_ID_MAX - 1)) {
		set_err(err, err_cap, "invalid environment id");
		return -1;
	}

	char state_dir[HW_ENV_PATH_MAX];
	hw_env_state_dir(state_dir, sizeof(state_dir));
	if (mkdir_p(state_dir, 0700) != 0) {
		set_err(err, err_cap, "failed to create state dir %s: %s", state_dir, strerror(errno));
		return -1;
	}

	char final_path[HW_ENV_PATH_MAX];
	char tmp_path[HW_ENV_PATH_MAX];
	if (record_json_path(rec->id, final_path, sizeof(final_path)) != 0) {
		set_err(err, err_cap, "record path too long");
		return -1;
	}
	int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", final_path, (long)getpid());
	if (n < 0 || (size_t)n >= sizeof(tmp_path)) {
		set_err(err, err_cap, "temp record path too long");
		return -1;
	}

	hw_buf buf;
	hw_buf_init(&buf);
	hw_env_record_to_json(rec, &buf);
	(void)hw_buf_append_u8(&buf, '\n');

	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) {
		set_err(err, err_cap, "open %s failed: %s", tmp_path, strerror(errno));
		hw_buf_free(&buf);
		return -1;
	}
	if (fchmod(fd, 0600) != 0 || write_all(fd, hw_buf_head(&buf), hw_buf_avail(&buf)) != 0 || fsync(fd) != 0) {
		set_err(err, err_cap, "write %s failed: %s", tmp_path, strerror(errno));
		close(fd);
		unlink(tmp_path);
		hw_buf_free(&buf);
		return -1;
	}
	close(fd);
	hw_buf_free(&buf);

	if (rename(tmp_path, final_path) != 0) {
		set_err(err, err_cap, "rename %s -> %s failed: %s", tmp_path, final_path, strerror(errno));
		unlink(tmp_path);
		return -1;
	}
	return 0;
}

static int record_load_from_path(const char *path, const char *id_hint, hw_env_record *out, char *err,
                                  size_t err_cap) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		set_err(err, err_cap, "environment '%s' not found: %s", id_hint, strerror(errno));
		return -1;
	}

	size_t want = ENV_JSON_MAX_BYTES;
	struct stat st;
	if (fstat(fd, &st) == 0 && st.st_size >= 0 && (size_t)st.st_size < want) {
		want = (size_t)st.st_size;
	}
	char *raw = malloc(want + 1);
	if (!raw) {
		close(fd);
		set_err(err, err_cap, "out of memory");
		return -1;
	}

	size_t total = 0;
	while (total < want) {
		ssize_t r = read(fd, raw + total, want - total);
		if (r < 0) {
			if (errno == EINTR) continue;
			set_err(err, err_cap, "read %s failed: %s", path, strerror(errno));
			free(raw);
			close(fd);
			return -1;
		}
		if (r == 0) break;
		total += (size_t)r;
	}
	close(fd);
	raw[total] = '\0';

	int rc = parse_record_json(raw, out);
	free(raw);
	if (rc != 0 || !hw_env_valid_ident(out->id, HW_ENV_ID_MAX - 1)) {
		set_err(err, err_cap, "corrupt environment record %s", path);
		return -1;
	}
	return 0;
}

int hw_env_registry_load(const char *id, hw_env_record *out, char *err, size_t err_cap) {
	if (!out || !hw_env_valid_ident(id, HW_ENV_ID_MAX - 1)) {
		set_err(err, err_cap, "invalid environment id");
		return -1;
	}

	char path[HW_ENV_PATH_MAX];
	if (record_json_path(id, path, sizeof(path)) != 0) {
		set_err(err, err_cap, "record path too long");
		return -1;
	}

	return record_load_from_path(path, id, out, err, err_cap);
}

static int cmp_record_by_slot(const void *a, const void *b) {
	const hw_env_record *ra = (const hw_env_record *)a;
	const hw_env_record *rb = (const hw_env_record *)b;
	if (ra->slot < rb->slot) return -1;
	if (ra->slot > rb->slot) return 1;
	return strcmp(ra->id, rb->id);
}

int hw_env_registry_list(hw_env_record *out, size_t max_out, size_t *count_out) {
	if (count_out) *count_out = 0;

	char state_dir[HW_ENV_PATH_MAX];
	hw_env_state_dir(state_dir, sizeof(state_dir));
	size_t sdir_len = strlen(state_dir);

	DIR *dir = opendir(state_dir);
	if (!dir) {
		if (errno == ENOENT) return 0;
		return -1;
	}

	hw_env_record *all = calloc(HW_ENV_MAX_RECORDS, sizeof(hw_env_record));
	if (!all) {
		closedir(dir);
		return -1;
	}

	size_t n = 0;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL && n < HW_ENV_MAX_RECORDS) {
		const char *name = de->d_name;
		size_t len = strlen(name);
		if (len <= 5 || memcmp(name + len - 5, ".json", 5) != 0) continue;

		size_t id_len = len - 5;
		if (id_len >= HW_ENV_ID_MAX) continue;
		char id[HW_ENV_ID_MAX];
		memcpy(id, name, id_len);
		id[id_len] = '\0';
		if (!hw_env_valid_ident(id, HW_ENV_ID_MAX - 1)) continue;

		char fpath[HW_ENV_PATH_MAX];
		if (sdir_len + 1 + len >= sizeof(fpath)) continue;
		memcpy(fpath, state_dir, sdir_len);
		fpath[sdir_len] = '/';
		memcpy(fpath + sdir_len + 1, name, len + 1);

		hw_env_record rec;
		if (record_load_from_path(fpath, id, &rec, NULL, 0) == 0) {
			all[n++] = rec;
		}
	}
	closedir(dir);

	if (n > 1) qsort(all, n, sizeof(hw_env_record), cmp_record_by_slot);

	size_t copy_n = n;
	if (out) {
		if (copy_n > max_out) copy_n = max_out;
		if (copy_n > 0) memcpy(out, all, copy_n * sizeof(hw_env_record));
		if (count_out) *count_out = copy_n;
	} else {
		if (count_out) *count_out = n;
	}

	free(all);
	return 0;
}

int hw_env_registry_create(const hw_env_create_req *req, hw_env_record *out, char *err, size_t err_cap) {
	const hw_env_profile *prof = NULL;
	if (req && req->repo && req->repo[0]) {
		prof = hw_env_profile_find(req->repo);
	}

	const char *owner = (req && req->owner && req->owner[0]) ? req->owner : "vida";
	const char *device = (req && req->device && req->device[0]) ? req->device : "devbox";
	const char *os_str = "linux";
	if (req && req->os && req->os[0]) {
		os_str = req->os;
	} else if (prof && prof->default_os && prof->default_os[0]) {
		os_str = prof->default_os;
	}

	if (!hw_env_valid_ident(owner, HW_ENV_USER_MAX - 1)) {
		set_err(err, err_cap, "invalid owner identifier");
		return -1;
	}
	if (!hw_env_valid_ident(device, HW_ENV_DEVICE_MAX - 1)) {
		set_err(err, err_cap, "invalid device identifier");
		return -1;
	}
	hw_env_os os_kind = HW_ENV_OS_LINUX;
	if (hw_env_parse_os(os_str, &os_kind) != 0) {
		set_err(err, err_cap, "unsupported os '%s' (expected linux, windows, or macos)", os_str);
		return -1;
	}

	const char *arch = os_default_arch(os_kind);
	if (req && req->arch && req->arch[0]) {
		arch = req->arch;
	} else if (prof && prof->default_arch && prof->default_arch[0]) {
		arch = prof->default_arch;
	}
	if (!hw_env_valid_ident(arch, HW_ENV_ARCH_MAX - 1)) {
		set_err(err, err_cap, "invalid arch identifier");
		return -1;
	}

	const char *preset = (req && req->preset) ? req->preset : "";
	if (preset[0] && !hw_env_valid_ident(preset, 63)) {
		set_err(err, err_cap, "invalid preset identifier");
		return -1;
	}

	hw_env_record *existing = calloc(HW_ENV_MAX_RECORDS, sizeof(hw_env_record));
	if (!existing) {
		set_err(err, err_cap, "out of memory");
		return -1;
	}
	size_t existing_n = 0;
	if (hw_env_registry_list(existing, HW_ENV_MAX_RECORDS, &existing_n) != 0) {
		free(existing);
		set_err(err, err_cap, "failed to list existing environments");
		return -1;
	}

	uint8_t used_slots[HW_ENV_SLOT_MAX + 1];
	memset(used_slots, 0, sizeof(used_slots));
	for (size_t i = 0; i < existing_n; i++) {
		if (existing[i].slot >= HW_ENV_SLOT_MIN && existing[i].slot <= HW_ENV_SLOT_MAX) {
			used_slots[existing[i].slot] = 1;
		}
	}

	int slot = -1;
	for (int s = HW_ENV_SLOT_MIN; s <= HW_ENV_SLOT_MAX; s++) {
		if (!used_slots[s]) {
			slot = s;
			break;
		}
	}
	if (slot < 0) {
		free(existing);
		set_err(err, err_cap, "no free environment slots in [%d..%d]", HW_ENV_SLOT_MIN, HW_ENV_SLOT_MAX);
		return -1;
	}

	hw_env_record rec;
	memset(&rec, 0, sizeof(rec));

	if (req && req->id && req->id[0]) {
		if (!hw_env_valid_ident(req->id, HW_ENV_ID_MAX - 1)) {
			free(existing);
			set_err(err, err_cap, "invalid environment id '%s'", req->id);
			return -1;
		}
		snprintf(rec.id, sizeof(rec.id), "%s", req->id);
	} else {
		snprintf(rec.id, sizeof(rec.id), "env-%s-%d", os_canonical_name(os_kind), slot);
	}

	for (size_t i = 0; i < existing_n; i++) {
		if (strcmp(existing[i].id, rec.id) == 0) {
			free(existing);
			set_err(err, err_cap, "environment '%s' already exists", rec.id);
			return -1;
		}
	}
	free(existing);

	env_copy_str_trunc(rec.owner, sizeof(rec.owner), owner);
	env_copy_str_trunc(rec.device, sizeof(rec.device), device);
	env_copy_str_trunc(rec.os, sizeof(rec.os), os_canonical_name(os_kind));
	env_copy_str_trunc(rec.arch, sizeof(rec.arch), arch);
	if (preset[0]) env_copy_str_trunc(rec.preset, sizeof(rec.preset), preset);

	if (prof) {
		env_copy_str_trunc(rec.repo, sizeof(rec.repo), prof->slug);
	} else if (req && req->repo && req->repo[0]) {
		env_copy_str_trunc(rec.repo, sizeof(rec.repo), req->repo);
	}

	if (req && req->repo_path && req->repo_path[0]) {
		env_copy_str_trunc(rec.repo_path, sizeof(rec.repo_path), req->repo_path);
	} else if (prof) {
		(void)hw_env_profile_resolve_path(prof, rec.repo_path, sizeof(rec.repo_path));
	}

	if (req && req->toolchain && req->toolchain[0]) {
		env_copy_str_trunc(rec.toolchain, sizeof(rec.toolchain), req->toolchain);
	} else if (prof && prof->toolchain && prof->toolchain[0]) {
		env_copy_str_trunc(rec.toolchain, sizeof(rec.toolchain), prof->toolchain);
	}

	const char *vibe_sess = getenv("HOLYWISP_VIBE_SESS_URL");
	if (!vibe_sess || !vibe_sess[0]) vibe_sess = HW_ENV_DEFAULT_VIBE_SESS_URL;
	env_copy_str_trunc(rec.vibe_sess_url, sizeof(rec.vibe_sess_url), vibe_sess);

	if (prof && prof->uses_agy_host) {
		snprintf(rec.agy_host_url, sizeof(rec.agy_host_url), "https://%s.env.int.eli.gift/agy/", rec.id);
	}

	char host_buf[HW_ENV_HOST_MAX];
	if (gethostname(host_buf, sizeof(host_buf)) == 0 && host_buf[0] != '\0') {
		host_buf[sizeof(host_buf) - 1] = '\0';
		snprintf(rec.host, sizeof(rec.host), "%s", host_buf);
	} else {
		snprintf(rec.host, sizeof(rec.host), "devbox");
	}

	if (hw_env_net_assign_slot(slot, &rec) != 0) {
		set_err(err, err_cap, "failed to assign network slot %d", slot);
		return -1;
	}

	if (req && req->rootfs_dir && req->rootfs_dir[0]) {
		snprintf(rec.rootfs_dir, sizeof(rec.rootfs_dir), "%s", req->rootfs_dir);
	} else {
		hw_env_default_rootfs_dir(rec.rootfs_dir, sizeof(rec.rootfs_dir));
	}

	char state_dir[HW_ENV_PATH_MAX];
	hw_env_state_dir(state_dir, sizeof(state_dir));
	int n1 = snprintf(rec.upper_dir, sizeof(rec.upper_dir), "%s/%s/upper", state_dir, rec.id);
	int n2 = snprintf(rec.work_dir, sizeof(rec.work_dir), "%s/%s/work", state_dir, rec.id);
	int n3 = snprintf(rec.merged_dir, sizeof(rec.merged_dir), "%s/%s/merged", state_dir, rec.id);
	int n4 = snprintf(rec.snapshots_dir, sizeof(rec.snapshots_dir), "%s/%s/snapshots", state_dir, rec.id);
	if (n1 < 0 || (size_t)n1 >= sizeof(rec.upper_dir) || n2 < 0 || (size_t)n2 >= sizeof(rec.work_dir) || n3 < 0 ||
	    (size_t)n3 >= sizeof(rec.merged_dir) || n4 < 0 || (size_t)n4 >= sizeof(rec.snapshots_dir)) {
		set_err(err, err_cap, "environment directory path too long");
		return -1;
	}

	snprintf(rec.state, sizeof(rec.state), "created");
	rec.isolated_net = (req && req->isolated_net) ? 1 : 0;
	int64_t now = (int64_t)time(NULL);
	rec.created_at = now;
	rec.updated_at = now;

	if (hw_env_registry_save(&rec, err, err_cap) != 0) return -1;
	(void)hw_env_ssh_sync_client_config(NULL, 0, NULL, 0);
	if (out) *out = rec;
	return 0;
}

int hw_env_registry_delete(const char *id, char *err, size_t err_cap) {
	if (!hw_env_valid_ident(id, HW_ENV_ID_MAX - 1)) {
		set_err(err, err_cap, "invalid environment id");
		return -1;
	}

	char path[HW_ENV_PATH_MAX];
	if (record_json_path(id, path, sizeof(path)) != 0) {
		set_err(err, err_cap, "record path too long");
		return -1;
	}

	if (unlink(path) != 0) {
		if (errno == ENOENT) {
			set_err(err, err_cap, "environment '%s' not found", id);
		} else {
			set_err(err, err_cap, "unlink %s failed: %s", path, strerror(errno));
		}
		return -1;
	}
	(void)hw_env_ssh_sync_client_config(NULL, 0, NULL, 0);
	return 0;
}
