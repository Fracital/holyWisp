/*
 * src/npm/cold_copy.c - Pure-C11 cold-copy backup CLI and USB LUKS volume state tracker.
 *
 * Unprivileged (zero sudo) CLI for tracking a 2TB USB LUKS cold-storage drive by partition
 * UUID, pulling backups from gdrive/divide/wisp.baby, verifying SHA-256 on the written
 * destination files, and mirroring the COLD ledger atomically across both the host offline
 * state (~/.local/state/holywisp/cold-ledger.json) and the drive (<mount>/.holywisp-cold/ledger.json).
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "cold_copy.h"

#include "holywisp/sha256.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>

#define COLD_IO_BUF_SIZE  262144
#define COLD_MAX_JSON_LEN (16 * 1024 * 1024)

/* ---------- Self-contained ANSI color & formatting helpers ---------- */

static int cold_use_color(int force_color, int force_no_color) {
	if (force_no_color) return 0;
	if (force_color) return 1;
	const char *no_color = getenv("NO_COLOR");
	if (no_color && no_color[0] != '\0') return 0;
	const char *force_env = getenv("FORCE_COLOR");
	if (force_env && force_env[0] != '\0' && strcmp(force_env, "0") != 0) return 1;
	const char *cli_force = getenv("CLICOLOR_FORCE");
	if (cli_force && cli_force[0] != '\0' && strcmp(cli_force, "0") != 0) return 1;
	const char *term = getenv("TERM");
	if (term && strcmp(term, "dumb") == 0) return 0;
	return isatty(STDOUT_FILENO) ? 1 : 0;
}

static const char *c_reset(int color) {
	return color ? "\033[0m" : "";
}

static const char *c_bold(int color) {
	return color ? "\033[1m" : "";
}

static const char *c_dim(int color) {
	return color ? "\033[2m" : "";
}

static const char *c_green(int color) {
	return color ? "\033[38;5;84m" : "";
}

static const char *c_yellow(int color) {
	return color ? "\033[38;5;221m" : "";
}

static const char *c_red(int color) {
	return color ? "\033[38;5;203m" : "";
}

static const char *c_cyan(int color) {
	return color ? "\033[38;5;45m" : "";
}

static const char *c_pill_connected(int color) {
	return color ? "\033[1;30;48;5;84m" : "";
}

static const char *c_pill_locked(int color) {
	return color ? "\033[1;30;48;5;221m" : "";
}

static const char *c_pill_disconnected(int color) {
	return color ? "\033[1;97;48;5;196m" : "";
}

static const char *c_pill_cold(int color) {
	return color ? "\033[1;30;48;5;45m" : "";
}

static void fmt_bytes(uint64_t bytes, char *out, size_t cap) {
	static const char *const units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
	double v = (double)bytes;
	size_t u = 0;
	while (v >= 1024.0 && u + 1 < sizeof(units) / sizeof(units[0])) {
		v /= 1024.0;
		u++;
	}
	if (u == 0) {
		snprintf(out, cap, "%llu B", (unsigned long long)bytes);
	} else {
		snprintf(out, cap, "%.2f %s", v, units[u]);
	}
}

static void fmt_age(int64_t ts, int64_t now, char *out, size_t cap) {
	if (ts <= 0) {
		snprintf(out, cap, "never");
		return;
	}
	int64_t diff = now - ts;
	if (diff < 0) diff = 0;
	if (diff < 60) {
		snprintf(out, cap, "%llds ago", (long long)diff);
	} else if (diff < 3600) {
		snprintf(out, cap, "%lldm ago", (long long)(diff / 60));
	} else if (diff < 86400) {
		snprintf(out, cap, "%lldh %lldm ago", (long long)(diff / 3600), (long long)((diff % 3600) / 60));
	} else {
		snprintf(out, cap, "%lldd %lldh ago", (long long)(diff / 86400), (long long)((diff % 86400) / 3600));
	}
}

static void fmt_iso_utc(int64_t ts, char *out, size_t cap) {
	if (ts <= 0) {
		snprintf(out, cap, "never");
		return;
	}
	time_t t = (time_t)ts;
	struct tm gmt;
	if (!gmtime_r(&t, &gmt)) {
		snprintf(out, cap, "%lld", (long long)ts);
		return;
	}
	strftime(out, cap, "%Y-%m-%dT%H:%M:%SZ", &gmt);
}

static void fmt_capacity_bar(uint64_t used, uint64_t total, int width, int color, char *out, size_t cap) {
	if (width < 4) width = 4;
	if (width > 40) width = 40;
	double pct = total > 0 ? ((double)used * 100.0) / (double)total : 0.0;
	if (pct < 0.0) pct = 0.0;
	if (pct > 100.0) pct = 100.0;
	int filled = (int)((pct / 100.0) * (double)width + 0.5);
	if (filled > width) filled = width;

	const char *bar_col = pct >= 90.0 ? c_red(color) : (pct >= 75.0 ? c_yellow(color) : c_green(color));
	size_t pos = 0;
	int n = snprintf(out + pos, cap - pos, "%s", bar_col);
	if (n > 0 && (size_t)n < cap - pos) pos += (size_t)n;
	for (int i = 0; i < filled; i++) {
		const char *ch = "\xe2\x96\x88";
		size_t clen = strlen(ch);
		if (pos + clen + 1 < cap) {
			memcpy(out + pos, ch, clen);
			pos += clen;
		}
	}
	n = snprintf(out + pos, cap - pos, "%s%s", c_reset(color), c_dim(color));
	if (n > 0 && (size_t)n < cap - pos) pos += (size_t)n;
	for (int i = filled; i < width; i++) {
		const char *ch = "\xe2\x96\x91";
		size_t clen = strlen(ch);
		if (pos + clen + 1 < cap) {
			memcpy(out + pos, ch, clen);
			pos += clen;
		}
	}
	snprintf(out + pos, cap - pos, "%s %5.1f%%", c_reset(color), pct);
}

/* ---------- String & filesystem helpers ---------- */

static void copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strlen(src);
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static void trim_right(char *s) {
	if (!s) return;
	size_t n = strlen(s);
	while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
		s[--n] = '\0';
	}
}

static int mkdir_p(const char *path, mode_t mode) {
	if (!path || !path[0]) return -1;
	char tmp[PATH_MAX];
	if (strlen(path) >= sizeof(tmp)) {
		errno = ENAMETOOLONG;
		return -1;
	}
	copy_str(tmp, sizeof(tmp), path);
	size_t len = strlen(tmp);
	while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';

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

static int ensure_parent_dir(const char *file_path) {
	char dir[PATH_MAX];
	copy_str(dir, sizeof(dir), file_path);
	char *slash = strrchr(dir, '/');
	if (!slash || slash == dir) return 0;
	*slash = '\0';
	return mkdir_p(dir, 0755);
}

static int read_small_file(const char *path, char *out, size_t cap) {
	if (!path || !out || cap == 0) return -1;
	out[0] = '\0';
	int fd = open(path, O_RDONLY);
	if (fd < 0) return -1;
	size_t total = 0;
	while (total + 1 < cap) {
		ssize_t r = read(fd, out + total, cap - 1 - total);
		if (r < 0) {
			if (errno == EINTR) continue;
			close(fd);
			return -1;
		}
		if (r == 0) break;
		total += (size_t)r;
	}
	close(fd);
	out[total] = '\0';
	return 0;
}

static int read_entire_file(const char *path, char **out_buf, size_t *out_len) {
	if (!path || !out_buf) return -1;
	*out_buf = NULL;
	if (out_len) *out_len = 0;

	int fd = open(path, O_RDONLY);
	if (fd < 0) return -1;

	struct stat st;
	if (fstat(fd, &st) != 0) {
		close(fd);
		return -1;
	}
	if (st.st_size < 0 || (uint64_t)st.st_size > COLD_MAX_JSON_LEN) {
		close(fd);
		errno = EFBIG;
		return -1;
	}

	size_t cap = (size_t)st.st_size + 1;
	char *buf = malloc(cap);
	if (!buf) {
		close(fd);
		return -1;
	}
	size_t total = 0;
	while (total < (size_t)st.st_size) {
		ssize_t r = read(fd, buf + total, (size_t)st.st_size - total);
		if (r < 0) {
			if (errno == EINTR) continue;
			free(buf);
			close(fd);
			return -1;
		}
		if (r == 0) break;
		total += (size_t)r;
	}
	close(fd);
	buf[total] = '\0';
	*out_buf = buf;
	if (out_len) *out_len = total;
	return 0;
}

static int write_all_fd(int fd, const char *data, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		off += (size_t)w;
	}
	return 0;
}

/* Atomic write: create temp file in same dir, write, fsync, close, rename, fsync parent dir. */
static int atomic_write_file(const char *path, const char *data, size_t len) {
	if (!path || !data) return -1;
	if (ensure_parent_dir(path) != 0) return -1;

	char tmp_path[PATH_MAX];
	int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", path, (long)getpid());
	if (n < 0 || (size_t)n >= sizeof(tmp_path)) {
		errno = ENAMETOOLONG;
		return -1;
	}

	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) return -1;

	if (write_all_fd(fd, data, len) != 0) {
		int saved = errno;
		close(fd);
		unlink(tmp_path);
		errno = saved;
		return -1;
	}
	if (fsync(fd) != 0) {
		int saved = errno;
		close(fd);
		unlink(tmp_path);
		errno = saved;
		return -1;
	}
	if (close(fd) != 0) {
		int saved = errno;
		unlink(tmp_path);
		errno = saved;
		return -1;
	}
	if (rename(tmp_path, path) != 0) {
		int saved = errno;
		unlink(tmp_path);
		errno = saved;
		return -1;
	}

	/* Best-effort parent directory fsync so rename is durable on USB/LUKS volumes. */
	char dir[PATH_MAX];
	copy_str(dir, sizeof(dir), path);
	char *slash = strrchr(dir, '/');
	if (slash && slash != dir) {
		*slash = '\0';
		int dfd = open(dir, O_RDONLY | O_DIRECTORY);
		if (dfd >= 0) {
			(void)fsync(dfd);
			close(dfd);
		}
	}
	return 0;
}

/* ---------- Minimal dynamic string builder & JSON codec ---------- */

typedef struct {
	char *data;
	size_t len;
	size_t cap;
	int err;
} str_buf;

static void sb_free(str_buf *sb) {
	free(sb->data);
	sb->data = NULL;
	sb->len = 0;
	sb->cap = 0;
}

static int sb_reserve(str_buf *sb, size_t add) {
	if (sb->err) return -1;
	size_t need = sb->len + add + 1;
	if (need <= sb->cap) return 0;
	size_t ncap = sb->cap ? sb->cap * 2 : 1024;
	while (ncap < need) ncap *= 2;
	char *p = realloc(sb->data, ncap);
	if (!p) {
		sb->err = 1;
		return -1;
	}
	sb->data = p;
	sb->cap = ncap;
	return 0;
}

static void sb_append(str_buf *sb, const char *s, size_t n) {
	if (n == 0 || sb_reserve(sb, n) != 0) return;
	memcpy(sb->data + sb->len, s, n);
	sb->len += n;
	sb->data[sb->len] = '\0';
}

static void sb_puts(str_buf *sb, const char *s) {
	sb_append(sb, s, strlen(s));
}

static void sb_putc(str_buf *sb, char c) {
	if (sb_reserve(sb, 1) != 0) return;
	sb->data[sb->len++] = c;
	sb->data[sb->len] = '\0';
}

static void sb_append_u64(str_buf *sb, uint64_t v) {
	char tmp[24];
	char *p = tmp + sizeof(tmp);
	do {
		*--p = (char)('0' + (v % 10u));
		v /= 10u;
	} while (v != 0);
	sb_append(sb, p, (size_t)((tmp + sizeof(tmp)) - p));
}

static void sb_append_i64(str_buf *sb, int64_t v) {
	if (v < 0) {
		sb_putc(sb, '-');
		sb_append_u64(sb, (uint64_t)(-(v + 1)) + 1u);
	} else {
		sb_append_u64(sb, (uint64_t)v);
	}
}

static void sb_json_str(str_buf *sb, const char *s) {
	if (!s || !s[0]) {
		sb_append(sb, "\"\"", 2);
		return;
	}
	size_t slen = strlen(s);
	if (sb_reserve(sb, slen + 2) != 0) return;
	sb->data[sb->len++] = '"';
	size_t i = 0;
	while (i < slen) {
		size_t start = i;
		while (i < slen) {
			unsigned char c = (unsigned char)s[i];
			if (c == '"' || c == '\\' || c < 0x20) break;
			i++;
		}
		if (i > start) {
			size_t run = i - start;
			if (sb_reserve(sb, run + 1) != 0) return;
			memcpy(sb->data + sb->len, s + start, run);
			sb->len += run;
		}
		if (i >= slen) break;
		unsigned char c = (unsigned char)s[i++];
		switch (c) {
		case '"':
			sb_append(sb, "\\\"", 2);
			break;
		case '\\':
			sb_append(sb, "\\\\", 2);
			break;
		case '\n':
			sb_append(sb, "\\n", 2);
			break;
		case '\r':
			sb_append(sb, "\\r", 2);
			break;
		case '\t':
			sb_append(sb, "\\t", 2);
			break;
		default: {
			static const char hex[] = "0123456789abcdef";
			char esc[6] = {'\\', 'u', '0', '0', hex[(c >> 4) & 0xfu], hex[c & 0xfu]};
			sb_append(sb, esc, 6);
			break;
		}
		}
	}
	if (sb_reserve(sb, 1) != 0) return;
	sb->data[sb->len++] = '"';
	sb->data[sb->len] = '\0';
}

static inline const char *json_skip_ws(const char *p) {
	while ((unsigned char)*p <= ' ' && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
	return p;
}

static const char *json_parse_str(const char *p, char *out, size_t cap) {
	p = json_skip_ws(p);
	if (*p != '"') return NULL;
	p++;
	/* Fast path: unescaped run copied with one memcpy. */
	const char *start = p;
	while (*p && *p != '"' && *p != '\\') p++;
	if (*p == '"') {
		if (out && cap > 0) {
			size_t n = (size_t)(p - start);
			if (n >= cap) n = cap - 1;
			if (n > 0) memcpy(out, start, n);
			out[n] = '\0';
		}
		return p + 1;
	}
	size_t pos = 0;
	if (out && cap > 0) {
		size_t n = (size_t)(p - start);
		if (n >= cap) n = cap - 1;
		if (n > 0) memcpy(out, start, n);
		pos = n;
	}
	while (*p && *p != '"') {
		char ch = *p++;
		if (ch == '\\') {
			if (!*p) return NULL;
			char esc = *p++;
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
			case 'n':
				ch = '\n';
				break;
			case 'r':
				ch = '\r';
				break;
			case 't':
				ch = '\t';
				break;
			default:
				ch = esc;
				break;
			}
		}
		if (out && cap > 0 && pos + 1 < cap) out[pos++] = ch;
	}
	if (*p != '"') return NULL;
	if (out && cap > 0) out[pos] = '\0';
	return p + 1;
}

static const char *json_parse_i64(const char *p, int64_t *out) {
	p = json_skip_ws(p);
	if (!p) return NULL;
	int neg = 0;
	if (*p == '-') {
		neg = 1;
		p++;
	}
	if (*p < '0' || *p > '9') return NULL;
	uint64_t v = 0;
	while (*p >= '0' && *p <= '9') {
		v = v * 10u + (uint64_t)(*p++ - '0');
	}
	if (out) *out = neg ? -(int64_t)v : (int64_t)v;
	return p;
}

static const char *json_parse_u64(const char *p, uint64_t *out) {
	p = json_skip_ws(p);
	if (!p || *p < '0' || *p > '9') return NULL;
	uint64_t v = 0;
	while (*p >= '0' && *p <= '9') {
		v = v * 10u + (uint64_t)(*p++ - '0');
	}
	if (out) *out = v;
	return p;
}

static const char *json_skip_value(const char *p) {
	p = json_skip_ws(p);
	if (!p || !*p) return NULL;
	if (*p == '"') return json_parse_str(p, NULL, 0);
	if (*p == '{' || *p == '[') {
		char open_c = *p;
		char close_c = open_c == '{' ? '}' : ']';
		int depth = 1;
		p++;
		while (*p && depth > 0) {
			if (*p == '"') {
				p = json_parse_str(p, NULL, 0);
				if (!p) return NULL;
				continue;
			}
			if (*p == open_c)
				depth++;
			else if (*p == close_c)
				depth--;
			p++;
		}
		return depth == 0 ? p : NULL;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
	return p;
}

/* ---------- Public helpers: state string, config, SHA-256 ---------- */

const char *hw_cold_state_str(hw_cold_vol_state st) {
	switch (st) {
	case HW_COLD_STATE_CONNECTED:
		return "CONNECTED";
	case HW_COLD_STATE_LOCKED:
		return "CONNECTED (LOCKED)";
	case HW_COLD_STATE_DISCONNECTED:
	default:
		return "DISCONNECTED";
	}
}

void hw_cold_config_default(hw_cold_config *cfg) {
	if (!cfg) return;
	memset(cfg, 0, sizeof(*cfg));
	copy_str(cfg->uuid, sizeof(cfg->uuid), HW_COLD_DEFAULT_UUID);
	copy_str(cfg->slot, sizeof(cfg->slot), HW_COLD_DEFAULT_SLOT);
	copy_str(cfg->label, sizeof(cfg->label), "cold-2tb");
	copy_str(cfg->model, sizeof(cfg->model), HW_COLD_DEFAULT_MODEL);
	copy_str(cfg->default_source, sizeof(cfg->default_source), "gdrive");
	copy_str(cfg->default_remote, sizeof(cfg->default_remote), "gdrive:divide-backups");

	const char *home = getenv("HOME");
	if (!home || !home[0]) home = "/tmp";

	const char *env_state = getenv("HW_COLD_STATE_DIR");
	if (env_state && env_state[0]) {
		copy_str(cfg->state_dir, sizeof(cfg->state_dir), env_state);
	} else {
		snprintf(cfg->state_dir, sizeof(cfg->state_dir), "%s/.local/state/holywisp", home);
	}

	const char *env_cfg = getenv("HW_COLD_CONFIG");
	if (env_cfg && env_cfg[0]) {
		copy_str(cfg->config_path, sizeof(cfg->config_path), env_cfg);
	} else {
		snprintf(cfg->config_path, sizeof(cfg->config_path), "%s/.config/holywisp/cold.json", home);
	}
}

int hw_cold_config_load(const char *path, hw_cold_config *cfg) {
	if (!path || !cfg) return -1;
	char *buf = NULL;
	if (read_entire_file(path, &buf, NULL) != 0) return -1;

	const char *p = json_skip_ws(buf);
	if (*p != '{') {
		free(buf);
		errno = EINVAL;
		return -1;
	}
	p++;
	while (*p) {
		p = json_skip_ws(p);
		if (*p == '}') break;
		if (*p == ',') {
			p++;
			continue;
		}
		char key[64];
		p = json_parse_str(p, key, sizeof(key));
		if (!p) break;
		p = json_skip_ws(p);
		if (*p != ':') break;
		p = json_skip_ws(p + 1);

		char val[512];
		if (*p == '"') {
			p = json_parse_str(p, val, sizeof(val));
			if (!p) break;
			if (strcmp(key, "uuid") == 0 && val[0])
				copy_str(cfg->uuid, sizeof(cfg->uuid), val);
			else if (strcmp(key, "slot") == 0 && val[0])
				copy_str(cfg->slot, sizeof(cfg->slot), val);
			else if (strcmp(key, "label") == 0 && val[0])
				copy_str(cfg->label, sizeof(cfg->label), val);
			else if (strcmp(key, "model") == 0 && val[0])
				copy_str(cfg->model, sizeof(cfg->model), val);
			else if (strcmp(key, "default_source") == 0 && val[0])
				copy_str(cfg->default_source, sizeof(cfg->default_source), val);
			else if (strcmp(key, "default_remote") == 0 && val[0])
				copy_str(cfg->default_remote, sizeof(cfg->default_remote), val);
			else if (strcmp(key, "state_dir") == 0 && val[0])
				copy_str(cfg->state_dir, sizeof(cfg->state_dir), val);
		} else {
			p = json_skip_value(p);
			if (!p) break;
		}
	}
	free(buf);
	return 0;
}

static int sha256_file_buf(const char *path, uint8_t *io, size_t io_cap, char out_hex[65], uint64_t *out_size) {
	if (!path || !out_hex) return -1;
	int fd = open(path, O_RDONLY);
	if (fd < 0) return -1;

	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	uint64_t total = 0;
	for (;;) {
		ssize_t r = read(fd, io, io_cap);
		if (r < 0) {
			if (errno == EINTR) continue;
			int saved = errno;
			close(fd);
			errno = saved;
			return -1;
		}
		if (r == 0) break;
		hw_sha256_update(&ctx, io, (size_t)r);
		total += (uint64_t)r;
	}
	close(fd);

	uint8_t digest[HW_SHA256_LEN];
	hw_sha256_final(&ctx, digest);
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		out_hex[i * 2] = hex[(digest[i] >> 4) & 0x0f];
		out_hex[i * 2 + 1] = hex[digest[i] & 0x0f];
	}
	out_hex[64] = '\0';
	if (out_size) *out_size = total;
	return 0;
}

int hw_cold_sha256_file(const char *path, char out_hex[65], uint64_t *out_size) {
	uint8_t *io = malloc(COLD_IO_BUF_SIZE);
	if (!io) return -1;
	int rc = sha256_file_buf(path, io, COLD_IO_BUF_SIZE, out_hex, out_size);
	int saved = errno;
	free(io);
	errno = saved;
	return rc;
}

/* ---------- Volume detection (/dev/disk/by-uuid, /sys/block, /proc/mounts, lsblk) ---------- */

static void parent_disk_name(const char *part_name, char *out, size_t cap) {
	copy_str(out, cap, part_name);
	size_t n = strlen(out);
	if (n == 0) return;

	/* nvme0n1p1 or mmcblk0p1 -> strip p<digits> */
	if (strncmp(out, "nvme", 4) == 0 || strncmp(out, "mmcblk", 6) == 0 || strncmp(out, "loop", 4) == 0) {
		size_t i = n;
		while (i > 0 && isdigit((unsigned char)out[i - 1])) i--;
		if (i > 0 && i < n && out[i - 1] == 'p') {
			out[i - 1] = '\0';
			return;
		}
	}
	/* sdb1 -> sdb */
	while (n > 0 && isdigit((unsigned char)out[n - 1])) out[--n] = '\0';
}

static void unescape_mount_path(const char *in, char *out, size_t cap) {
	size_t pos = 0;
	for (size_t i = 0; in[i] && pos + 1 < cap; i++) {
		if (in[i] == '\\' && in[i + 1] >= '0' && in[i + 1] <= '7' && in[i + 2] >= '0' && in[i + 2] <= '7' &&
		    in[i + 3] >= '0' && in[i + 3] <= '7') {
			unsigned val = (unsigned)(in[i + 1] - '0') * 64u + (unsigned)(in[i + 2] - '0') * 8u +
			               (unsigned)(in[i + 3] - '0');
			out[pos++] = (char)val;
			i += 3;
		} else {
			out[pos++] = in[i];
		}
	}
	out[pos] = '\0';
}

static void probe_sysfs(const char *sys_block, const char *part_name, hw_cold_volume *vol) {
	char disk[128];
	parent_disk_name(part_name, disk, sizeof(disk));
	if (disk[0]) snprintf(vol->parent_dev, sizeof(vol->parent_dev), "/dev/%s", disk);

	char path[PATH_MAX];
	char buf[256];

	/* Model from /sys/block/<disk>/device/model */
	snprintf(path, sizeof(path), "%s/%s/device/model", sys_block, disk);
	if (read_small_file(path, buf, sizeof(buf)) == 0) {
		trim_right(buf);
		if (buf[0]) copy_str(vol->model, sizeof(vol->model), buf);
	}

	/* Sector size (512B units) from /sys/block/<disk>/<part>/size or /sys/block/<disk>/size */
	snprintf(path, sizeof(path), "%s/%s/%s/size", sys_block, disk, part_name);
	if (read_small_file(path, buf, sizeof(buf)) != 0) {
		snprintf(path, sizeof(path), "%s/%s/size", sys_block, disk);
		(void)read_small_file(path, buf, sizeof(buf));
	}
	trim_right(buf);
	if (buf[0] && isdigit((unsigned char)buf[0])) {
		uint64_t sectors = strtoull(buf, NULL, 10);
		if (sectors > 0 && vol->total_bytes == 0) vol->total_bytes = sectors * 512ULL;
	}

	/* Check holders for an unlocked dm-crypt mapping: /sys/block/<disk>/<part>/holders/dm-* */
	snprintf(path, sizeof(path), "%s/%s/%s/holders", sys_block, disk, part_name);
	DIR *dir = opendir(path);
	if (!dir) {
		snprintf(path, sizeof(path), "%s/%s/holders", sys_block, part_name);
		dir = opendir(path);
	}
	if (dir) {
		struct dirent *de;
		while ((de = readdir(dir)) != NULL) {
			if (strncmp(de->d_name, "dm-", 3) == 0) {
				vol->unlocked = 1;
				char dm_name_path[PATH_MAX];
				char dm_name[128];
				snprintf(dm_name_path, sizeof(dm_name_path), "%s/%s/dm/name", sys_block, de->d_name);
				if (read_small_file(dm_name_path, dm_name, sizeof(dm_name)) == 0) {
					trim_right(dm_name);
					if (dm_name[0]) {
						snprintf(vol->mapper_dev, sizeof(vol->mapper_dev), "/dev/mapper/%s", dm_name);
					}
				}
				if (!vol->mapper_dev[0]) {
					snprintf(vol->mapper_dev, sizeof(vol->mapper_dev), "/dev/%.250s", de->d_name);
				}
				break;
			}
		}
		closedir(dir);
	}
}

static int dev_matches_mount(const char *mnt_dev, const hw_cold_volume *vol) {
	if (!mnt_dev || !mnt_dev[0]) return 0;
	if (vol->mapper_dev[0] && strcmp(mnt_dev, vol->mapper_dev) == 0) return 1;
	if (vol->block_dev[0] && strcmp(mnt_dev, vol->block_dev) == 0) return 1;
	if (vol->uuid[0] && strstr(mnt_dev, vol->uuid) != NULL) return 1;

	/* Compare canonical realpaths when both exist (e.g., /dev/mapper/luks-... -> /dev/dm-0). */
	char r_mnt[PATH_MAX];
	char r_tgt[PATH_MAX];
	if (realpath(mnt_dev, r_mnt) != NULL) {
		if (vol->mapper_dev[0] && realpath(vol->mapper_dev, r_tgt) != NULL && strcmp(r_mnt, r_tgt) == 0) return 1;
		if (vol->block_dev[0] && realpath(vol->block_dev, r_tgt) != NULL && strcmp(r_mnt, r_tgt) == 0) return 1;
	}
	return 0;
}

static int probe_proc_mounts(const char *mounts_path, hw_cold_volume *vol) {
	FILE *fp = fopen(mounts_path, "r");
	if (!fp) return -1;

	char line[2048];
	int found = 0;
	while (fgets(line, sizeof(line), fp) != NULL) {
		char dev[512];
		char mnt_raw[1024];
		char fstype[64];
		if (sscanf(line, "%511s %1023s %63s", dev, mnt_raw, fstype) != 3) continue;
		if (dev_matches_mount(dev, vol)) {
			unescape_mount_path(mnt_raw, vol->mount_point, sizeof(vol->mount_point));
			copy_str(vol->fstype, sizeof(vol->fstype), fstype);
			if (!vol->mapper_dev[0] && strncmp(dev, "/dev/mapper/", 12) == 0) {
				copy_str(vol->mapper_dev, sizeof(vol->mapper_dev), dev);
				vol->unlocked = 1;
			}
			found = 1;
			break;
		}
	}
	fclose(fp);
	return found ? 0 : -1;
}

static int exec_capture_stdout(char *const argv[], char *out, size_t cap) {
	if (!argv || !argv[0] || !out || cap == 0) return -1;
	out[0] = '\0';

	int pfd[2];
	if (pipe(pfd) != 0) return -1;

	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return -1;
	}
	if (pid == 0) {
		close(pfd[0]);
		dup2(pfd[1], STDOUT_FILENO);
		int dn = open("/dev/null", O_WRONLY);
		if (dn >= 0) {
			dup2(dn, STDERR_FILENO);
			if (dn > 2) close(dn);
		}
		close(pfd[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(pfd[1]);

	size_t total = 0;
	while (total + 1 < cap) {
		ssize_t r = read(pfd[0], out + total, cap - 1 - total);
		if (r < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (r == 0) break;
		total += (size_t)r;
	}
	close(pfd[0]);
	out[total] = '\0';

	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
	return (WIFEXITED(st) && WEXITSTATUS(st) == 0) ? 0 : -1;
}

/* Parse a single lsblk JSON object recursively to find a node matching target_uuid. */
static int parse_lsblk_node(const char **pp, const char *target_uuid, const char *parent_model, hw_cold_volume *vol) {
	const char *p = json_skip_ws(*pp);
	if (*p != '{') return 0;
	p++;

	char name[128] = {0};
	char kname[128] = {0};
	char uuid[128] = {0};
	char model[128] = {0};
	char fstype[64] = {0};
	char mountpoint[512] = {0};
	char label[128] = {0};
	char type[32] = {0};
	uint64_t size_b = 0;

	/* Child crypt info if this node itself matches target_uuid. */
	char child_mount[512] = {0};
	char child_fstype[64] = {0};
	char child_mapper[256] = {0};
	char child_label[128] = {0};
	int child_unlocked = 0;
	int found_in_children = 0;

	const char *children_start = NULL;

	while (*p) {
		p = json_skip_ws(p);
		if (*p == '}') {
			p++;
			break;
		}
		if (*p == ',') {
			p++;
			continue;
		}
		char key[64];
		p = json_parse_str(p, key, sizeof(key));
		if (!p) return 0;
		p = json_skip_ws(p);
		if (*p != ':') return 0;
		p = json_skip_ws(p + 1);

		if (strcmp(key, "children") == 0 && *p == '[') {
			children_start = p;
			p = json_skip_value(p);
			if (!p) return 0;
		} else if (*p == '"') {
			char v[512];
			p = json_parse_str(p, v, sizeof(v));
			if (!p) return 0;
			if (strcmp(key, "name") == 0)
				copy_str(name, sizeof(name), v);
			else if (strcmp(key, "kname") == 0)
				copy_str(kname, sizeof(kname), v);
			else if (strcmp(key, "uuid") == 0)
				copy_str(uuid, sizeof(uuid), v);
			else if (strcmp(key, "model") == 0)
				copy_str(model, sizeof(model), v);
			else if (strcmp(key, "fstype") == 0)
				copy_str(fstype, sizeof(fstype), v);
			else if (strcmp(key, "mountpoint") == 0)
				copy_str(mountpoint, sizeof(mountpoint), v);
			else if (strcmp(key, "label") == 0)
				copy_str(label, sizeof(label), v);
			else if (strcmp(key, "type") == 0)
				copy_str(type, sizeof(type), v);
		} else if (strcmp(key, "size") == 0 && isdigit((unsigned char)*p)) {
			p = json_parse_u64(p, &size_b);
			if (!p) return 0;
		} else {
			p = json_skip_value(p);
			if (!p) return 0;
		}
	}
	*pp = p;

	const char *eff_model = model[0] ? model : (parent_model ? parent_model : "");

	if (uuid[0] && strcasecmp(uuid, target_uuid) == 0) {
		if (kname[0] && !vol->block_dev[0])
			snprintf(vol->block_dev, sizeof(vol->block_dev), "/dev/%s", kname);
		else if (name[0] && !vol->block_dev[0])
			snprintf(vol->block_dev, sizeof(vol->block_dev), "/dev/%s", name);
		if (eff_model[0]) copy_str(vol->model, sizeof(vol->model), eff_model);
		if (label[0]) copy_str(vol->label, sizeof(vol->label), label);
		if (fstype[0] && !vol->fstype[0]) copy_str(vol->fstype, sizeof(vol->fstype), fstype);
		if (size_b > 0 && vol->total_bytes == 0) vol->total_bytes = size_b;
		if (mountpoint[0] && !vol->mount_point[0]) copy_str(vol->mount_point, sizeof(vol->mount_point), mountpoint);

		/* Inspect direct child crypt node if present. */
		if (children_start) {
			const char *cp = children_start + 1;
			while (*cp) {
				cp = json_skip_ws(cp);
				if (*cp == ']') break;
				if (*cp == ',') {
					cp++;
					continue;
				}
				if (*cp == '{') {
					hw_cold_volume tmp;
					memset(&tmp, 0, sizeof(tmp));
					/* Walk child keys quickly to extract crypt mapper & mountpoint. */
					const char *q = cp + 1;
					while (*q) {
						q = json_skip_ws(q);
						if (*q == '}') {
							q++;
							break;
						}
						if (*q == ',') {
							q++;
							continue;
						}
						char ck[64];
						q = json_parse_str(q, ck, sizeof(ck));
						if (!q) break;
						q = json_skip_ws(q);
						if (*q != ':') break;
						q = json_skip_ws(q + 1);
						if (*q == '"') {
							char cv[512];
							q = json_parse_str(q, cv, sizeof(cv));
							if (!q) break;
							if (strcmp(ck, "name") == 0 && cv[0])
								snprintf(child_mapper, sizeof(child_mapper), "/dev/mapper/%.243s", cv);
							else if (strcmp(ck, "mountpoint") == 0 && cv[0])
								copy_str(child_mount, sizeof(child_mount), cv);
							else if (strcmp(ck, "fstype") == 0 && cv[0])
								copy_str(child_fstype, sizeof(child_fstype), cv);
							else if (strcmp(ck, "label") == 0 && cv[0])
								copy_str(child_label, sizeof(child_label), cv);
							else if (strcmp(ck, "type") == 0 && strcmp(cv, "crypt") == 0)
								child_unlocked = 1;
						} else {
							q = json_skip_value(q);
							if (!q) break;
						}
					}
					cp = q;
				} else {
					cp = json_skip_value(cp);
					if (!cp) break;
				}
			}
		}
		if (child_unlocked) vol->unlocked = 1;
		if (child_mapper[0] && !vol->mapper_dev[0]) copy_str(vol->mapper_dev, sizeof(vol->mapper_dev), child_mapper);
		if (child_mount[0] && !vol->mount_point[0]) copy_str(vol->mount_point, sizeof(vol->mount_point), child_mount);
		if (child_fstype[0]) copy_str(vol->fstype, sizeof(vol->fstype), child_fstype);
		if (child_label[0]) copy_str(vol->label, sizeof(vol->label), child_label);
		return 1;
	}

	if (children_start) {
		const char *cp = children_start + 1;
		while (*cp) {
			cp = json_skip_ws(cp);
			if (*cp == ']') break;
			if (*cp == ',') {
				cp++;
				continue;
			}
			if (*cp == '{') {
				if (parse_lsblk_node(&cp, target_uuid, eff_model, vol)) found_in_children = 1;
			} else {
				cp = json_skip_value(cp);
				if (!cp) break;
			}
		}
	}
	return found_in_children;
}

static int parse_lsblk_json(const char *json, const char *target_uuid, hw_cold_volume *vol) {
	if (!json || !target_uuid) return 0;
	const char *p = strstr(json, "\"blockdevices\"");
	if (!p) return 0;
	p = strchr(p, '[');
	if (!p) return 0;
	p++;
	while (*p) {
		p = json_skip_ws(p);
		if (*p == ']') break;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '{') {
			if (parse_lsblk_node(&p, target_uuid, "", vol)) return 1;
		} else {
			p = json_skip_value(p);
			if (!p) break;
		}
	}
	return 0;
}

int hw_cold_probe_volume(const hw_cold_config *cfg, const hw_cold_probe_env *env, hw_cold_volume *out) {
	if (!cfg || !out) return -1;
	memset(out, 0, sizeof(*out));
	copy_str(out->uuid, sizeof(out->uuid), cfg->uuid);
	copy_str(out->slot, sizeof(out->slot), cfg->slot);
	copy_str(out->label, sizeof(out->label), cfg->label);
	copy_str(out->model, sizeof(out->model), cfg->model);
	out->state = HW_COLD_STATE_DISCONNECTED;

	/* Explicit mount override (e.g., --mount /mnt/cold). */
	if (cfg->mount_override[0]) {
		struct stat st;
		if (stat(cfg->mount_override, &st) == 0 && S_ISDIR(st.st_mode)) {
			copy_str(out->mount_point, sizeof(out->mount_point), cfg->mount_override);
			copy_str(out->fstype, sizeof(out->fstype), "override");
			out->unlocked = 1;
			out->state = HW_COLD_STATE_CONNECTED;
			struct statvfs sv;
			if (statvfs(out->mount_point, &sv) == 0) {
				out->total_bytes = (uint64_t)sv.f_blocks * (uint64_t)sv.f_frsize;
				out->avail_bytes = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
				out->used_bytes = out->total_bytes >= out->avail_bytes ? out->total_bytes - out->avail_bytes : 0;
			}
			return 0;
		}
		return 0;
	}

	const char *by_uuid = (env && env->dev_by_uuid_dir) ? env->dev_by_uuid_dir : "/dev/disk/by-uuid";
	const char *mounts = (env && env->proc_mounts_path) ? env->proc_mounts_path : "/proc/mounts";
	const char *sys_block = (env && env->sys_block_dir) ? env->sys_block_dir : "/sys/block";

	int attached = 0;
	char uuid_link[PATH_MAX];
	snprintf(uuid_link, sizeof(uuid_link), "%s/%s", by_uuid, cfg->uuid);

	struct stat lst;
	if (lstat(uuid_link, &lst) == 0) {
		attached = 1;
		char resolved[PATH_MAX];
		if (realpath(uuid_link, resolved) != NULL) {
			copy_str(out->block_dev, sizeof(out->block_dev), resolved);
		} else if (S_ISLNK(lst.st_mode)) {
			char target[PATH_MAX];
			ssize_t rl = readlink(uuid_link, target, sizeof(target) - 1);
			if (rl > 0) {
				target[rl] = '\0';
				const char *base = strrchr(target, '/');
				base = base ? base + 1 : target;
				snprintf(out->block_dev, sizeof(out->block_dev), "/dev/%.250s", base);
			}
		} else {
			copy_str(out->block_dev, sizeof(out->block_dev), uuid_link);
		}

		if (out->block_dev[0]) {
			const char *part = strrchr(out->block_dev, '/');
			part = part ? part + 1 : out->block_dev;
			probe_sysfs(sys_block, part, out);
		}
	}

	/* Check /proc/mounts for a mounted block or dm-crypt mapper matching this UUID. */
	if (probe_proc_mounts(mounts, out) == 0) {
		attached = 1;
	}

	/* Fallback / enrichment via lsblk JSON (either test override or real `lsblk` binary). */
	if (env && env->lsblk_json_override) {
		if (parse_lsblk_json(env->lsblk_json_override, cfg->uuid, out)) attached = 1;
	} else if (!(env && env->skip_lsblk) && (!attached || !out->mount_point[0])) {
		char *lsblk_out = malloc(256 * 1024);
		if (lsblk_out) {
			char cmd[] = "lsblk";
			char f_j[] = "-J";
			char f_b[] = "-b";
			char f_o[] = "-o";
			char cols[] = "NAME,KNAME,UUID,MODEL,SIZE,FSTYPE,MOUNTPOINT,LABEL,TYPE";
			char *const argv_lsblk[] = {cmd, f_j, f_b, f_o, cols, NULL};
			if (exec_capture_stdout(argv_lsblk, lsblk_out, 256 * 1024) == 0) {
				if (parse_lsblk_json(lsblk_out, cfg->uuid, out)) attached = 1;
			}
			free(lsblk_out);
		}
	}

	struct stat mnt_st;
	if (out->mount_point[0] && stat(out->mount_point, &mnt_st) == 0 && S_ISDIR(mnt_st.st_mode)) {
		out->state = HW_COLD_STATE_CONNECTED;
		out->unlocked = 1;
		struct statvfs sv;
		if (statvfs(out->mount_point, &sv) == 0) {
			out->total_bytes = (uint64_t)sv.f_blocks * (uint64_t)sv.f_frsize;
			out->avail_bytes = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
			out->used_bytes = out->total_bytes >= out->avail_bytes ? out->total_bytes - out->avail_bytes : 0;
		}
	} else if (attached) {
		out->state = HW_COLD_STATE_LOCKED;
		if (!out->fstype[0]) copy_str(out->fstype, sizeof(out->fstype), "crypto_LUKS");
	} else {
		out->state = HW_COLD_STATE_DISCONNECTED;
	}
	return 0;
}

/* ---------- Ledger management, atomic JSON persistence, reconciliation ---------- */

void hw_cold_ledger_init(hw_cold_ledger *lg, const hw_cold_config *cfg) {
	if (!lg) return;
	memset(lg, 0, sizeof(*lg));
	lg->schema_version = HW_COLD_LEDGER_SCHEMA;
	copy_str(lg->last_state, sizeof(lg->last_state), "DISCONNECTED");
	if (cfg) {
		copy_str(lg->volume_uuid, sizeof(lg->volume_uuid), cfg->uuid);
		copy_str(lg->volume_slot, sizeof(lg->volume_slot), cfg->slot);
		copy_str(lg->volume_label, sizeof(lg->volume_label), cfg->label);
		copy_str(lg->volume_model, sizeof(lg->volume_model), cfg->model);
	}
}

void hw_cold_ledger_free(hw_cold_ledger *lg) {
	if (!lg) return;
	free(lg->entries);
	lg->entries = NULL;
	lg->count = 0;
	lg->cap = 0;
}

/* Dual-key open-addressing hash index (id -> idx, rel_path -> idx) for O(1) ledger ops. */
typedef struct {
	uint64_t hash;
	size_t idx_plus_1;
} cold_idx_slot;

typedef struct {
	cold_idx_slot *by_id;
	cold_idx_slot *by_path;
	size_t cap;
} cold_ledger_index;

static inline uint64_t cold_fnv1a(const char *s) {
	uint64_t h = 14695981039346656037ULL;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		h ^= (uint64_t)*p;
		h *= 1099511628211ULL;
	}
	return h ? h : 1ULL;
}

static void cold_index_free(cold_ledger_index *ix) {
	free(ix->by_id);
	free(ix->by_path);
	memset(ix, 0, sizeof(*ix));
}

static int cold_index_insert_raw(cold_idx_slot *table, size_t cap, uint64_t h, size_t entry_idx) {
	size_t mask = cap - 1;
	size_t pos = (size_t)h & mask;
	while (table[pos].idx_plus_1) {
		if (table[pos].idx_plus_1 == entry_idx + 1) return 0;
		pos = (pos + 1) & mask;
	}
	table[pos].hash = h;
	table[pos].idx_plus_1 = entry_idx + 1;
	return 0;
}

static int cold_index_rebuild(cold_ledger_index *ix, const hw_cold_ledger *lg, size_t min_cap) {
	size_t ncap = ix->cap ? ix->cap : 64;
	while (ncap < min_cap || ncap * 7 < (lg->count + 1) * 10) ncap *= 2;
	cold_idx_slot *ni = calloc(ncap, sizeof(*ni));
	cold_idx_slot *np = calloc(ncap, sizeof(*np));
	if (!ni || !np) {
		free(ni);
		free(np);
		return -1;
	}
	for (size_t i = 0; i < lg->count; i++) {
		if (lg->entries[i].id[0]) cold_index_insert_raw(ni, ncap, cold_fnv1a(lg->entries[i].id), i);
		if (lg->entries[i].rel_path[0]) cold_index_insert_raw(np, ncap, cold_fnv1a(lg->entries[i].rel_path), i);
	}
	free(ix->by_id);
	free(ix->by_path);
	ix->by_id = ni;
	ix->by_path = np;
	ix->cap = ncap;
	return 0;
}

static size_t cold_index_find(const cold_ledger_index *ix, const hw_cold_ledger *lg, const hw_cold_entry *entry) {
	if (ix->cap == 0) return SIZE_MAX;
	size_t mask = ix->cap - 1;
	if (entry->id[0]) {
		uint64_t h = cold_fnv1a(entry->id);
		size_t pos = (size_t)h & mask;
		while (ix->by_id[pos].idx_plus_1) {
			size_t ei = ix->by_id[pos].idx_plus_1 - 1;
			if (ix->by_id[pos].hash == h && strcmp(lg->entries[ei].id, entry->id) == 0) return ei;
			pos = (pos + 1) & mask;
		}
	}
	if (entry->rel_path[0]) {
		uint64_t h = cold_fnv1a(entry->rel_path);
		size_t pos = (size_t)h & mask;
		while (ix->by_path[pos].idx_plus_1) {
			size_t ei = ix->by_path[pos].idx_plus_1 - 1;
			if (ix->by_path[pos].hash == h && strcmp(lg->entries[ei].rel_path, entry->rel_path) == 0) return ei;
			pos = (pos + 1) & mask;
		}
	}
	return SIZE_MAX;
}

static int ledger_upsert_indexed(hw_cold_ledger *lg, cold_ledger_index *ix, const hw_cold_entry *entry) {
	if (ix->cap == 0) {
		if (cold_index_rebuild(ix, lg, 64) != 0) return hw_cold_ledger_upsert(lg, entry);
	}
	size_t hit = cold_index_find(ix, lg, entry);
	if (hit != SIZE_MAX) {
		lg->entries[hit] = *entry;
		if (entry->id[0]) cold_index_insert_raw(ix->by_id, ix->cap, cold_fnv1a(entry->id), hit);
		if (entry->rel_path[0]) cold_index_insert_raw(ix->by_path, ix->cap, cold_fnv1a(entry->rel_path), hit);
		return 0;
	}
	if (lg->count == lg->cap) {
		size_t ncap = lg->cap ? lg->cap * 2 : 32;
		hw_cold_entry *p = realloc(lg->entries, ncap * sizeof(*p));
		if (!p) return -1;
		lg->entries = p;
		lg->cap = ncap;
	}
	size_t nidx = lg->count;
	lg->entries[lg->count++] = *entry;
	if ((lg->count + 1) * 10 >= ix->cap * 7) {
		(void)cold_index_rebuild(ix, lg, ix->cap * 2);
	} else {
		if (entry->id[0]) cold_index_insert_raw(ix->by_id, ix->cap, cold_fnv1a(entry->id), nidx);
		if (entry->rel_path[0]) cold_index_insert_raw(ix->by_path, ix->cap, cold_fnv1a(entry->rel_path), nidx);
	}
	return 0;
}

int hw_cold_ledger_upsert(hw_cold_ledger *lg, const hw_cold_entry *entry) {
	if (!lg || !entry) return -1;
	for (size_t i = 0; i < lg->count; i++) {
		if ((entry->id[0] && strcmp(lg->entries[i].id, entry->id) == 0) ||
		    (entry->rel_path[0] && strcmp(lg->entries[i].rel_path, entry->rel_path) == 0)) {
			lg->entries[i] = *entry;
			return 0;
		}
	}
	if (lg->count == lg->cap) {
		size_t ncap = lg->cap ? lg->cap * 2 : 16;
		hw_cold_entry *p = realloc(lg->entries, ncap * sizeof(*p));
		if (!p) return -1;
		lg->entries = p;
		lg->cap = ncap;
	}
	lg->entries[lg->count++] = *entry;
	return 0;
}

static const char *parse_entry_obj(const char *p, hw_cold_entry *e) {
	memset(e, 0, sizeof(*e));
	p = json_skip_ws(p);
	if (*p != '{') return NULL;
	p++;
	while (*p) {
		p = json_skip_ws(p);
		if (*p == '}') return p + 1;
		if (*p == ',') {
			p++;
			continue;
		}
		char key[64];
		p = json_parse_str(p, key, sizeof(key));
		if (!p) return NULL;
		p = json_skip_ws(p);
		if (*p != ':') return NULL;
		p = json_skip_ws(p + 1);

		size_t klen = strlen(key);
		if (*p == '"') {
			char val[512];
			p = json_parse_str(p, val, sizeof(val));
			if (!p) return NULL;
			switch (klen) {
			case 2:
				if (memcmp(key, "id", 2) == 0) copy_str(e->id, sizeof(e->id), val);
				break;
			case 5:
				if (memcmp(key, "state", 5) == 0)
					copy_str(e->state, sizeof(e->state), val);
				else if (memcmp(key, "label", 5) == 0)
					copy_str(e->label, sizeof(e->label), val);
				break;
			case 6:
				if (memcmp(key, "sha256", 6) == 0)
					copy_str(e->sha256, sizeof(e->sha256), val);
				else if (memcmp(key, "source", 6) == 0)
					copy_str(e->source, sizeof(e->source), val);
				break;
			case 8:
				if (memcmp(key, "rel_path", 8) == 0) copy_str(e->rel_path, sizeof(e->rel_path), val);
				break;
			case 11:
				if (memcmp(key, "volume_uuid", 11) == 0)
					copy_str(e->volume_uuid, sizeof(e->volume_uuid), val);
				else if (memcmp(key, "volume_slot", 11) == 0)
					copy_str(e->volume_slot, sizeof(e->volume_slot), val);
				break;
			case 12:
				if (memcmp(key, "volume_label", 12) == 0) copy_str(e->volume_label, sizeof(e->volume_label), val);
				break;
			default:
				break;
			}
		} else if (klen == 10 && memcmp(key, "size_bytes", 10) == 0) {
			p = json_parse_u64(p, &e->size_bytes);
			if (!p) return NULL;
		} else if (klen == 10 && memcmp(key, "created_at", 10) == 0) {
			p = json_parse_i64(p, &e->created_at);
			if (!p) return NULL;
		} else if (klen == 11 && memcmp(key, "verified_at", 11) == 0) {
			p = json_parse_i64(p, &e->verified_at);
			if (!p) return NULL;
		} else {
			p = json_skip_value(p);
			if (!p) return NULL;
		}
	}
	return NULL;
}

int hw_cold_ledger_load(const char *path, hw_cold_ledger *out) {
	if (!path || !out) return -1;
	char *buf = NULL;
	if (read_entire_file(path, &buf, NULL) != 0) return -1;

	const char *p = json_skip_ws(buf);
	if (*p != '{') {
		free(buf);
		errno = EINVAL;
		return -1;
	}
	cold_ledger_index ix = {0};
	p++;
	while (*p) {
		p = json_skip_ws(p);
		if (*p == '}') break;
		if (*p == ',') {
			p++;
			continue;
		}
		char key[64];
		p = json_parse_str(p, key, sizeof(key));
		if (!p) break;
		p = json_skip_ws(p);
		if (*p != ':') break;
		p = json_skip_ws(p + 1);

		if (strcmp(key, "entries") == 0 && *p == '[') {
			p++;
			while (*p) {
				p = json_skip_ws(p);
				if (*p == ']') {
					p++;
					break;
				}
				if (*p == ',') {
					p++;
					continue;
				}
				hw_cold_entry e;
				p = parse_entry_obj(p, &e);
				if (!p) break;
				if (ledger_upsert_indexed(out, &ix, &e) != 0) {
					cold_index_free(&ix);
					free(buf);
					return -1;
				}
			}
		} else if (*p == '"') {
			char val[512];
			p = json_parse_str(p, val, sizeof(val));
			if (!p) break;
			if (strcmp(key, "volume_uuid") == 0)
				copy_str(out->volume_uuid, sizeof(out->volume_uuid), val);
			else if (strcmp(key, "volume_slot") == 0)
				copy_str(out->volume_slot, sizeof(out->volume_slot), val);
			else if (strcmp(key, "volume_label") == 0)
				copy_str(out->volume_label, sizeof(out->volume_label), val);
			else if (strcmp(key, "volume_model") == 0)
				copy_str(out->volume_model, sizeof(out->volume_model), val);
			else if (strcmp(key, "last_state") == 0)
				copy_str(out->last_state, sizeof(out->last_state), val);
			else if (strcmp(key, "last_mount") == 0)
				copy_str(out->last_mount, sizeof(out->last_mount), val);
		} else if (strcmp(key, "schema_version") == 0) {
			int64_t v = 1;
			p = json_parse_i64(p, &v);
			if (!p) break;
			out->schema_version = (int)v;
		} else if (strcmp(key, "last_seen_at") == 0) {
			p = json_parse_i64(p, &out->last_seen_at);
			if (!p) break;
		} else if (strcmp(key, "last_pull_at") == 0) {
			p = json_parse_i64(p, &out->last_pull_at);
			if (!p) break;
		} else {
			p = json_skip_value(p);
			if (!p) break;
		}
	}
	cold_index_free(&ix);
	free(buf);
	return 0;
}

int hw_cold_ledger_save(const char *path, const hw_cold_ledger *lg) {
	if (!path || !lg) return -1;
	str_buf sb = {0};
	(void)sb_reserve(&sb, 512 + lg->count * 512);

	sb_puts(&sb, "{\n  \"schema_version\": ");
	sb_append_i64(&sb, lg->schema_version ? lg->schema_version : 1);
	sb_puts(&sb, ",\n  \"volume_uuid\": ");
	sb_json_str(&sb, lg->volume_uuid);
	sb_puts(&sb, ",\n  \"volume_slot\": ");
	sb_json_str(&sb, lg->volume_slot);
	sb_puts(&sb, ",\n  \"volume_label\": ");
	sb_json_str(&sb, lg->volume_label);
	sb_puts(&sb, ",\n  \"volume_model\": ");
	sb_json_str(&sb, lg->volume_model);
	sb_puts(&sb, ",\n  \"last_state\": ");
	sb_json_str(&sb, lg->last_state);
	sb_puts(&sb, ",\n  \"last_mount\": ");
	sb_json_str(&sb, lg->last_mount);
	sb_puts(&sb, ",\n  \"last_seen_at\": ");
	sb_append_i64(&sb, lg->last_seen_at);
	sb_puts(&sb, ",\n  \"last_pull_at\": ");
	sb_append_i64(&sb, lg->last_pull_at);
	sb_puts(&sb, ",\n  \"entries\": [");

	for (size_t i = 0; i < lg->count; i++) {
		const hw_cold_entry *e = &lg->entries[i];
		sb_puts(&sb, i == 0 ? "\n    {\n      \"id\": " : ",\n    {\n      \"id\": ");
		sb_json_str(&sb, e->id);
		sb_puts(&sb, ",\n      \"rel_path\": ");
		sb_json_str(&sb, e->rel_path);
		sb_puts(&sb, ",\n      \"sha256\": ");
		sb_json_str(&sb, e->sha256);
		sb_puts(&sb, ",\n      \"state\": ");
		sb_json_str(&sb, e->state);
		sb_puts(&sb, ",\n      \"label\": ");
		sb_json_str(&sb, e->label);
		sb_puts(&sb, ",\n      \"source\": ");
		sb_json_str(&sb, e->source);
		sb_puts(&sb, ",\n      \"volume_uuid\": ");
		sb_json_str(&sb, e->volume_uuid);
		sb_puts(&sb, ",\n      \"volume_slot\": ");
		sb_json_str(&sb, e->volume_slot);
		sb_puts(&sb, ",\n      \"volume_label\": ");
		sb_json_str(&sb, e->volume_label);
		sb_puts(&sb, ",\n      \"size_bytes\": ");
		sb_append_u64(&sb, e->size_bytes);
		sb_puts(&sb, ",\n      \"created_at\": ");
		sb_append_i64(&sb, e->created_at);
		sb_puts(&sb, ",\n      \"verified_at\": ");
		sb_append_i64(&sb, e->verified_at);
		sb_puts(&sb, "\n    }");
	}
	sb_puts(&sb, lg->count > 0 ? "\n  ]\n}\n" : "]\n}\n");

	if (sb.err) {
		sb_free(&sb);
		errno = ENOMEM;
		return -1;
	}
	int rc = atomic_write_file(path, sb.data, sb.len);
	sb_free(&sb);
	return rc;
}

static int entry_newer(const hw_cold_entry *a, const hw_cold_entry *b) {
	int64_t ta = a->verified_at > a->created_at ? a->verified_at : a->created_at;
	int64_t tb = b->verified_at > b->created_at ? b->verified_at : b->created_at;
	if (ta != tb) return ta > tb;
	return strcmp(a->state, "COLD") == 0 && strcmp(b->state, "COLD") != 0;
}

int hw_cold_ledger_reconcile(hw_cold_ledger *local_lg, hw_cold_ledger *drive_lg) {
	if (!local_lg || !drive_lg) return -1;

	cold_ledger_index local_ix = {0};
	cold_ledger_index drive_ix = {0};
	if (cold_index_rebuild(&local_ix, local_lg, 64) != 0 || cold_index_rebuild(&drive_ix, drive_lg, 64) != 0) {
		cold_index_free(&local_ix);
		cold_index_free(&drive_ix);
		return -1;
	}

	/* Pull newer/missing entries from drive -> local in O(N). */
	for (size_t i = 0; i < drive_lg->count; i++) {
		const hw_cold_entry *de = &drive_lg->entries[i];
		size_t hit = cold_index_find(&local_ix, local_lg, de);
		if (hit != SIZE_MAX) {
			if (entry_newer(de, &local_lg->entries[hit])) local_lg->entries[hit] = *de;
		} else {
			if (ledger_upsert_indexed(local_lg, &local_ix, de) != 0) {
				cold_index_free(&local_ix);
				cold_index_free(&drive_ix);
				return -1;
			}
		}
	}

	if (drive_lg->last_pull_at > local_lg->last_pull_at) local_lg->last_pull_at = drive_lg->last_pull_at;
	if (drive_lg->last_seen_at > local_lg->last_seen_at) local_lg->last_seen_at = drive_lg->last_seen_at;

	/* Mirror merged local -> drive in O(N) so both ledgers are identical. */
	for (size_t i = 0; i < local_lg->count; i++) {
		if (ledger_upsert_indexed(drive_lg, &drive_ix, &local_lg->entries[i]) != 0) {
			cold_index_free(&local_ix);
			cold_index_free(&drive_ix);
			return -1;
		}
	}
	cold_index_free(&local_ix);
	cold_index_free(&drive_ix);
	copy_str(drive_lg->volume_uuid, sizeof(drive_lg->volume_uuid), local_lg->volume_uuid);
	copy_str(drive_lg->volume_slot, sizeof(drive_lg->volume_slot), local_lg->volume_slot);
	copy_str(drive_lg->volume_label, sizeof(drive_lg->volume_label), local_lg->volume_label);
	copy_str(drive_lg->volume_model, sizeof(drive_lg->volume_model), local_lg->volume_model);
	copy_str(drive_lg->last_state, sizeof(drive_lg->last_state), local_lg->last_state);
	copy_str(drive_lg->last_mount, sizeof(drive_lg->last_mount), local_lg->last_mount);
	drive_lg->last_seen_at = local_lg->last_seen_at;
	drive_lg->last_pull_at = local_lg->last_pull_at;
	return 0;
}

static void local_ledger_path(const hw_cold_config *cfg, char *out, size_t cap) {
	snprintf(out, cap, "%s/cold-ledger.json", cfg->state_dir);
}

static void drive_ledger_path(const hw_cold_volume *vol, char *out, size_t cap) {
	snprintf(out, cap, "%s/.holywisp-cold/ledger.json", vol->mount_point);
}

static void sync_volume_into_ledger(hw_cold_ledger *lg, const hw_cold_volume *vol) {
	if (vol->uuid[0]) copy_str(lg->volume_uuid, sizeof(lg->volume_uuid), vol->uuid);
	if (vol->slot[0]) copy_str(lg->volume_slot, sizeof(lg->volume_slot), vol->slot);
	if (vol->label[0]) copy_str(lg->volume_label, sizeof(lg->volume_label), vol->label);
	if (vol->model[0]) copy_str(lg->volume_model, sizeof(lg->volume_model), vol->model);
	copy_str(lg->last_state, sizeof(lg->last_state), hw_cold_state_str(vol->state));
	if (vol->state == HW_COLD_STATE_CONNECTED) {
		copy_str(lg->last_mount, sizeof(lg->last_mount), vol->mount_point);
		lg->last_seen_at = (int64_t)time(NULL);
	} else if (vol->state == HW_COLD_STATE_LOCKED) {
		lg->last_seen_at = (int64_t)time(NULL);
	}
}

static int load_and_sync_ledgers(const hw_cold_config *cfg, const hw_cold_volume *vol, hw_cold_ledger *lg) {
	hw_cold_ledger_init(lg, cfg);
	char lpath[PATH_MAX];
	local_ledger_path(cfg, lpath, sizeof(lpath));
	(void)hw_cold_ledger_load(lpath, lg);

	if (vol->state == HW_COLD_STATE_CONNECTED && vol->mount_point[0]) {
		hw_cold_ledger drive_lg;
		hw_cold_ledger_init(&drive_lg, cfg);
		char dpath[PATH_MAX];
		drive_ledger_path(vol, dpath, sizeof(dpath));
		if (hw_cold_ledger_load(dpath, &drive_lg) == 0) {
			(void)hw_cold_ledger_reconcile(lg, &drive_lg);
		}
		hw_cold_ledger_free(&drive_lg);
	}
	sync_volume_into_ledger(lg, vol);
	return 0;
}

static int save_both_ledgers(const hw_cold_config *cfg, const hw_cold_volume *vol, const hw_cold_ledger *lg) {
	char lpath[PATH_MAX];
	local_ledger_path(cfg, lpath, sizeof(lpath));
	if (hw_cold_ledger_save(lpath, lg) != 0) return -1;

	if (vol->state == HW_COLD_STATE_CONNECTED && vol->mount_point[0]) {
		char dpath[PATH_MAX];
		drive_ledger_path(vol, dpath, sizeof(dpath));
		if (hw_cold_ledger_save(dpath, lg) != 0) return -1;
	}
	return 0;
}

/* ---------- Mark-cold & Verify ---------- */

int hw_cold_mark_file(hw_cold_ledger *lg, const hw_cold_volume *vol, const char *path, const char *label,
                      const char *source, hw_cold_entry *out_entry) {
	if (!lg || !vol || !path) return -1;
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
		errno = EINVAL;
		return -1;
	}

	char sha[65];
	uint64_t fsize = 0;
	if (hw_cold_sha256_file(path, sha, &fsize) != 0) return -1;

	char real_file[PATH_MAX];
	const char *eff_path = realpath(path, real_file) ? real_file : path;

	char rel[512];
	if (vol->mount_point[0]) {
		char real_mnt[PATH_MAX];
		const char *eff_mnt = realpath(vol->mount_point, real_mnt) ? real_mnt : vol->mount_point;
		size_t mlen = strlen(eff_mnt);
		while (mlen > 1 && eff_mnt[mlen - 1] == '/') mlen--;
		if (strncmp(eff_path, eff_mnt, mlen) == 0 && (eff_path[mlen] == '/' || eff_path[mlen] == '\0')) {
			const char *sub = eff_path + mlen;
			while (*sub == '/') sub++;
			copy_str(rel, sizeof(rel), sub);
		} else {
			copy_str(rel, sizeof(rel), eff_path);
		}
	} else {
		copy_str(rel, sizeof(rel), eff_path);
	}

	hw_cold_entry e;
	memset(&e, 0, sizeof(e));
	const char *base = strrchr(rel, '/');
	base = base ? base + 1 : rel;
	snprintf(e.id, sizeof(e.id), "%.48s@%.12s", base, sha);
	copy_str(e.rel_path, sizeof(e.rel_path), rel);
	copy_str(e.sha256, sizeof(e.sha256), sha);
	copy_str(e.state, sizeof(e.state), "COLD");
	copy_str(e.label, sizeof(e.label), (label && label[0]) ? label : "-");
	copy_str(e.source, sizeof(e.source), (source && source[0]) ? source : "local");
	copy_str(e.volume_uuid, sizeof(e.volume_uuid), vol->uuid);
	copy_str(e.volume_slot, sizeof(e.volume_slot), vol->slot);
	copy_str(e.volume_label, sizeof(e.volume_label), vol->label);
	e.size_bytes = fsize;
	int64_t now = (int64_t)time(NULL);
	e.created_at = now;
	e.verified_at = now;

	if (hw_cold_ledger_upsert(lg, &e) != 0) return -1;
	if (out_entry) *out_entry = e;
	return 0;
}

static int mark_file_ctx(hw_cold_ledger *lg, cold_ledger_index *ix, const hw_cold_volume *vol, const char *path,
                         const char *eff_mnt, size_t mlen, uint8_t *io, size_t io_cap, const char *label,
                         const char *source, int64_t now, hw_cold_entry *out_entry) {
	char sha[65];
	uint64_t fsize = 0;
	if (sha256_file_buf(path, io, io_cap, sha, &fsize) != 0) return -1;

	char real_file[PATH_MAX];
	const char *eff_path = realpath(path, real_file) ? real_file : path;

	char rel[512];
	if (eff_mnt && mlen > 0 && strncmp(eff_path, eff_mnt, mlen) == 0 &&
	    (eff_path[mlen] == '/' || eff_path[mlen] == '\0')) {
		const char *sub = eff_path + mlen;
		while (*sub == '/') sub++;
		copy_str(rel, sizeof(rel), sub);
	} else {
		copy_str(rel, sizeof(rel), eff_path);
	}

	hw_cold_entry e;
	memset(&e, 0, sizeof(e));
	const char *base = strrchr(rel, '/');
	base = base ? base + 1 : rel;
	snprintf(e.id, sizeof(e.id), "%.48s@%.12s", base, sha);
	copy_str(e.rel_path, sizeof(e.rel_path), rel);
	copy_str(e.sha256, sizeof(e.sha256), sha);
	copy_str(e.state, sizeof(e.state), "COLD");
	copy_str(e.label, sizeof(e.label), (label && label[0]) ? label : "-");
	copy_str(e.source, sizeof(e.source), (source && source[0]) ? source : "local");
	copy_str(e.volume_uuid, sizeof(e.volume_uuid), vol->uuid);
	copy_str(e.volume_slot, sizeof(e.volume_slot), vol->slot);
	copy_str(e.volume_label, sizeof(e.volume_label), vol->label);
	e.size_bytes = fsize;
	e.created_at = now;
	e.verified_at = now;

	if (ix) {
		if (ledger_upsert_indexed(lg, ix, &e) != 0) return -1;
	} else {
		if (hw_cold_ledger_upsert(lg, &e) != 0) return -1;
	}
	if (out_entry) *out_entry = e;
	return 0;
}

static int walk_and_mark_dir_rec(hw_cold_ledger *lg, cold_ledger_index *ix, const hw_cold_volume *vol,
                                 const char *dir_path, const char *eff_mnt, size_t mlen, uint8_t *io, size_t io_cap,
                                 const char *label, const char *source, int64_t now, size_t *out_count,
                                 uint64_t *out_bytes) {
	DIR *dir = opendir(dir_path);
	if (!dir) return -1;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
		if (strcmp(de->d_name, ".holywisp-cold") == 0) continue;
		char child[PATH_MAX];
		int n = snprintf(child, sizeof(child), "%s/%s", dir_path, de->d_name);
		if (n < 0 || (size_t)n >= sizeof(child)) continue;

		unsigned char dt = de->d_type;
		int is_dir = (dt == DT_DIR);
		int is_reg = (dt == DT_REG);
		if (!is_dir && !is_reg && dt == DT_UNKNOWN) {
			struct stat st;
			if (lstat(child, &st) != 0) continue;
			is_dir = S_ISDIR(st.st_mode);
			is_reg = S_ISREG(st.st_mode);
		}
		if (is_dir) {
			(void)walk_and_mark_dir_rec(lg, ix, vol, child, eff_mnt, mlen, io, io_cap, label, source, now, out_count,
			                            out_bytes);
		} else if (is_reg) {
			hw_cold_entry e;
			if (mark_file_ctx(lg, ix, vol, child, eff_mnt, mlen, io, io_cap, label, source, now, &e) == 0) {
				if (out_count) (*out_count)++;
				if (out_bytes) (*out_bytes) += e.size_bytes;
			}
		}
	}
	closedir(dir);
	return 0;
}

static int walk_and_mark_dir(hw_cold_ledger *lg, const hw_cold_volume *vol, const char *dir_path, const char *label,
                             const char *source, size_t *out_count, uint64_t *out_bytes) {
	uint8_t *io = malloc(COLD_IO_BUF_SIZE);
	if (!io) return -1;
	cold_ledger_index ix = {0};
	(void)cold_index_rebuild(&ix, lg, 64);

	char real_mnt[PATH_MAX];
	const char *eff_mnt = NULL;
	size_t mlen = 0;
	if (vol->mount_point[0]) {
		eff_mnt = realpath(vol->mount_point, real_mnt) ? real_mnt : vol->mount_point;
		mlen = strlen(eff_mnt);
		while (mlen > 1 && eff_mnt[mlen - 1] == '/') mlen--;
	}
	int64_t now = (int64_t)time(NULL);
	int rc = walk_and_mark_dir_rec(lg, &ix, vol, dir_path, eff_mnt, mlen, io, COLD_IO_BUF_SIZE, label, source, now,
	                               out_count, out_bytes);
	cold_index_free(&ix);
	free(io);
	return rc;
}

int hw_cold_verify_entries(hw_cold_ledger *lg, const hw_cold_volume *vol, int color, FILE *out, size_t *out_ok,
                           size_t *out_fail, size_t *out_missing) {
	if (!lg || !vol) return -1;
	size_t n_ok = 0, n_fail = 0, n_miss = 0;
	int64_t now = (int64_t)time(NULL);

	uint8_t *io = malloc(COLD_IO_BUF_SIZE);
	if (!io) return -1;

	for (size_t i = 0; i < lg->count; i++) {
		hw_cold_entry *e = &lg->entries[i];
		char full[PATH_MAX];
		if (e->rel_path[0] == '/') {
			copy_str(full, sizeof(full), e->rel_path);
		} else if (vol->mount_point[0]) {
			snprintf(full, sizeof(full), "%s/%s", vol->mount_point, e->rel_path);
		} else {
			copy_str(full, sizeof(full), e->rel_path);
		}

		/* Open + read directly without redundant stat() syscall. */
		char actual[65];
		uint64_t asize = 0;
		if (sha256_file_buf(full, io, COLD_IO_BUF_SIZE, actual, &asize) != 0) {
			if (errno == ENOENT || errno == ENOTDIR) {
				n_miss++;
				if (out) {
					fprintf(out, "  %sMISSING %s  %s\n", c_yellow(color), c_reset(color), e->rel_path);
				}
			} else {
				n_fail++;
				if (out) {
					fprintf(out, "  %sIO-ERR  %s  %s (%s)\n", c_red(color), c_reset(color), e->rel_path,
					        strerror(errno));
				}
			}
			continue;
		}

		if (strcmp(actual, e->sha256) == 0 && asize == e->size_bytes) {
			n_ok++;
			e->verified_at = now;
			copy_str(e->state, sizeof(e->state), "COLD");
			if (out) {
				char sz[32];
				fmt_bytes(asize, sz, sizeof(sz));
				fprintf(out, "  %sOK      %s  %.12s  %-10s  %s\n", c_green(color), c_reset(color), actual, sz,
				        e->rel_path);
			}
		} else {
			n_fail++;
			copy_str(e->state, sizeof(e->state), "CORRUPT");
			if (out) {
				fprintf(out, "  %sMISMATCH%s  %s (want %.12s, got %.12s)\n", c_red(color), c_reset(color), e->rel_path,
				        e->sha256, actual);
			}
		}
	}

	free(io);
	if (out_ok) *out_ok = n_ok;
	if (out_fail) *out_fail = n_fail;
	if (out_missing) *out_missing = n_miss;
	return (n_fail == 0 && n_miss == 0) ? 0 : -1;
}

/* ---------- Dashboard & Table Rendering ---------- */

static void print_udisks_unlock_hint(const hw_cold_volume *vol, int color, FILE *out) {
	fprintf(out, "  %sNext step (non-root, zero sudo):%s\n", c_bold(color), c_reset(color));
	if (!vol->unlocked) {
		fprintf(out, "    %sudisksctl unlock -b /dev/disk/by-uuid/%s%s\n", c_cyan(color), vol->uuid, c_reset(color));
		fprintf(out, "    %sudisksctl mount  -b /dev/mapper/luks-%s%s\n", c_cyan(color), vol->uuid, c_reset(color));
	} else {
		const char *mdev = vol->mapper_dev[0] ? vol->mapper_dev : "/dev/mapper/luks-cold";
		fprintf(out, "    %sudisksctl mount -b %s%s\n", c_cyan(color), mdev, c_reset(color));
	}
}

int hw_cold_render_status(const hw_cold_volume *vol, const hw_cold_ledger *lg, int color, FILE *out) {
	if (!vol || !lg || !out) return -1;
	int64_t now = (int64_t)time(NULL);

	size_t cold_count = 0;
	uint64_t cold_bytes = 0;
	for (size_t i = 0; i < lg->count; i++) {
		if (strcmp(lg->entries[i].state, "COLD") == 0) {
			cold_count++;
			cold_bytes += lg->entries[i].size_bytes;
		}
	}

	const char *pill_style = c_pill_disconnected(color);
	const char *pill_text = " DISCONNECTED ";
	if (vol->state == HW_COLD_STATE_CONNECTED) {
		pill_style = c_pill_connected(color);
		pill_text = " CONNECTED ";
	} else if (vol->state == HW_COLD_STATE_LOCKED) {
		pill_style = c_pill_locked(color);
		pill_text = " CONNECTED (LOCKED) ";
	}

	fprintf(out, "\n%sholywisp cold%s  %s%s%s\n", c_bold(color), c_reset(color), pill_style, pill_text, c_reset(color));
	fprintf(out, "%s────────────────────────────────────────────────────────────────────────%s\n", c_dim(color),
	        c_reset(color));

	fprintf(out, "  %-13s %s%s%s\n", "Volume UUID", c_cyan(color), vol->uuid, c_reset(color));
	fprintf(out, "  %-13s %s %s(%s)%s\n", "Model / Slot", vol->model[0] ? vol->model : HW_COLD_DEFAULT_MODEL,
	        c_dim(color), vol->slot[0] ? vol->slot : HW_COLD_DEFAULT_SLOT, c_reset(color));
	if (vol->block_dev[0]) {
		fprintf(out, "  %-13s %s%s%s\n", "Block Dev", vol->block_dev, vol->mapper_dev[0] ? " -> " : "",
		        vol->mapper_dev[0] ? vol->mapper_dev : "");
	}
	if (vol->state == HW_COLD_STATE_CONNECTED) {
		fprintf(out, "  %-13s %s%s%s %s(%s)%s\n", "Mount Point", c_green(color), vol->mount_point, c_reset(color),
		        c_dim(color), vol->fstype[0] ? vol->fstype : "fs", c_reset(color));
	} else {
		fprintf(out, "  %-13s %s%s%s\n", "Mount Point", c_dim(color),
		        lg->last_mount[0] ? lg->last_mount : "(not mounted)", c_reset(color));
	}

	if (vol->state == HW_COLD_STATE_CONNECTED && vol->total_bytes > 0) {
		char bar[160], used_s[32], tot_s[32], avail_s[32];
		fmt_capacity_bar(vol->used_bytes, vol->total_bytes, 24, color, bar, sizeof(bar));
		fmt_bytes(vol->used_bytes, used_s, sizeof(used_s));
		fmt_bytes(vol->total_bytes, tot_s, sizeof(tot_s));
		fmt_bytes(vol->avail_bytes, avail_s, sizeof(avail_s));
		fprintf(out, "  %-13s %s  %s / %s (%s free)\n", "Capacity", bar, used_s, tot_s, avail_s);
	} else if (vol->total_bytes > 0) {
		char tot_s[32];
		fmt_bytes(vol->total_bytes, tot_s, sizeof(tot_s));
		fprintf(out, "  %-13s %s %s(unlock & mount to inspect free space)%s\n", "Capacity", tot_s, c_dim(color),
		        c_reset(color));
	}

	char cold_sz[32], age_s[64], iso_s[64];
	fmt_bytes(cold_bytes, cold_sz, sizeof(cold_sz));
	fmt_age(lg->last_pull_at, now, age_s, sizeof(age_s));
	fmt_iso_utc(lg->last_pull_at, iso_s, sizeof(iso_s));

	fprintf(out, "  %-13s %s%zu%s snapshots/packs (%s%s%s total)  %s COLD %s\n", "COLD Archive", c_bold(color),
	        cold_count, c_reset(color), c_bold(color), cold_sz, c_reset(color), c_pill_cold(color), c_reset(color));
	fprintf(out, "  %-13s %s %s(%s)%s\n", "Last Pull", age_s, c_dim(color), iso_s, c_reset(color));

	fprintf(out, "%s────────────────────────────────────────────────────────────────────────%s\n", c_dim(color),
	        c_reset(color));

	if (vol->state == HW_COLD_STATE_LOCKED) {
		print_udisks_unlock_hint(vol, color, out);
	} else if (vol->state == HW_COLD_STATE_DISCONNECTED) {
		fprintf(out, "  %sNext step:%s\n", c_bold(color), c_reset(color));
		fprintf(out, "    Plug in USB LUKS drive (%s), then run %sholywisp cold status%s.\n", vol->uuid, c_cyan(color),
		        c_reset(color));
		fprintf(out, "    Offline ledger is available via %sholywisp cold list%s.\n", c_cyan(color), c_reset(color));
	} else {
		fprintf(out, "  %sNext step:%s\n", c_bold(color), c_reset(color));
		fprintf(out, "    %sholywisp cold pull --source gdrive --remote gdrive:divide-backups%s\n", c_cyan(color),
		        c_reset(color));
		fprintf(out, "    %sholywisp cold verify%s   %s|%s   %sholywisp cold eject%s\n", c_cyan(color), c_reset(color),
		        c_dim(color), c_reset(color), c_cyan(color), c_reset(color));
	}
	fprintf(out, "\n");
	return 0;
}

int hw_cold_render_list(const hw_cold_volume *vol, const hw_cold_ledger *lg, int color, FILE *out) {
	if (!vol || !lg || !out) return -1;
	int64_t now = (int64_t)time(NULL);

	const char *pill_style = vol->state == HW_COLD_STATE_CONNECTED ? c_pill_connected(color)
	                         : vol->state == HW_COLD_STATE_LOCKED  ? c_pill_locked(color)
	                                                               : c_pill_disconnected(color);
	fprintf(out, "\n%sholywisp cold list%s  %s %s %s  %s(UUID %s)%s\n", c_bold(color), c_reset(color), pill_style,
	        hw_cold_state_str(vol->state), c_reset(color), c_dim(color), vol->uuid, c_reset(color));
	fprintf(out, "%s────────────────────────────────────────────────────────────────────────────────────────%s\n",
	        c_dim(color), c_reset(color));

	if (lg->count == 0) {
		fprintf(out, "  %sNo COLD snapshots recorded yet.%s Run `holywisp cold pull` or `holywisp cold mark-cold`.\n\n",
		        c_dim(color), c_reset(color));
		return 0;
	}

	fprintf(out, "  %s%-8s %-11s %-13s %-18s %-12s %-11s %s%s\n", c_bold(color), "STATE", "SIZE", "SHA-256", "SOURCE",
	        "LABEL", "AGE", "PATH", c_reset(color));

	uint64_t total_bytes = 0;
	size_t cold_cnt = 0;
	for (size_t i = 0; i < lg->count; i++) {
		const hw_cold_entry *e = &lg->entries[i];
		char sz[32], age[32], sha_short[16];
		fmt_bytes(e->size_bytes, sz, sizeof(sz));
		fmt_age(e->created_at, now, age, sizeof(age));
		snprintf(sha_short, sizeof(sha_short), "%.12s", e->sha256);

		const char *st_col = strcmp(e->state, "COLD") == 0      ? c_cyan(color)
		                     : strcmp(e->state, "CORRUPT") == 0 ? c_red(color)
		                                                        : c_yellow(color);
		if (strcmp(e->state, "COLD") == 0) cold_cnt++;
		total_bytes += e->size_bytes;

		fprintf(out, "  %s%-8s%s %-11s %s%-13s%s %-18.18s %-12.12s %-11.11s %s\n", st_col, e->state, c_reset(color), sz,
		        c_dim(color), sha_short, c_reset(color), e->source[0] ? e->source : "-", e->label[0] ? e->label : "-",
		        age, e->rel_path);
	}

	char tot_s[32];
	fmt_bytes(total_bytes, tot_s, sizeof(tot_s));
	fprintf(out, "%s────────────────────────────────────────────────────────────────────────────────────────%s\n",
	        c_dim(color), c_reset(color));
	fprintf(out, "  %sTotal:%s %zu entries (%zu COLD), %s\n\n", c_bold(color), c_reset(color), lg->count, cold_cnt,
	        tot_s);
	return 0;
}

/* ---------- External transfer runner (rclone / rsync / scp) ---------- */

static int exec_inherit(char *const argv[]) {
	pid_t pid = fork();
	if (pid < 0) return -1;
	if (pid == 0) {
		execvp(argv[0], argv);
		fprintf(stderr, "holywisp cold: failed to exec %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
	if (WIFEXITED(st)) return WEXITSTATUS(st);
	return 1;
}

static void slugify_source(const char *src, const char *remote, char *out, size_t cap) {
	const char *base = (remote && remote[0]) ? remote : (src && src[0] ? src : "backup");
	size_t pos = 0;
	for (size_t i = 0; base[i] && pos + 1 < cap; i++) {
		unsigned char c = (unsigned char)base[i];
		if (isalnum(c) || c == '-' || c == '_' || c == '.')
			out[pos++] = (char)c;
		else if (pos > 0 && out[pos - 1] != '-')
			out[pos++] = '-';
	}
	while (pos > 0 && out[pos - 1] == '-') pos--;
	out[pos] = '\0';
	if (pos == 0) copy_str(out, cap, "backup");
}

static int cmd_pull(const hw_cold_config *cfg, const hw_cold_volume *vol, hw_cold_ledger *lg, int color, int argc,
                    char **argv) {
	const char *source = cfg->default_source[0] ? cfg->default_source : "gdrive";
	const char *remote = NULL;
	const char *dest = NULL;
	const char *label = NULL;
	int dry_run = 0;
	int use_sync = 0;

	for (int i = 0; i < argc; i++) {
		if (strcmp(argv[i], "--source") == 0 && i + 1 < argc) {
			source = argv[++i];
		} else if (strcmp(argv[i], "--remote") == 0 && i + 1 < argc) {
			remote = argv[++i];
		} else if (strcmp(argv[i], "--dest") == 0 && i + 1 < argc) {
			dest = argv[++i];
		} else if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) {
			label = argv[++i];
		} else if (strcmp(argv[i], "--dry-run") == 0) {
			dry_run = 1;
		} else if (strcmp(argv[i], "--sync") == 0) {
			use_sync = 1;
		}
	}

	if (strcmp(source, "gdrive") != 0 && strcmp(source, "divide") != 0 && strcmp(source, "wisp.baby") != 0) {
		fprintf(stderr, "holywisp cold pull: unsupported --source '%s' (expected divide, wisp.baby, or gdrive)\n",
		        source);
		return 1;
	}

	if (!remote || !remote[0]) {
		if (strcmp(source, "gdrive") == 0) {
			remote = cfg->default_remote[0] ? cfg->default_remote : "gdrive:divide-backups";
		} else if (strcmp(source, "divide") == 0) {
			remote = "/var/backups/divide/";
		} else {
			remote = "/var/backups/wisp.baby/";
		}
	}

	char dest_buf[PATH_MAX];
	if (dest && dest[0]) {
		copy_str(dest_buf, sizeof(dest_buf), dest);
	} else if (vol->state == HW_COLD_STATE_CONNECTED && vol->mount_point[0]) {
		char slug[128];
		slugify_source(source, remote, slug, sizeof(slug));
		snprintf(dest_buf, sizeof(dest_buf), "%s/cold-backups/%s", vol->mount_point, slug);
	} else {
		fprintf(stderr, "%sholywisp cold pull:%s cold volume is %s.\n", c_red(color), c_reset(color),
		        hw_cold_state_str(vol->state));
		if (vol->state == HW_COLD_STATE_LOCKED) {
			print_udisks_unlock_hint(vol, color, stderr);
		} else {
			fprintf(stderr, "  Plug in USB LUKS drive (%s) or pass --dest <dir>.\n", vol->uuid);
		}
		return 1;
	}

	if (!dry_run && mkdir_p(dest_buf, 0755) != 0) {
		fprintf(stderr, "holywisp cold pull: cannot create %s: %s\n", dest_buf, strerror(errno));
		return 1;
	}

	char source_desc[512];
	if (strcmp(source, "gdrive") == 0) {
		copy_str(source_desc, sizeof(source_desc), remote);
	} else {
		snprintf(source_desc, sizeof(source_desc), "%s:%s", source, remote);
	}

	printf("%sholywisp cold pull%s  %s -> %s%s\n", c_bold(color), c_reset(color), source_desc, dest_buf,
	       dry_run ? " (dry-run)" : "");

	int rc = 0;
	if (strcmp(source, "gdrive") == 0) {
		char cmd[] = "rclone";
		char verb_copy[] = "copy";
		char verb_sync[] = "sync";
		char f_prog[] = "--progress";
		char f_dry[] = "--dry-run";
		char remote_m[256];
		copy_str(remote_m, sizeof(remote_m), remote);

		char *argv_rc[8];
		int idx = 0;
		argv_rc[idx++] = cmd;
		argv_rc[idx++] = use_sync ? verb_sync : verb_copy;
		argv_rc[idx++] = f_prog;
		if (dry_run) argv_rc[idx++] = f_dry;
		argv_rc[idx++] = remote_m;
		argv_rc[idx++] = dest_buf;
		argv_rc[idx] = NULL;

		printf("  %s$ %s %s %s %s %s%s\n", c_dim(color), cmd, use_sync ? "sync" : "copy",
		       dry_run ? "--dry-run" : "--progress", remote_m, dest_buf, c_reset(color));
		if (dry_run) return 0;
		rc = exec_inherit(argv_rc);
	} else {
		char cmd[] = "rsync";
		char f_avz[] = "-avz";
		char f_part[] = "--partial";
		char f_e[] = "-e";
		char ssh_cmd[] = "ssh -o BatchMode=yes -o ConnectTimeout=15";
		char f_dry[] = "--dry-run";
		char src_spec[384];
		snprintf(src_spec, sizeof(src_spec), "%s:%s", source, remote);

		char *argv_rs[10];
		int idx = 0;
		argv_rs[idx++] = cmd;
		argv_rs[idx++] = f_avz;
		argv_rs[idx++] = f_part;
		argv_rs[idx++] = f_e;
		argv_rs[idx++] = ssh_cmd;
		if (dry_run) argv_rs[idx++] = f_dry;
		argv_rs[idx++] = src_spec;
		argv_rs[idx++] = dest_buf;
		argv_rs[idx] = NULL;

		printf("  %s$ rsync -avz --partial -e \"%s\" %s%s %s%s\n", c_dim(color), ssh_cmd, dry_run ? "--dry-run " : "",
		       src_spec, dest_buf, c_reset(color));
		if (dry_run) return 0;
		rc = exec_inherit(argv_rs);
	}

	if (rc != 0) {
		fprintf(stderr, "%sholywisp cold pull:%s transfer failed with exit code %d\n", c_red(color), c_reset(color),
		        rc);
		return rc;
	}

	/* Hash every file on the destination mount and mark COLD in both ledgers. */
	size_t marked = 0;
	uint64_t bytes = 0;
	(void)walk_and_mark_dir(lg, vol, dest_buf, label ? label : source, source_desc, &marked, &bytes);
	lg->last_pull_at = (int64_t)time(NULL);
	if (save_both_ledgers(cfg, vol, lg) != 0) {
		fprintf(stderr, "holywisp cold pull: warning: failed to save ledger: %s\n", strerror(errno));
		return 1;
	}

	char sz[32];
	fmt_bytes(bytes, sz, sizeof(sz));
	printf("  %sOK%s Verified SHA-256 and marked %zu files (%s) as %s COLD %s.\n", c_green(color), c_reset(color),
	       marked, sz, c_pill_cold(color), c_reset(color));
	return 0;
}

/* ---------- CLI usage & entrypoint ---------- */

static void print_usage(FILE *out) {
	fprintf(out, "Usage: holywisp cold <subcommand> [options]\n\n"
	             "Subcommands:\n"
	             "  status                      Volume dashboard (CONNECTED / LOCKED / DISCONNECTED)\n"
	             "  pull [options]              Pull backups (gdrive / divide / wisp.baby), verify SHA-256, mark COLD\n"
	             "  list                        Table of all COLD snapshots/packs (works while DISCONNECTED)\n"
	             "  verify                      Re-hash COLD files on the mounted volume against the ledger\n"
	             "  mark-cold <path> [options]  Register an existing file or directory as COLD\n"
	             "  eject                       Sync ledgers, mark DISCONNECTED, print non-root udisksctl commands\n\n"
	             "Options:\n"
	             "  --uuid <uuid>               Cold volume LUKS UUID (default: " HW_COLD_DEFAULT_UUID ")\n"
	             "  --slot <slot>               Volume slot name (default: " HW_COLD_DEFAULT_SLOT ")\n"
	             "  --label <tag>               Tag for mark-cold / pull entries\n"
	             "  --mount <dir>               Override mount point path\n"
	             "  --state-dir <dir>           Override offline ledger directory\n"
	             "  --config <path>             Config JSON path (default: ~/.config/holywisp/cold.json)\n"
	             "  --source <src>              Pull source: gdrive | divide | wisp.baby\n"
	             "  --remote <remote>           Remote path (e.g. gdrive:divide-backups)\n"
	             "  --dest <dir>                Destination directory for pull\n"
	             "  --dry-run                   Print pull command without transferring or modifying ledger\n"
	             "  --json                      Emit JSON output (status, list, verify, mark-cold, eject)\n"
	             "  --color                     Force ANSI colors\n"
	             "  --no-color                  Disable ANSI colors (also respects NO_COLOR and non-TTY)\n"
	             "  -h, --help                  Show this help\n");
}

static void fprint_json_esc(FILE *out, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	fputc('"', out);
	if (s) {
		const unsigned char *p = (const unsigned char *)s;
		while (*p) {
			const unsigned char *run = p;
			while (*p >= 0x20u && *p != '"' && *p != '\\') p++;
			if (p > run) (void)fwrite(run, 1, (size_t)(p - run), out);
			if (!*p) break;
			unsigned char c = *p++;
			switch (c) {
			case '"':
				fputs("\\\"", out);
				break;
			case '\\':
				fputs("\\\\", out);
				break;
			case '\b':
				fputs("\\b", out);
				break;
			case '\f':
				fputs("\\f", out);
				break;
			case '\n':
				fputs("\\n", out);
				break;
			case '\r':
				fputs("\\r", out);
				break;
			case '\t':
				fputs("\\t", out);
				break;
			default: {
				char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0fu], HEX[c & 0x0fu]};
				(void)fwrite(esc, 1, sizeof(esc), out);
				break;
			}
			}
		}
	}
	fputc('"', out);
}

static void render_cold_status_json(const hw_cold_volume *vol, const hw_cold_ledger *lg, FILE *out) {
	size_t cold_count = 0;
	uint64_t cold_bytes = 0;
	for (size_t i = 0; i < lg->count; i++) {
		if (strcmp(lg->entries[i].state, "COLD") == 0) {
			cold_count++;
			cold_bytes += lg->entries[i].size_bytes;
		}
	}
	fputs("{\"state\":", out);
	fprint_json_esc(out, hw_cold_state_str(vol->state));
	fputs(",\"uuid\":", out);
	fprint_json_esc(out, vol->uuid);
	fputs(",\"slot\":", out);
	fprint_json_esc(out, vol->slot[0] ? vol->slot : HW_COLD_DEFAULT_SLOT);
	fputs(",\"model\":", out);
	fprint_json_esc(out, vol->model[0] ? vol->model : HW_COLD_DEFAULT_MODEL);
	fputs(",\"block_dev\":", out);
	fprint_json_esc(out, vol->block_dev);
	fputs(",\"mapper_dev\":", out);
	fprint_json_esc(out, vol->mapper_dev);
	fputs(",\"mount_point\":", out);
	fprint_json_esc(out, vol->state == HW_COLD_STATE_CONNECTED ? vol->mount_point : lg->last_mount);
	fputs(",\"fstype\":", out);
	fprint_json_esc(out, vol->fstype);
	fprintf(out,
	        ",\"total_bytes\":%llu,\"used_bytes\":%llu,\"avail_bytes\":%llu,"
	        "\"entry_count\":%zu,\"cold_count\":%zu,\"cold_bytes\":%llu,\"last_pull_at\":%lld}\n",
	        (unsigned long long)vol->total_bytes, (unsigned long long)vol->used_bytes,
	        (unsigned long long)vol->avail_bytes, lg->count, cold_count, (unsigned long long)cold_bytes,
	        (long long)lg->last_pull_at);
}

static void render_cold_list_json(const hw_cold_volume *vol, const hw_cold_ledger *lg, FILE *out) {
	fputs("{\"state\":", out);
	fprint_json_esc(out, hw_cold_state_str(vol->state));
	fputs(",\"uuid\":", out);
	fprint_json_esc(out, vol->uuid);
	fputs(",\"entries\":[", out);
	for (size_t i = 0; i < lg->count; i++) {
		const hw_cold_entry *e = &lg->entries[i];
		if (i > 0) fputc(',', out);
		fputs("{\"id\":", out);
		fprint_json_esc(out, e->id);
		fputs(",\"state\":", out);
		fprint_json_esc(out, e->state);
		fputs(",\"rel_path\":", out);
		fprint_json_esc(out, e->rel_path);
		fputs(",\"sha256\":", out);
		fprint_json_esc(out, e->sha256);
		fputs(",\"source\":", out);
		fprint_json_esc(out, e->source);
		fputs(",\"label\":", out);
		fprint_json_esc(out, e->label);
		fprintf(out, ",\"size_bytes\":%llu,\"created_at\":%lld,\"verified_at\":%lld}",
		        (unsigned long long)e->size_bytes, (long long)e->created_at, (long long)e->verified_at);
	}
	fputs("]}\n", out);
}

int hw_cold_main(int argc, char **argv) {
	hw_cold_config cfg;
	hw_cold_config_default(&cfg);

	const char *subcmd = "status";
	int sub_idx = -1;
	int force_color = 0;
	int force_no_color = 0;
	int as_json = 0;

	/* First pass: locate --config / global overrides and subcommand. */
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
			print_usage(stdout);
			return 0;
		}
		if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
			copy_str(cfg.config_path, sizeof(cfg.config_path), argv[++i]);
		} else if (strcmp(argv[i], "--color") == 0) {
			force_color = 1;
			force_no_color = 0;
		} else if (strcmp(argv[i], "--no-color") == 0) {
			force_no_color = 1;
			force_color = 0;
		} else if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		}
	}

	/* Load ~/.config/holywisp/cold.json if present (optional). */
	(void)hw_cold_config_load(cfg.config_path, &cfg);

	/* Second pass: CLI flags override config file. */
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--uuid") == 0 && i + 1 < argc) {
			copy_str(cfg.uuid, sizeof(cfg.uuid), argv[++i]);
		} else if (strcmp(argv[i], "--slot") == 0 && i + 1 < argc) {
			copy_str(cfg.slot, sizeof(cfg.slot), argv[++i]);
		} else if (strcmp(argv[i], "--mount") == 0 && i + 1 < argc) {
			copy_str(cfg.mount_override, sizeof(cfg.mount_override), argv[++i]);
		} else if (strcmp(argv[i], "--state-dir") == 0 && i + 1 < argc) {
			copy_str(cfg.state_dir, sizeof(cfg.state_dir), argv[++i]);
		} else if (strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
			i++;
		} else if (strcmp(argv[i], "--color") == 0) {
			force_color = 1;
			force_no_color = 0;
		} else if (strcmp(argv[i], "--no-color") == 0) {
			force_no_color = 1;
			force_color = 0;
		} else if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else if (argv[i][0] != '-' && sub_idx < 0) {
			subcmd = argv[i];
			sub_idx = i;
		}
	}

	int color = cold_use_color(force_color, force_no_color);

	hw_cold_volume vol;
	hw_cold_probe_volume(&cfg, NULL, &vol);

	hw_cold_ledger lg;
	load_and_sync_ledgers(&cfg, &vol, &lg);

	int rc = 0;
	if (strcmp(subcmd, "status") == 0) {
		(void)save_both_ledgers(&cfg, &vol, &lg);
		if (as_json)
			render_cold_status_json(&vol, &lg, stdout);
		else
			hw_cold_render_status(&vol, &lg, color, stdout);
	} else if (strcmp(subcmd, "list") == 0) {
		if (as_json)
			render_cold_list_json(&vol, &lg, stdout);
		else
			hw_cold_render_list(&vol, &lg, color, stdout);
	} else if (strcmp(subcmd, "pull") == 0) {
		int rest_argc = sub_idx >= 0 ? (argc - sub_idx - 1) : 0;
		char **rest_argv = sub_idx >= 0 ? (argv + sub_idx + 1) : NULL;
		rc = cmd_pull(&cfg, &vol, &lg, color, rest_argc, rest_argv);
	} else if (strcmp(subcmd, "verify") == 0) {
		if (vol.state != HW_COLD_STATE_CONNECTED) {
			if (as_json) {
				fprintf(stdout, "{\"ok\":false,\"state\":");
				fprint_json_esc(stdout, hw_cold_state_str(vol.state));
				fprintf(stdout, ",\"ok_count\":0,\"corrupt_count\":0,\"missing_count\":0}\n");
			} else {
				fprintf(stderr, "%sholywisp cold verify:%s volume is %s; mount it before verifying.\n", c_red(color),
				        c_reset(color), hw_cold_state_str(vol.state));
				if (vol.state == HW_COLD_STATE_LOCKED) print_udisks_unlock_hint(&vol, color, stderr);
			}
			rc = 1;
		} else {
			size_t ok = 0, fail = 0, miss = 0;
			int vrc = 0;
			if (as_json) {
				FILE *devnull = fopen("/dev/null", "wb");
				vrc = hw_cold_verify_entries(&lg, &vol, 0, devnull ? devnull : stderr, &ok, &fail, &miss);
				if (devnull) fclose(devnull);
				(void)save_both_ledgers(&cfg, &vol, &lg);
				fprintf(stdout, "{\"ok\":%s,\"ok_count\":%zu,\"corrupt_count\":%zu,\"missing_count\":%zu}\n",
				        vrc == 0 ? "true" : "false", ok, fail, miss);
			} else {
				printf("\n%sholywisp cold verify%s  (%zu entries on %s)\n", c_bold(color), c_reset(color), lg.count,
				       vol.mount_point);
				vrc = hw_cold_verify_entries(&lg, &vol, color, stdout, &ok, &fail, &miss);
				(void)save_both_ledgers(&cfg, &vol, &lg);
				printf("  Summary: %s%zu ok%s, %s%zu corrupt%s, %s%zu missing%s\n\n", c_green(color), ok,
				       c_reset(color), fail ? c_red(color) : c_dim(color), fail, c_reset(color),
				       miss ? c_yellow(color) : c_dim(color), miss, c_reset(color));
			}
			rc = (vrc == 0) ? 0 : 1;
		}
	} else if (strcmp(subcmd, "mark-cold") == 0) {
		const char *target_path = NULL;
		const char *label = NULL;
		const char *source = "local";
		for (int i = (sub_idx >= 0 ? sub_idx + 1 : 1); i < argc; i++) {
			if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) {
				label = argv[++i];
			} else if (strcmp(argv[i], "--source") == 0 && i + 1 < argc) {
				source = argv[++i];
			} else if (strcmp(argv[i], "--uuid") == 0 || strcmp(argv[i], "--slot") == 0 ||
			           strcmp(argv[i], "--mount") == 0 || strcmp(argv[i], "--state-dir") == 0 ||
			           strcmp(argv[i], "--config") == 0) {
				if (i + 1 < argc) i++;
			} else if (argv[i][0] != '-' && !target_path) {
				target_path = argv[i];
			}
		}
		if (!target_path) {
			fprintf(stderr, "holywisp cold mark-cold: missing <path>\n");
			rc = 1;
		} else {
			struct stat st;
			if (stat(target_path, &st) != 0) {
				fprintf(stderr, "holywisp cold mark-cold: cannot stat %s: %s\n", target_path, strerror(errno));
				rc = 1;
			} else if (S_ISDIR(st.st_mode)) {
				size_t cnt = 0;
				uint64_t bytes = 0;
				if (walk_and_mark_dir(&lg, &vol, target_path, label, source, &cnt, &bytes) != 0) {
					fprintf(stderr, "holywisp cold mark-cold: failed to walk %s\n", target_path);
					rc = 1;
				} else {
					lg.last_pull_at = (int64_t)time(NULL);
					rc = save_both_ledgers(&cfg, &vol, &lg) == 0 ? 0 : 1;
					if (as_json) {
						fprintf(stdout,
						        "{\"ok\":%s,\"marked\":%zu,\"bytes\":%llu,\"path\":", rc == 0 ? "true" : "false", cnt,
						        (unsigned long long)bytes);
						fprint_json_esc(stdout, target_path);
						fputs("}\n", stdout);
					} else {
						char sz[32];
						fmt_bytes(bytes, sz, sizeof(sz));
						printf("  %sCOLD%s  marked %zu files (%s) from %s\n", c_cyan(color), c_reset(color), cnt, sz,
						       target_path);
					}
				}
			} else {
				hw_cold_entry e;
				if (hw_cold_mark_file(&lg, &vol, target_path, label, source, &e) != 0) {
					fprintf(stderr, "holywisp cold mark-cold: failed to hash %s: %s\n", target_path, strerror(errno));
					rc = 1;
				} else {
					lg.last_pull_at = (int64_t)time(NULL);
					rc = save_both_ledgers(&cfg, &vol, &lg) == 0 ? 0 : 1;
					if (as_json) {
						fprintf(stdout,
						        "{\"ok\":%s,\"marked\":1,\"bytes\":%llu,\"sha256\":", rc == 0 ? "true" : "false",
						        (unsigned long long)e.size_bytes);
						fprint_json_esc(stdout, e.sha256);
						fputs(",\"rel_path\":", stdout);
						fprint_json_esc(stdout, e.rel_path);
						fputs("}\n", stdout);
					} else {
						char sz[32];
						fmt_bytes(e.size_bytes, sz, sizeof(sz));
						printf("  %sCOLD%s  %.12s  %s  %s\n", c_cyan(color), c_reset(color), e.sha256, sz, e.rel_path);
					}
				}
			}
		}
	} else if (strcmp(subcmd, "eject") == 0) {
		copy_str(lg.last_state, sizeof(lg.last_state), "DISCONNECTED");
		int saved = (save_both_ledgers(&cfg, &vol, &lg) == 0);
		if (!saved && !as_json) {
			fprintf(stderr, "holywisp cold eject: warning: failed to save ledger: %s\n", strerror(errno));
		}
		if (as_json) {
			fprintf(stdout, "{\"ok\":%s,\"state\":\"DISCONNECTED\",\"uuid\":", saved ? "true" : "false");
			fprint_json_esc(stdout, vol.uuid);
			fputs(",\"mapper_dev\":", stdout);
			fprint_json_esc(stdout, vol.mapper_dev);
			fputs(",\"parent_dev\":", stdout);
			fprint_json_esc(stdout, vol.parent_dev);
			fputs("}\n", stdout);
		} else {
			printf("\n%sholywisp cold eject%s  %s DISCONNECTED %s\n", c_bold(color), c_reset(color),
			       c_pill_disconnected(color), c_reset(color));
			printf("  Ledgers synced atomically and volume marked DISCONNECTED.\n");
			printf("  Run these non-root commands to safely detach (zero sudo):\n");
			printf("    %ssync%s\n", c_cyan(color), c_reset(color));
			if (vol.mapper_dev[0]) {
				printf("    %sudisksctl unmount   -b %s%s\n", c_cyan(color), vol.mapper_dev, c_reset(color));
			} else {
				printf("    %sudisksctl unmount   -b /dev/mapper/luks-%s%s\n", c_cyan(color), vol.uuid, c_reset(color));
			}
			printf("    %sudisksctl lock      -b /dev/disk/by-uuid/%s%s\n", c_cyan(color), vol.uuid, c_reset(color));
			if (vol.parent_dev[0]) {
				printf("    %sudisksctl power-off -b %s%s\n", c_cyan(color), vol.parent_dev, c_reset(color));
			}
			printf("\n");
		}
	} else {
		fprintf(stderr, "holywisp cold: unknown subcommand '%s'\n", subcmd);
		print_usage(stderr);
		rc = 1;
	}

	hw_cold_ledger_free(&lg);
	return rc;
}
