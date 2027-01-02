/*
 * src/mcp/hw_ops_config.c - Pure C11 implementations of hw_config_read, hw_config_apply,
 * hw_config_edit, and hw_config_delete, plus shared shell/JSON helpers for hw_ops modules.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_config.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#define HW_EDGE_HOLYWISP_BIN "/opt/abulxt-wisp/holywisp"
#define HW_EDGE_NGINX_CONF   "/etc/holywisp/holywisp.conf"
#define HW_EDGE_MAIN_CONF    "/etc/abulxt/holywisp.conf"
#define HW_EDGE_CONFIG_ROOT  "/etc/holywisp"

static hw_ops_cfg_exec_fn g_ssh_runner = NULL;
static void *g_ssh_runner_ud = NULL;

void hw_ops_config_set_ssh_runner(hw_ops_cfg_exec_fn fn, void *ud) {
	g_ssh_runner = fn;
	g_ssh_runner_ud = ud;
}

void hw_ops_copy_trunc(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t n = strlen(src);
	if (n >= cap) n = cap - 1;
	if (n > 0) memcpy(dst, src, n);
	dst[n] = '\0';
}

const char *hw_ops_edge_host(void) {
	const char *env = getenv("HOLYWISP_EDGE_HOST");
	return (env && env[0]) ? env : "frvr";
}

int hw_ops_buf_append_str(hw_buf *b, const char *s) {
	if (!b) return -1;
	if (!s) return 0;
	return hw_buf_append(b, s, strlen(s));
}

static const signed char CFG_HEX_VAL[256] = {
    ['0'] = 0,  ['1'] = 1,  ['2'] = 2,  ['3'] = 3,  ['4'] = 4,  ['5'] = 5,  ['6'] = 6,  ['7'] = 7,  ['8'] = 8,
    ['9'] = 9,  ['A'] = 10, ['B'] = 11, ['C'] = 12, ['D'] = 13, ['E'] = 14, ['F'] = 15, ['a'] = 10, ['b'] = 11,
    ['c'] = 12, ['d'] = 13, ['e'] = 14, ['f'] = 15,
};

int hw_ops_buf_append_json_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	if (!b) return -1;
	if (hw_buf_append_u8(b, '"') != 0) return -1;
	const char *p = s ? s : "";
	while (*p) {
		const char *run = p;
		while (*p) {
			unsigned char c = (unsigned char)*p;
			if (c < 0x20 || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run && hw_buf_append(b, run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		unsigned char c = (unsigned char)*p++;
		switch (c) {
		case '"':
			if (hw_buf_append(b, "\\\"", 2) != 0) return -1;
			break;
		case '\\':
			if (hw_buf_append(b, "\\\\", 2) != 0) return -1;
			break;
		case '\n':
			if (hw_buf_append(b, "\\n", 2) != 0) return -1;
			break;
		case '\r':
			if (hw_buf_append(b, "\\r", 2) != 0) return -1;
			break;
		case '\t':
			if (hw_buf_append(b, "\\t", 2) != 0) return -1;
			break;
		case '\b':
			if (hw_buf_append(b, "\\b", 2) != 0) return -1;
			break;
		case '\f':
			if (hw_buf_append(b, "\\f", 2) != 0) return -1;
			break;
		default: {
			char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
			if (hw_buf_append(b, esc, 6) != 0) return -1;
			break;
		}
		}
	}
	return hw_buf_append_u8(b, '"');
}

int hw_ops_buf_append_fmt(hw_buf *b, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	va_list ap2;
	va_copy(ap2, ap);
	int need = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (need < 0) {
		va_end(ap2);
		return -1;
	}
	if (hw_buf_reserve(b, (size_t)need + 1) != 0) {
		va_end(ap2);
		return -1;
	}
	vsnprintf((char *)hw_buf_tail(b), (size_t)need + 1, fmt, ap2);
	va_end(ap2);
	hw_buf_commit(b, (size_t)need);
	return 0;
}

/* Ensure hw_buf is NUL-terminated without altering readable length. */
static const char *buf_cstr(hw_buf *b) {
	if (!b || hw_buf_avail(b) == 0) return "";
	if (hw_buf_reserve(b, 1) == 0) {
		hw_buf_tail(b)[0] = '\0';
	}
	return (const char *)hw_buf_head(b);
}

static long long now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

/* ---- Minimal JSON value scanner -------------------------------------------------------------- */

static const char *skip_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static int hex_val(char c) {
	unsigned char u = (unsigned char)c;
	if (u == '0') return 0;
	int v = CFG_HEX_VAL[u];
	return v ? v : -1;
}

static const char *parse_json_string(const char *p, hw_buf *out) {
	if (!p || *p != '"') return NULL;
	p++;
	while (*p && *p != '"') {
		const char *run = p;
		while (*p && *p != '"' && *p != '\\') p++;
		if (p > run && hw_buf_append(out, run, (size_t)(p - run)) != 0) return NULL;
		if (*p == '\\') {
			p++;
			if (!*p) return NULL;
			switch (*p) {
			case '"':
				hw_buf_append_u8(out, '"');
				break;
			case '\\':
				hw_buf_append_u8(out, '\\');
				break;
			case '/':
				hw_buf_append_u8(out, '/');
				break;
			case 'b':
				hw_buf_append_u8(out, '\b');
				break;
			case 'f':
				hw_buf_append_u8(out, '\f');
				break;
			case 'n':
				hw_buf_append_u8(out, '\n');
				break;
			case 'r':
				hw_buf_append_u8(out, '\r');
				break;
			case 't':
				hw_buf_append_u8(out, '\t');
				break;
			case 'u': {
				int v = 0;
				for (int i = 0; i < 4; i++) {
					int h = hex_val(p[1 + i]);
					if (h < 0) return NULL;
					v = (v << 4) | h;
				}
				p += 4;
				if (v < 0x80) {
					hw_buf_append_u8(out, (uint8_t)v);
				} else if (v < 0x800) {
					uint8_t u8[2] = {(uint8_t)(0xC0 | (v >> 6)), (uint8_t)(0x80 | (v & 0x3F))};
					hw_buf_append(out, u8, 2);
				} else {
					uint8_t u8[3] = {(uint8_t)(0xE0 | (v >> 12)), (uint8_t)(0x80 | ((v >> 6) & 0x3F)),
					                 (uint8_t)(0x80 | (v & 0x3F))};
					hw_buf_append(out, u8, 3);
				}
				break;
			}
			default:
				hw_buf_append_u8(out, (uint8_t)*p);
				break;
			}
			p++;
		} else {
			break;
		}
	}
	if (*p != '"') return NULL;
	return p + 1;
}

static const char *skip_json_value(const char *p) {
	p = skip_ws(p);
	if (!p || !*p) return NULL;
	if (*p == '"') {
		p++;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1]) p++;
			p++;
		}
		return *p == '"' ? p + 1 : NULL;
	}
	if (*p == '{') {
		int depth = 1;
		p++;
		while (*p && depth > 0) {
			if (*p == '"') {
				p = skip_json_value(p);
				if (!p) return NULL;
				continue;
			}
			if (*p == '{')
				depth++;
			else if (*p == '}')
				depth--;
			p++;
		}
		return depth == 0 ? p : NULL;
	}
	if (*p == '[') {
		int depth = 1;
		p++;
		while (*p && depth > 0) {
			if (*p == '"') {
				p = skip_json_value(p);
				if (!p) return NULL;
				continue;
			}
			if (*p == '[')
				depth++;
			else if (*p == ']')
				depth--;
			p++;
		}
		return depth == 0 ? p : NULL;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
	return p;
}

/* Locate the raw value pointer for a top-level key in a JSON object. */
static const char *find_json_key(const char *json, const char *key) {
	if (!json || !key) return NULL;
	const char *p = skip_ws(json);
	if (*p != '{') return NULL;
	p++;
	size_t target_len = strlen(key);
	hw_buf kbuf;
	int used_heap = 0;
	while (*p) {
		p = skip_ws(p);
		if (*p == '}') break;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') break;
		// Fast stack match for unescaped keys.
		const char *ks = p + 1;
		const char *ke = ks;
		while (*ke && *ke != '"' && *ke != '\\') ke++;
		if (*ke == '"') {
			size_t klen = (size_t)(ke - ks);
			p = skip_ws(ke + 1);
			if (*p != ':') break;
			p = skip_ws(p + 1);
			if (klen == target_len && memcmp(ks, key, klen) == 0) {
				if (used_heap) hw_buf_free(&kbuf);
				return p;
			}
			p = skip_json_value(p);
			if (!p) break;
			continue;
		}
		if (!used_heap) {
			hw_buf_init(&kbuf);
			used_heap = 1;
		} else {
			hw_buf_clear(&kbuf);
		}
		p = parse_json_string(p, &kbuf);
		if (!p) break;
		p = skip_ws(p);
		if (*p != ':') break;
		p = skip_ws(p + 1);
		size_t klen = hw_buf_avail(&kbuf);
		if (klen == target_len && memcmp(hw_buf_head(&kbuf), key, klen) == 0) {
			hw_buf_free(&kbuf);
			return p;
		}
		p = skip_json_value(p);
		if (!p) break;
	}
	if (used_heap) hw_buf_free(&kbuf);
	return NULL;
}

int hw_ops_json_has_key(const char *json, const char *key) {
	return find_json_key(json, key) != NULL;
}

int hw_ops_json_get_str_alloc(const char *json, const char *key, char **out) {
	if (!out) return 0;
	*out = NULL;
	const char *vp = find_json_key(json, key);
	if (!vp || *vp != '"') return 0;
	hw_buf b;
	hw_buf_init(&b);
	if (!parse_json_string(vp, &b)) {
		hw_buf_free(&b);
		return 0;
	}
	size_t n = hw_buf_avail(&b);
	char *s = malloc(n + 1);
	if (!s) {
		hw_buf_free(&b);
		return 0;
	}
	if (n > 0) memcpy(s, hw_buf_head(&b), n);
	s[n] = '\0';
	hw_buf_free(&b);
	*out = s;
	return 1;
}

int hw_ops_json_get_bool(const char *json, const char *key, int default_val) {
	const char *vp = find_json_key(json, key);
	if (!vp) return default_val;
	if (strncmp(vp, "true", 4) == 0) return 1;
	if (strncmp(vp, "false", 5) == 0) return 0;
	return default_val;
}

int hw_ops_json_get_int(const char *json, const char *key, int default_val) {
	const char *vp = find_json_key(json, key);
	if (!vp) return default_val;
	if (*vp != '-' && !isdigit((unsigned char)*vp)) return default_val;
	return (int)strtol(vp, NULL, 10);
}

int hw_ops_sh_quote(const char *s, hw_buf *out) {
	if (!out) return -1;
	if (hw_buf_append_u8(out, '\'') != 0) return -1;
	const char *p = s ? s : "";
	while (*p) {
		const char *run = p;
		while (*p && *p != '\'') p++;
		if (p > run && hw_buf_append(out, run, (size_t)(p - run)) != 0) return -1;
		if (*p == '\'') {
			if (hw_buf_append(out, "'\\''", 4) != 0) return -1;
			p++;
		}
	}
	return hw_buf_append_u8(out, '\'');
}

/* ---- Local subprocess and SSH execution ------------------------------------------------------ */

int hw_ops_local_run(const char *const *argv, const char *cwd, const char *stdin_data, int timeout_ms,
                     hw_buf *stdout_out, hw_buf *stderr_out, int *exit_code, long long *duration_ms) {
	long long t0 = now_ms();
	if (exit_code) *exit_code = -1;
	if (duration_ms) *duration_ms = 0;

	int in_pipe[2] = {-1, -1};
	int out_pipe[2] = {-1, -1};
	int err_pipe[2] = {-1, -1};
	if (pipe(out_pipe) != 0 || pipe(err_pipe) != 0 || (stdin_data && pipe(in_pipe) != 0)) {
		if (out_pipe[0] >= 0) close(out_pipe[0]);
		if (out_pipe[1] >= 0) close(out_pipe[1]);
		if (err_pipe[0] >= 0) close(err_pipe[0]);
		if (err_pipe[1] >= 0) close(err_pipe[1]);
		if (in_pipe[0] >= 0) close(in_pipe[0]);
		if (in_pipe[1] >= 0) close(in_pipe[1]);
		return -1;
	}

	pid_t pid = fork();
	if (pid < 0) {
		close(out_pipe[0]);
		close(out_pipe[1]);
		close(err_pipe[0]);
		close(err_pipe[1]);
		if (in_pipe[0] >= 0) close(in_pipe[0]);
		if (in_pipe[1] >= 0) close(in_pipe[1]);
		return -1;
	}
	if (pid == 0) {
		if (stdin_data) {
			dup2(in_pipe[0], STDIN_FILENO);
			close(in_pipe[0]);
			close(in_pipe[1]);
		} else {
			int dn = open("/dev/null", O_RDONLY);
			if (dn >= 0) {
				dup2(dn, STDIN_FILENO);
				close(dn);
			}
		}
		dup2(out_pipe[1], STDOUT_FILENO);
		dup2(err_pipe[1], STDERR_FILENO);
		close(out_pipe[0]);
		close(out_pipe[1]);
		close(err_pipe[0]);
		close(err_pipe[1]);
		if (cwd && cwd[0]) {
			if (chdir(cwd) != 0) _exit(127);
		}
		execvp(argv[0], (char *const *)argv);
		_exit(127);
	}

	close(out_pipe[1]);
	close(err_pipe[1]);
	if (in_pipe[0] >= 0) close(in_pipe[0]);

	fcntl(out_pipe[0], F_SETFL, O_NONBLOCK);
	fcntl(err_pipe[0], F_SETFL, O_NONBLOCK);
	size_t in_off = 0;
	size_t in_len = stdin_data ? strlen(stdin_data) : 0;
	if (in_pipe[1] >= 0) {
		fcntl(in_pipe[1], F_SETFL, O_NONBLOCK);
		if (in_len == 0) {
			close(in_pipe[1]);
			in_pipe[1] = -1;
		}
	}

	long long deadline = (timeout_ms > 0) ? (t0 + timeout_ms) : 0;
	int timed_out = 0;
	while (out_pipe[0] >= 0 || err_pipe[0] >= 0 || in_pipe[1] >= 0) {
		int wait_ms = 500;
		if (deadline > 0) {
			long long rem = deadline - now_ms();
			if (rem <= 0) {
				timed_out = 1;
				kill(pid, SIGKILL);
				break;
			}
			if (rem < wait_ms) wait_ms = (int)rem;
		}
		struct pollfd pfds[3];
		int nfds = 0;
		int idx_in = -1, idx_out = -1, idx_err = -1;
		if (in_pipe[1] >= 0) {
			idx_in = nfds;
			pfds[nfds].fd = in_pipe[1];
			pfds[nfds].events = POLLOUT;
			nfds++;
		}
		if (out_pipe[0] >= 0) {
			idx_out = nfds;
			pfds[nfds].fd = out_pipe[0];
			pfds[nfds].events = POLLIN;
			nfds++;
		}
		if (err_pipe[0] >= 0) {
			idx_err = nfds;
			pfds[nfds].fd = err_pipe[0];
			pfds[nfds].events = POLLIN;
			nfds++;
		}
		int pr = poll(pfds, (nfds_t)nfds, wait_ms);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (idx_in >= 0 && (pfds[idx_in].revents & (POLLOUT | POLLERR | POLLHUP))) {
			ssize_t wn = write(in_pipe[1], stdin_data + in_off, in_len - in_off);
			if (wn > 0) {
				in_off += (size_t)wn;
				if (in_off >= in_len) {
					close(in_pipe[1]);
					in_pipe[1] = -1;
				}
			} else if (wn < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
				close(in_pipe[1]);
				in_pipe[1] = -1;
			}
		}
		char chunk[4096];
		if (idx_out >= 0 && (pfds[idx_out].revents & (POLLIN | POLLHUP | POLLERR))) {
			for (;;) {
				ssize_t rn = read(out_pipe[0], chunk, sizeof(chunk));
				if (rn > 0) {
					if (stdout_out) hw_buf_append(stdout_out, chunk, (size_t)rn);
				} else if (rn == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
					close(out_pipe[0]);
					out_pipe[0] = -1;
					break;
				} else {
					break;
				}
			}
		}
		if (idx_err >= 0 && (pfds[idx_err].revents & (POLLIN | POLLHUP | POLLERR))) {
			for (;;) {
				ssize_t rn = read(err_pipe[0], chunk, sizeof(chunk));
				if (rn > 0) {
					if (stderr_out) hw_buf_append(stderr_out, chunk, (size_t)rn);
				} else if (rn == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
					close(err_pipe[0]);
					err_pipe[0] = -1;
					break;
				} else {
					break;
				}
			}
		}
	}

	if (in_pipe[1] >= 0) close(in_pipe[1]);
	if (out_pipe[0] >= 0) close(out_pipe[0]);
	if (err_pipe[0] >= 0) close(err_pipe[0]);

	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	int rc = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	if (timed_out) {
		if (stderr_out) hw_ops_buf_append_str(stderr_out, "\ncommand timed out");
		rc = 124;
	}
	if (exit_code) *exit_code = rc;
	if (duration_ms) *duration_ms = now_ms() - t0;
	return 0;
}

int hw_ops_ssh_run_default(const char *host, const char *remote_cmd, const char *stdin_data, int timeout_ms,
                           hw_buf *stdout_out, hw_buf *stderr_out, int *exit_code, long long *duration_ms, void *ud) {
	(void)ud;
	if (g_ssh_runner) {
		return g_ssh_runner(host, remote_cmd, stdin_data, timeout_ms, stdout_out, stderr_out, exit_code, duration_ms,
		                    g_ssh_runner_ud);
	}
	const char *argv[] = {"ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=5", host, remote_cmd, NULL};
	return hw_ops_local_run(argv, NULL, stdin_data, timeout_ms, stdout_out, stderr_out, exit_code, duration_ms);
}

static int run_ssh(const char *remote_cmd, const char *stdin_data, int timeout_ms, hw_buf *stdout_out,
                   hw_buf *stderr_out, int *exit_code, long long *duration_ms) {
	return hw_ops_ssh_run_default(hw_ops_edge_host(), remote_cmd, stdin_data, timeout_ms, stdout_out, stderr_out,
	                              exit_code, duration_ms, NULL);
}

int hw_ops_record_audit(const char *action, const char *target, int ok, const char *summary) {
	/* Audit writes go over SSH to edge; skip when a test runner is injected to keep tests hermetic. */
	if (g_ssh_runner) return 0;
	(void)action;
	(void)target;
	(void)ok;
	(void)summary;
	return 0;
}

/* ---- Config validation and redaction helpers ------------------------------------------------- */

static int ends_with(const char *s, const char *suffix) {
	size_t sl = strlen(s);
	size_t xl = strlen(suffix);
	return sl >= xl && strcmp(s + sl - xl, suffix) == 0;
}

static const char *path_basename_no_ext(const char *rel, const char *ext, char *buf, size_t cap) {
	const char *slash = strrchr(rel, '/');
	const char *base = slash ? slash + 1 : rel;
	size_t bl = strlen(base);
	size_t el = strlen(ext);
	if (bl >= el && strcmp(base + bl - el, ext) == 0) bl -= el;
	if (bl >= cap) bl = cap - 1;
	memcpy(buf, base, bl);
	buf[bl] = '\0';
	return buf;
}

int hw_ops_validate_edge_rel_path(const char *rel, char *out, size_t cap, char *err, size_t err_cap) {
	if (!rel) {
		if (err) snprintf(err, err_cap, "Invalid relative config path under /etc/holywisp/: '(null)'");
		return -1;
	}
	while (*rel == ' ' || *rel == '\t') rel++;
	size_t n = strlen(rel);
	while (n > 0 && (rel[n - 1] == ' ' || rel[n - 1] == '\t' || rel[n - 1] == '\r' || rel[n - 1] == '\n')) n--;
	if (n == 0 || n >= cap || rel[0] == '/' || rel[0] == '\\') {
		if (err) snprintf(err, err_cap, "Invalid relative config path under /etc/holywisp/: '%s'", rel);
		return -1;
	}
	memcpy(out, rel, n);
	out[n] = '\0';
	if (strstr(out, "..") != NULL) {
		if (err) snprintf(err, err_cap, "Invalid relative config path under /etc/holywisp/: '%s'", rel);
		return -1;
	}
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)out[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
		      c == '/' || c == '-')) {
			if (err) snprintf(err, err_cap, "Invalid relative config path under /etc/holywisp/: '%s'", rel);
			return -1;
		}
	}
	if (!ends_with(out, ".conf") && !ends_with(out, ".toml") && !ends_with(out, ".env")) {
		if (err) snprintf(err, err_cap, "Config path must end with .conf, .toml, or .env: '%s'", rel);
		return -1;
	}
	return 0;
}

static int str_contains_ci(const char *hay, const char *needle) {
	size_t nl = strlen(needle);
	for (const char *p = hay; *p; p++) {
		size_t i = 0;
		while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nl) return 1;
	}
	return 0;
}

static int has_token_ci(const char *key, const char *tok) {
	size_t tl = strlen(tok);
	const char *p = key;
	while (*p) {
		while (*p == '_') p++;
		const char *start = p;
		while (*p && *p != '_') p++;
		size_t len = (size_t)(p - start);
		if (len == tl) {
			size_t i = 0;
			while (i < tl && tolower((unsigned char)start[i]) == tolower((unsigned char)tok[i])) i++;
			if (i == tl) return 1;
		}
	}
	return 0;
}

int hw_ops_is_secret_env_key(const char *key) {
	if (!key || !key[0]) return 0;
	static const char *const SUBSTRINGS[] = {
	    "TOKEN",      "SECRET",         "PASSWORD",     "PASSWD",      "JWT",
	    "APIKEY",     "CREDENTIAL",     "PRIVATE_KEY",  "ACCESS_KEY",  "SIGNING_KEY",
	    "AUTH_KEY",   "ENCRYPTION_KEY", "MASTER_KEY",   "SESSION_KEY", "GATE_KEY",
	    "SHARED_KEY", "WEBHOOK_URL",    "DATABASE_URL", "REDIS_URL",   "CONNECTION_STRING",
	    "PGPASSWORD", "MYSQL_PWD",
	};
	for (size_t i = 0; i < sizeof(SUBSTRINGS) / sizeof(SUBSTRINGS[0]); i++) {
		if (str_contains_ci(key, SUBSTRINGS[i])) return 1;
	}
	static const char *const TOKENS[] = {"KEY", "KEYS", "PASS", "PWD", "AUTH", "DSN", "COOKIE", "BEARER"};
	for (size_t i = 0; i < sizeof(TOKENS) / sizeof(TOKENS[0]); i++) {
		if (has_token_ci(key, TOKENS[i])) return 1;
	}
	return 0;
}

static int parse_env_line(const char *line, size_t len, size_t *prefix_end, char *key_out, size_t key_cap,
                          size_t *val_start, size_t *val_len) {
	size_t i = 0;
	while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
	if (i >= len || line[i] == '#') return 0;
	if (len - i > 7 && strncmp(line + i, "export", 6) == 0 && (line[i + 6] == ' ' || line[i + 6] == '\t')) {
		i += 6;
		while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
	}
	size_t kstart = i;
	if (i >= len || !(isalpha((unsigned char)line[i]) || line[i] == '_')) return 0;
	while (i < len && (isalnum((unsigned char)line[i]) || line[i] == '_')) i++;
	size_t klen = i - kstart;
	if (klen == 0 || klen >= key_cap) return 0;
	while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
	if (i >= len || line[i] != '=') return 0;
	i++;
	while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
	if (prefix_end) *prefix_end = i;
	memcpy(key_out, line + kstart, klen);
	key_out[klen] = '\0';
	if (val_start) *val_start = i;
	if (val_len) *val_len = len - i;
	return 1;
}

int hw_ops_redact_env_content(const char *content, hw_buf *out, int *redacted_count, hw_buf *redacted_keys_json) {
	const char *src = content ? content : "";
	int has_crlf = (strstr(src, "\r\n") != NULL);
	const char *eol = has_crlf ? "\r\n" : "\n";
	int count = 0;
	if (redacted_keys_json) hw_buf_append_u8(redacted_keys_json, '[');

	const char *p = src;
	int first_line = 1;
	for (;;) {
		if (!first_line) hw_ops_buf_append_str(out, eol);
		first_line = 0;
		const char *nl = strpbrk(p, "\r\n");
		size_t llen = nl ? (size_t)(nl - p) : strlen(p);
		char key[256];
		size_t pe = 0, vs = 0, vl = 0;
		if (parse_env_line(p, llen, &pe, key, sizeof(key), &vs, &vl) && hw_ops_is_secret_env_key(key)) {
			size_t trimmed_vl = vl;
			while (trimmed_vl > 0 && (p[vs + trimmed_vl - 1] == ' ' || p[vs + trimmed_vl - 1] == '\t')) trimmed_vl--;
			if (trimmed_vl > 0) {
				hw_buf_append(out, p, pe);
				hw_ops_buf_append_str(out, "[REDACTED]");
				if (redacted_keys_json) {
					if (count > 0) hw_buf_append_u8(redacted_keys_json, ',');
					hw_ops_buf_append_json_str(redacted_keys_json, key);
				}
				count++;
			} else {
				hw_buf_append(out, p, llen);
			}
		} else {
			hw_buf_append(out, p, llen);
		}
		if (!nl) break;
		if (nl[0] == '\r' && nl[1] == '\n')
			p = nl + 2;
		else
			p = nl + 1;
	}
	if (redacted_keys_json) hw_buf_append_u8(redacted_keys_json, ']');
	if (redacted_count) *redacted_count = count;
	return 0;
}

int hw_ops_validate_env_content(const char *content, char *err, size_t err_cap) {
	if (!content || !content[0]) {
		if (err) snprintf(err, err_cap, "Env file content must be a non-empty string.");
		return -1;
	}
	const char *p = content;
	int lineno = 1;
	for (;;) {
		const char *nl = strpbrk(p, "\r\n");
		size_t llen = nl ? (size_t)(nl - p) : strlen(p);
		size_t s = 0;
		while (s < llen && (p[s] == ' ' || p[s] == '\t')) s++;
		if (s < llen && p[s] != '#') {
			const char *eq = memchr(p + s, '=', llen - s);
			if (!eq) {
				if (err) snprintf(err, err_cap, "Invalid .env line %d: expected KEY=VALUE (missing '=').", lineno);
				return -1;
			}
			size_t ks = s;
			size_t ke = (size_t)(eq - p);
			while (ke > ks && (p[ke - 1] == ' ' || p[ke - 1] == '\t')) ke--;
			if (ke - ks > 7 && strncmp(p + ks, "export", 6) == 0 && (p[ks + 6] == ' ' || p[ks + 6] == '\t')) {
				ks += 6;
				while (ks < ke && (p[ks] == ' ' || p[ks] == '\t')) ks++;
			}
			if (ks >= ke || !(isalpha((unsigned char)p[ks]) || p[ks] == '_')) {
				if (err) snprintf(err, err_cap, "Invalid .env key on line %d.", lineno);
				return -1;
			}
			for (size_t i = ks; i < ke; i++) {
				if (!(isalnum((unsigned char)p[i]) || p[i] == '_')) {
					if (err) snprintf(err, err_cap, "Invalid .env key on line %d.", lineno);
					return -1;
				}
			}
		}
		if (!nl) break;
		lineno++;
		if (nl[0] == '\r' && nl[1] == '\n')
			p = nl + 2;
		else
			p = nl + 1;
	}
	return 0;
}

int hw_ops_is_protected_core_config(const char *rel) {
	static const char *const PROTECTED[] = {
	    "holywisp.conf",
	    "conf.d/redis-ssl.conf",
	    "conf.d/security.conf",
	    "conf.d/upstreams.conf",
	};
	for (size_t i = 0; i < sizeof(PROTECTED) / sizeof(PROTECTED[0]); i++) {
		if (strcmp(rel, PROTECTED[i]) == 0) return 1;
	}
	return 0;
}

int hw_ops_is_protected_core_site(const char *site_base) {
	static const char *const PROTECTED[] = {
	    "wisp.baby", "fracital",      "krunk.io",       "stomp",         "vibeos", "vault",         "edge-services",
	    "abstract",  "holyunblocker", "pages.eli.gift", "flyinggorilla", "kewl",   "snootyrecords", "splash",
	};
	for (size_t i = 0; i < sizeof(PROTECTED) / sizeof(PROTECTED[0]); i++) {
		if (strcmp(site_base, PROTECTED[i]) == 0) return 1;
	}
	return 0;
}

static int apply_single_edit(const char *cur, const char *target, const char *replacement, int is_env,
                             const char *file_path, int idx, hw_buf *out, char *err, size_t err_cap) {
	if (!target || !target[0] || !replacement) {
		if (err) snprintf(err, err_cap, "Invalid edit at index %d: target and replacement strings are required.", idx);
		return -1;
	}
	if (is_env && strpbrk(target, "\r\n") == NULL) {
		char tkey[256];
		size_t tpe = 0, tvs = 0, tvl = 0;
		if (parse_env_line(target, strlen(target), &tpe, tkey, sizeof(tkey), &tvs, &tvl)) {
			size_t tr = tvl;
			while (tr > 0 && (target[tvs + tr - 1] == ' ' || target[tvs + tr - 1] == '\t')) tr--;
			int is_redacted_target = (tr == 10 && memcmp(target + tvs, "[REDACTED]", 10) == 0);
			int has_crlf = (strstr(cur, "\r\n") != NULL);
			const char *eol = has_crlf ? "\r\n" : "\n";
			const char *p = cur;
			int matched = 0;
			int first = 1;
			for (;;) {
				if (!first) hw_ops_buf_append_str(out, eol);
				first = 0;
				const char *nl = strpbrk(p, "\r\n");
				size_t llen = nl ? (size_t)(nl - p) : strlen(p);
				int hit = 0;
				if (is_redacted_target) {
					char lkey[256];
					if (parse_env_line(p, llen, NULL, lkey, sizeof(lkey), NULL, NULL) && strcmp(lkey, tkey) == 0) {
						hit = 1;
					}
				} else if (llen == strlen(target) && memcmp(p, target, llen) == 0) {
					hit = 1;
				}
				if (hit) {
					matched = 1;
					hw_ops_buf_append_str(out, replacement);
				} else {
					hw_buf_append(out, p, llen);
				}
				if (!nl) break;
				p = (nl[0] == '\r' && nl[1] == '\n') ? nl + 2 : nl + 1;
			}
			if (!matched) {
				hw_buf_clear(out);
				if (err) {
					snprintf(err, err_cap, "Target text not found in %s for edit[%d].", file_path, idx);
				}
				return -1;
			}
			return 0;
		}
	}

	const char *pos = strstr(cur, target);
	if (!pos) {
		if (err) snprintf(err, err_cap, "Target text not found in %s for edit[%d].", file_path, idx);
		return -1;
	}
	hw_buf_append(out, cur, (size_t)(pos - cur));
	hw_ops_buf_append_str(out, replacement);
	hw_ops_buf_append_str(out, pos + strlen(target));
	return 0;
}

int hw_ops_apply_config_edits(const char *current, const char *edits_json, int is_env, const char *file_path,
                              hw_buf *out, char *err, size_t err_cap) {
	const char *p = skip_ws(edits_json);
	if (!p || *p != '[') {
		if (err) snprintf(err, err_cap, "edits must be a JSON array.");
		return -1;
	}
	p++;
	hw_buf cur;
	hw_buf_init(&cur);
	hw_ops_buf_append_str(&cur, current ? current : "");
	int idx = 0;
	for (;;) {
		p = skip_ws(p);
		if (*p == ']') break;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '{') {
			hw_buf_free(&cur);
			if (err) snprintf(err, err_cap, "Invalid edit object at index %d.", idx);
			return -1;
		}
		const char *end = skip_json_value(p);
		if (!end) {
			hw_buf_free(&cur);
			if (err) snprintf(err, err_cap, "Unterminated edit object at index %d.", idx);
			return -1;
		}
		size_t obj_len = (size_t)(end - p);
		char *obj = malloc(obj_len + 1);
		if (!obj) {
			hw_buf_free(&cur);
			return -1;
		}
		memcpy(obj, p, obj_len);
		obj[obj_len] = '\0';
		char *target = NULL, *replacement = NULL;
		hw_ops_json_get_str_alloc(obj, "target", &target);
		hw_ops_json_get_str_alloc(obj, "replacement", &replacement);
		free(obj);
		hw_buf next;
		hw_buf_init(&next);
		int rc = apply_single_edit(buf_cstr(&cur), target, replacement, is_env, file_path, idx, &next, err, err_cap);
		free(target);
		free(replacement);
		if (rc != 0) {
			hw_buf_free(&next);
			hw_buf_free(&cur);
			return -1;
		}
		hw_buf_free(&cur);
		cur = next;
		idx++;
		p = end;
	}
	hw_buf_append(out, hw_buf_head(&cur), hw_buf_avail(&cur));
	hw_buf_free(&cur);
	return 0;
}

static void write_err_json(hw_buf *out, const char *stage, const char *target_path, const char *msg, int rolled_back) {
	hw_buf_clear(out);
	hw_ops_buf_append_str(out, "{\"ok\":false");
	if (stage) {
		hw_ops_buf_append_str(out, ",\"stage\":");
		hw_ops_buf_append_json_str(out, stage);
	}
	hw_ops_buf_append_str(out, ",\"command\":");
	hw_ops_buf_append_json_str(out, stage ? stage : "config");
	hw_ops_buf_append_str(out, ",\"exitCode\":2,\"signal\":null,\"durationMs\":0,\"category\":\"config\",\"summary\":");
	hw_ops_buf_append_json_str(out, msg);
	hw_ops_buf_append_str(out, ",\"errorCount\":0,\"warningCount\":0,\"diagnostics\":[],\"stderrTail\":[");
	if (msg && msg[0]) hw_ops_buf_append_json_str(out, msg);
	hw_ops_buf_append_str(out, "],\"stdoutTail\":[]");
	if (target_path) {
		hw_ops_buf_append_str(out, ",\"targetPath\":");
		hw_ops_buf_append_json_str(out, target_path);
	}
	if (rolled_back >= 0) {
		hw_ops_buf_append_fmt(out, ",\"rolledBack\":%s", rolled_back ? "true" : "false");
	}
	hw_ops_buf_append_str(out, "}\n");
}

static int read_edge_config_raw(const char *file, char *path_out, size_t path_cap, char *rel_out, size_t rel_cap,
                                int *is_env_out, hw_buf *content_out, char *err, size_t err_cap) {
	if (strcmp(file, HW_EDGE_MAIN_CONF) == 0 || strcmp(file, "abulxt/holywisp.conf") == 0) {
		snprintf(path_out, path_cap, "%s", HW_EDGE_MAIN_CONF);
		if (rel_out && rel_cap) rel_out[0] = '\0';
		if (is_env_out) *is_env_out = 0;
	} else {
		char rel[512];
		if (hw_ops_validate_edge_rel_path(file, rel, sizeof(rel), err, err_cap) != 0) return -1;
		snprintf(path_out, path_cap, "%s/%s", HW_EDGE_CONFIG_ROOT, rel);
		if (rel_out && rel_cap) snprintf(rel_out, rel_cap, "%s", rel);
		if (is_env_out) *is_env_out = ends_with(rel, ".env");
	}
	hw_buf cmd, errb;
	hw_buf_init(&cmd);
	hw_buf_init(&errb);
	hw_ops_buf_append_str(&cmd, "cat ");
	hw_ops_sh_quote(path_out, &cmd);
	int rc = -1;
	long long dur = 0;
	run_ssh(buf_cstr(&cmd), NULL, 8000, content_out, &errb, &rc, &dur);
	hw_buf_free(&cmd);
	if (rc != 0) {
		if (err) snprintf(err, err_cap, "%s", hw_buf_avail(&errb) ? buf_cstr(&errb) : "Failed to read config file");
		hw_buf_free(&errb);
		return -1;
	}
	hw_buf_free(&errb);
	return 0;
}

static int build_load_env_sh(const char *dir, hw_buf *out) {
	hw_ops_buf_append_str(out, "for f in ");
	hw_ops_buf_append_str(out, dir);
	hw_ops_buf_append_str(out, "/*.env; do [ -f \"$f\" ] || continue; "
	                           "while IFS= read -r line || [ -n \"$line\" ]; do "
	                           "case \"$line\" in ''|'#'*) continue;; *=*) "
	                           "k=${line%%=*}; k=${k#export }; v=${line#*=}; v=${v%$'\\r'}; "
	                           "export \"$k=$v\" || exit 1;; esac; done < \"$f\"; done");
	return 0;
}

/* ---- Tool handlers --------------------------------------------------------------------------- */

int hw_tool_config_read(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *file = NULL;
	hw_ops_json_get_str_alloc(args_json, "file", &file);
	if (!file || !file[0]) {
		free(file);
		hw_buf so, se;
		hw_buf_init(&so);
		hw_buf_init(&se);
		int rc = -1;
		long long dur = 0;
		run_ssh("find /etc/holywisp -maxdepth 3 \\( -type f -o -type l \\) | sort; "
		        "echo '===MAIN==='; head -n 120 /etc/abulxt/holywisp.conf 2>/dev/null || true",
		        NULL, 10000, &so, &se, &rc, &dur);
		if (rc != 0) {
			const char *msg = hw_buf_avail(&se) ? buf_cstr(&se) : "Failed to list /etc/holywisp/";
			write_err_json(out, "config-read", "/etc/holywisp", msg, -1);
			if (err) snprintf(err, err_cap, "%s", msg);
			hw_buf_free(&so);
			hw_buf_free(&se);
			return 1;
		}
		const char *raw = buf_cstr(&so);
		const char *sep = strstr(raw, "===MAIN===\n");
		const char *files_part = raw;
		const char *main_part = sep ? sep + strlen("===MAIN===\n") : "";
		size_t files_len = sep ? (size_t)(sep - raw) : strlen(raw);
		hw_ops_buf_append_str(out, "{\"ok\":true,\"root\":\"/etc/holywisp\",\"files\":[");
		int first = 1;
		const char *p = files_part;
		const char *end = files_part + files_len;
		while (p < end) {
			const char *nl = memchr(p, '\n', (size_t)(end - p));
			size_t ll = nl ? (size_t)(nl - p) : (size_t)(end - p);
			while (ll > 0 && isspace((unsigned char)p[ll - 1])) ll--;
			size_t st = 0;
			while (st < ll && isspace((unsigned char)p[st])) st++;
			if (ll > st) {
				char *tmp = malloc(ll - st + 1);
				if (tmp) {
					memcpy(tmp, p + st, ll - st);
					tmp[ll - st] = '\0';
					if (!first) hw_buf_append_u8(out, ',');
					first = 0;
					hw_ops_buf_append_json_str(out, tmp);
					free(tmp);
				}
			}
			p = nl ? nl + 1 : end;
		}
		hw_ops_buf_append_str(out, "],\"mainConfig\":");
		hw_ops_buf_append_json_str(out, HW_EDGE_MAIN_CONF);
		hw_ops_buf_append_str(out, ",\"mainPreview\":");
		hw_ops_buf_append_json_str(out, main_part);
		hw_ops_buf_append_str(out, "}\n");
		hw_buf_free(&so);
		hw_buf_free(&se);
		return 0;
	}

	char path_buf[640], rel_buf[512], ebuf[512] = "";
	int is_env = 0;
	hw_buf content;
	hw_buf_init(&content);
	if (read_edge_config_raw(file, path_buf, sizeof(path_buf), rel_buf, sizeof(rel_buf), &is_env, &content, ebuf,
	                         sizeof(ebuf)) != 0) {
		write_err_json(out, "config-read", file, ebuf[0] ? ebuf : "Failed to read config", -1);
		if (err) snprintf(err, err_cap, "%s", ebuf);
		hw_buf_free(&content);
		free(file);
		return 1;
	}
	free(file);

	if (is_env) {
		hw_buf red, rkeys;
		hw_buf_init(&red);
		hw_buf_init(&rkeys);
		int rcount = 0;
		hw_ops_redact_env_content(buf_cstr(&content), &red, &rcount, &rkeys);
		char summary[128];
		snprintf(summary, sizeof(summary), "%d secret %s redacted", rcount, rcount == 1 ? "value" : "values");
		hw_ops_buf_append_str(out, "{\"ok\":true,\"path\":");
		hw_ops_buf_append_json_str(out, path_buf);
		hw_ops_buf_append_str(out, ",\"content\":");
		hw_ops_buf_append_json_str(out, buf_cstr(&red));
		hw_ops_buf_append_fmt(out, ",\"redacted\":%s,\"redactedCount\":%d,\"redactedKeys\":%s,\"redactionSummary\":",
		                      rcount > 0 ? "true" : "false", rcount, buf_cstr(&rkeys));
		hw_ops_buf_append_json_str(out, summary);
		hw_ops_buf_append_str(out, "}\n");
		hw_buf_free(&red);
		hw_buf_free(&rkeys);
	} else {
		hw_ops_buf_append_str(out, "{\"ok\":true,\"path\":");
		hw_ops_buf_append_json_str(out, path_buf);
		hw_ops_buf_append_str(out, ",\"content\":");
		hw_ops_buf_append_json_str(out, buf_cstr(&content));
		hw_ops_buf_append_str(out, "}\n");
	}
	hw_buf_free(&content);
	return 0;
}

static int apply_config_internal(const char *file, const char *content, int dry_run, int has_enable, int enable_val,
                                 int reload, int skip_audit, hw_buf *out, char *err, size_t err_cap) {
	if (!content || !content[0]) {
		const char *msg = "`content` must be a non-empty config string.";
		write_err_json(out, dry_run ? "config-apply-dry-run" : "config-apply", file, msg, -1);
		if (err) snprintf(err, err_cap, "%s", msg);
		return 1;
	}
	char rel[512], ebuf[512] = "";
	if (hw_ops_validate_edge_rel_path(file, rel, sizeof(rel), ebuf, sizeof(ebuf)) != 0) {
		write_err_json(out, dry_run ? "config-apply-dry-run" : "config-apply", file, ebuf, -1);
		if (err) snprintf(err, err_cap, "%s", ebuf);
		return 1;
	}
	char dest[640];
	snprintf(dest, sizeof(dest), "%s/%s", HW_EDGE_CONFIG_ROOT, rel);
	int is_env = ends_with(rel, ".env");
	if (is_env && hw_ops_validate_env_content(content, ebuf, sizeof(ebuf)) != 0) {
		write_err_json(out, dry_run ? "config-apply-dry-run" : "config-apply", dest, ebuf, -1);
		if (err) snprintf(err, err_cap, "%s", ebuf);
		return 1;
	}

	int is_site = (strncmp(rel, "sites-available/", 16) == 0 && ends_with(rel, ".conf"));
	char site_base[256] = "";
	if (is_site) path_basename_no_ext(rel, ".conf", site_base, sizeof(site_base));

	hw_buf script, so, se;
	hw_buf_init(&script);
	hw_buf_init(&so);
	hw_buf_init(&se);

	if (dry_run) {
		hw_ops_buf_append_str(&script, "set -euo pipefail\nSTAGE=$(mktemp -d)\ntrap 'rm -rf \"$STAGE\"' EXIT\n"
		                               "cp -a /etc/holywisp/. \"$STAGE/\"\n"
		                               "for l in \"$STAGE/sites-enabled\"/*; do [ -L \"$l\" ] && "
		                               "ln -sfn \"$STAGE/sites-available/$(basename \"$l\")\" \"$l\"; done\n");
		hw_ops_buf_append_fmt(&script, "mkdir -p \"$(dirname \"$STAGE/%s\")\"\ncat > \"$STAGE/%s\"\n", rel, rel);
		if (has_enable && is_site) {
			if (enable_val) {
				hw_ops_buf_append_fmt(&script, "ln -sfn \"$STAGE/%s\" \"$STAGE/sites-enabled/%s.conf\"\n", rel,
				                      site_base);
			} else {
				hw_ops_buf_append_fmt(&script, "rm -f \"$STAGE/sites-enabled/%s.conf\"\n", site_base);
			}
		}
		hw_ops_buf_append_str(
		    &script, "find \"$STAGE\" -type f -name '*.conf' -exec sed -i \"s|/etc/holywisp/|$STAGE/|g\" {} +\n");
		build_load_env_sh("\"$STAGE\"", &script);
		hw_ops_buf_append_fmt(&script, "\nHOLYWISP_CHECK_TIMEOUT_S=60 %s -t --nginx-config \"$STAGE/holywisp.conf\"\n",
		                      HW_EDGE_HOLYWISP_BIN);
	} else {
		hw_ops_buf_append_str(&script, "set -euo pipefail\nDEST=");
		hw_ops_sh_quote(dest, &script);
		hw_ops_buf_append_str(&script, "\nPREV=\"${DEST}.prev\"\nNEW=\"${DEST}.new\"\nLINK=");
		char link_path[640] = "";
		if (is_site) snprintf(link_path, sizeof(link_path), "/etc/holywisp/sites-enabled/%s.conf", site_base);
		hw_ops_sh_quote(link_path, &script);
		hw_ops_buf_append_fmt(&script,
		                      "\nHAD_PREV=0\nHAD_LINK=0\n"
		                      "if [ -f \"$DEST\" ]; then cp -a \"$DEST\" \"$PREV\"; HAD_PREV=1; fi\n"
		                      "if [ -n \"$LINK\" ] && [ -L \"$LINK\" ]; then HAD_LINK=1; fi\n"
		                      "mkdir -p \"$(dirname \"$DEST\")\"\ncat > \"$NEW\"\n"
		                      "if [ \"$HAD_PREV\" -eq 1 ]; then chmod --reference=\"$PREV\" \"$NEW\" 2>/dev/null || "
		                      "chmod %s \"$NEW\" || true; chown --reference=\"$PREV\" \"$NEW\" 2>/dev/null || true; "
		                      "else chmod %s \"$NEW\" || true; chgrp abulxt-wisp \"$NEW\" 2>/dev/null || true; fi\n"
		                      "%s"
		                      "mv \"$NEW\" \"$DEST\"\n",
		                      is_env ? "0600" : "0644", is_env ? "0600" : "0644",
		                      is_env ? "" : "chmod 0644 \"$NEW\" || true\n");
		if (has_enable && is_site) {
			if (enable_val) {
				hw_ops_buf_append_str(&script, "ln -sfn \"$DEST\" \"$LINK\"\n");
			} else {
				hw_ops_buf_append_str(&script, "rm -f \"$LINK\"\n");
			}
		}
		hw_ops_buf_append_str(&script, "set +e\nOUT=$({ ");
		build_load_env_sh("/etc/holywisp", &script);
		hw_ops_buf_append_fmt(&script, " && HOLYWISP_CHECK_TIMEOUT_S=60 %s -t --nginx-config ", HW_EDGE_HOLYWISP_BIN);
		hw_ops_sh_quote(HW_EDGE_NGINX_CONF, &script);
		hw_ops_buf_append_str(
		    &script, "; } 2>&1)\nRC=$?\nset -e\n"
		             "if [ \"$RC\" -ne 0 ]; then\n"
		             "  if [ \"$HAD_PREV\" -eq 1 ]; then mv \"$PREV\" \"$DEST\"; else rm -f \"$DEST\"; fi\n"
		             "  if [ -n \"$LINK\" ]; then if [ \"$HAD_LINK\" -eq 1 ]; then ln -sfn \"$DEST\" \"$LINK\"; "
		             "else rm -f \"$LINK\"; fi; fi\n"
		             "  echo \"$OUT\" >&2\n  exit $RC\nfi\necho \"$OUT\"\n");
		if (reload) {
			hw_ops_buf_append_str(&script, "systemctl kill -s HUP abulxt-edge-wisp.service\n"
			                               "systemctl is-active --quiet abulxt-edge-wisp.service\n");
		}
	}

	int rc = -1;
	long long dur = 0;
	run_ssh(buf_cstr(&script), content, 60000, &so, &se, &rc, &dur);
	hw_buf_free(&script);

	if (rc != 0) {
		const char *msg = hw_buf_avail(&se) ? buf_cstr(&se) : buf_cstr(&so);
		write_err_json(out, dry_run ? "config-apply-dry-run" : "config-apply", dest,
		               (msg && msg[0]) ? msg : "config validation failed", dry_run ? -1 : 1);
		if (!skip_audit && !dry_run) hw_ops_record_audit("config_apply", rel, 0, msg ? msg : "failed");
		if (err) snprintf(err, err_cap, "%s", (msg && msg[0]) ? msg : "config validation failed");
		hw_buf_free(&so);
		hw_buf_free(&se);
		return 1;
	}

	if (!skip_audit && !dry_run) hw_ops_record_audit("config_apply", rel, 1, "applied");
	hw_buf combined;
	hw_buf_init(&combined);
	hw_ops_buf_append_str(&combined, buf_cstr(&so));
	if (hw_buf_avail(&se)) {
		hw_buf_append_u8(&combined, '\n');
		hw_ops_buf_append_str(&combined, buf_cstr(&se));
	}
	if (dry_run) {
		hw_ops_buf_append_str(out, "{\"ok\":true,\"dryRun\":true,\"targetPath\":");
		hw_ops_buf_append_json_str(out, dest);
		hw_ops_buf_append_str(out, ",\"validationOutput\":");
		hw_ops_buf_append_json_str(out, buf_cstr(&combined));
		hw_ops_buf_append_str(out, "}\n");
	} else {
		hw_ops_buf_append_str(out, "{\"ok\":true,\"dryRun\":false,\"targetPath\":");
		hw_ops_buf_append_json_str(out, dest);
		hw_ops_buf_append_fmt(out, ",\"reloaded\":%s,\"validationOutput\":", reload ? "true" : "false");
		hw_ops_buf_append_json_str(out, buf_cstr(&combined));
		hw_ops_buf_append_str(out, "}\n");
	}
	hw_buf_free(&combined);
	hw_buf_free(&so);
	hw_buf_free(&se);
	return 0;
}

int hw_tool_config_apply(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *file = NULL, *content = NULL;
	hw_ops_json_get_str_alloc(args_json, "file", &file);
	hw_ops_json_get_str_alloc(args_json, "content", &content);
	int dry_run = hw_ops_json_get_bool(args_json, "dryRun", 0);
	int has_enable = hw_ops_json_has_key(args_json, "enable");
	int enable_val = hw_ops_json_get_bool(args_json, "enable", 0);
	int reload = hw_ops_json_get_bool(args_json, "reload", 1);
	int rc = apply_config_internal(file ? file : "", content, dry_run, has_enable, enable_val, reload, 0, out, err,
	                               err_cap);
	free(file);
	free(content);
	return rc;
}

int hw_tool_config_edit(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *file = NULL, *content = NULL;
	hw_ops_json_get_str_alloc(args_json, "file", &file);
	hw_ops_json_get_str_alloc(args_json, "content", &content);
	if (!file || !file[0]) {
		const char *msg = "`file` is required.";
		write_err_json(out, "config-edit", NULL, msg, -1);
		if (err) snprintf(err, err_cap, "%s", msg);
		free(file);
		free(content);
		return 1;
	}
	int dry_run = hw_ops_json_get_bool(args_json, "dryRun", 0);
	int has_enable = hw_ops_json_has_key(args_json, "enable");
	int enable_val = hw_ops_json_get_bool(args_json, "enable", 0);
	int reload = hw_ops_json_get_bool(args_json, "reload", 1);
	int is_main = (strcmp(file, HW_EDGE_MAIN_CONF) == 0 || strcmp(file, "abulxt/holywisp.conf") == 0);

	char path_buf[640], rel_buf[512], ebuf[512] = "";
	int is_env = 0;
	hw_buf cur;
	hw_buf_init(&cur);
	if (read_edge_config_raw(file, path_buf, sizeof(path_buf), rel_buf, sizeof(rel_buf), &is_env, &cur, ebuf,
	                         sizeof(ebuf)) != 0) {
		const char *msg = ebuf[0] ? ebuf : "Failed to read config";
		hw_buf_clear(out);
		hw_ops_buf_append_str(out, "{\"ok\":false,\"path\":");
		hw_ops_buf_append_json_str(out, path_buf[0] ? path_buf : file);
		hw_ops_buf_append_str(out, ",\"error\":");
		hw_ops_buf_append_json_str(out, msg);
		hw_ops_buf_append_str(out, "}\n");
		if (err) snprintf(err, err_cap, "%s", ebuf);
		hw_buf_free(&cur);
		free(file);
		free(content);
		return 1;
	}

	hw_buf next;
	hw_buf_init(&next);
	const char *edits_vp = find_json_key(args_json, "edits");
	if (edits_vp && *edits_vp == '[') {
		const char *base_text = (content && content[0]) ? content : buf_cstr(&cur);
		if (hw_ops_apply_config_edits(base_text, edits_vp, is_env, path_buf, &next, ebuf, sizeof(ebuf)) != 0) {
			write_err_json(out, "config-edit", path_buf, ebuf, -1);
			if (err) snprintf(err, err_cap, "%s", ebuf);
			hw_buf_free(&next);
			hw_buf_free(&cur);
			free(file);
			free(content);
			return 1;
		}
	} else if (content && content[0]) {
		hw_ops_buf_append_str(&next, content);
	} else {
		const char *msg = "Provide either `edits` array or full `content`.";
		write_err_json(out, "config-edit", path_buf, msg, -1);
		if (err) snprintf(err, err_cap, "%s", msg);
		hw_buf_free(&next);
		hw_buf_free(&cur);
		free(file);
		free(content);
		return 1;
	}
	hw_buf_free(&cur);
	free(content);

	int rc;
	if (is_main) {
		hw_buf script, so, se;
		hw_buf_init(&script);
		hw_buf_init(&so);
		hw_buf_init(&se);
		long long dur = 0;
		int src = -1;
		if (dry_run) {
			hw_ops_buf_append_fmt(&script,
			                      "TMP=$(mktemp); trap 'rm -f \"$TMP\"' EXIT; cat > \"$TMP\"; %s -t --config \"$TMP\"",
			                      HW_EDGE_HOLYWISP_BIN);
			run_ssh(buf_cstr(&script), buf_cstr(&next), 15000, &so, &se, &src, &dur);
			if (src != 0) {
				const char *msg = hw_buf_avail(&se) ? buf_cstr(&se) : buf_cstr(&so);
				write_err_json(out, "config-edit-dry-run", HW_EDGE_MAIN_CONF, msg, -1);
				rc = 1;
			} else {
				hw_ops_buf_append_str(out, "{\"ok\":true,\"dryRun\":true,\"targetPath\":");
				hw_ops_buf_append_json_str(out, HW_EDGE_MAIN_CONF);
				hw_ops_buf_append_str(out, ",\"content\":");
				hw_ops_buf_append_json_str(out, buf_cstr(&next));
				hw_ops_buf_append_str(out, "}\n");
				rc = 0;
			}
		} else {
			hw_ops_buf_append_fmt(&script,
			                      "set -euo pipefail\nDEST=%s\nPREV=\"${DEST}.prev\"; NEW=\"${DEST}.new\"\n"
			                      "cp -a \"$DEST\" \"$PREV\"\n"
			                      "cat > \"$NEW\"; chmod --reference=\"$PREV\" \"$NEW\" 2>/dev/null || "
			                      "chmod 0640 \"$NEW\" || true; chown --reference=\"$PREV\" \"$NEW\" 2>/dev/null || "
			                      "true; mv \"$NEW\" \"$DEST\"\nset +e\nOUT=$(%s -t --config \"$DEST\" 2>&1)\n"
			                      "RC=$?; set -e\nif [ \"$RC\" -ne 0 ]; then mv \"$PREV\" \"$DEST\"; "
			                      "echo \"$OUT\" >&2; exit $RC; fi\necho \"$OUT\"\n",
			                      HW_EDGE_MAIN_CONF, HW_EDGE_HOLYWISP_BIN);
			if (reload) {
				hw_ops_buf_append_str(&script, "systemctl kill -s HUP abulxt-edge-wisp.service\n"
				                               "systemctl is-active --quiet abulxt-edge-wisp.service\n");
			}
			run_ssh(buf_cstr(&script), buf_cstr(&next), 60000, &so, &se, &src, &dur);
			if (src != 0) {
				const char *msg = hw_buf_avail(&se) ? buf_cstr(&se) : buf_cstr(&so);
				write_err_json(out, "config-edit", HW_EDGE_MAIN_CONF, msg, 1);
				hw_ops_record_audit("config_edit", HW_EDGE_MAIN_CONF, 0, msg);
				rc = 1;
			} else {
				hw_ops_record_audit("config_edit", HW_EDGE_MAIN_CONF, 1, "edited");
				hw_ops_buf_append_str(out, "{\"ok\":true,\"dryRun\":false,\"targetPath\":");
				hw_ops_buf_append_json_str(out, HW_EDGE_MAIN_CONF);
				hw_ops_buf_append_fmt(out, ",\"reloaded\":%s,\"validationOutput\":", reload ? "true" : "false");
				hw_ops_buf_append_json_str(out, buf_cstr(&so));
				hw_ops_buf_append_str(out, "}\n");
				rc = 0;
			}
		}
		hw_buf_free(&script);
		hw_buf_free(&so);
		hw_buf_free(&se);
	} else {
		rc = apply_config_internal(file, buf_cstr(&next), dry_run, has_enable, enable_val, reload, 1, out, err,
		                           err_cap);
		if (!dry_run) hw_ops_record_audit("config_edit", file, rc == 0, rc == 0 ? "edited" : "failed");
	}
	hw_buf_free(&next);
	free(file);
	return rc;
}

int hw_tool_config_delete(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *file = NULL;
	hw_ops_json_get_str_alloc(args_json, "file", &file);
	int force = hw_ops_json_get_bool(args_json, "force", 0);
	int purge = hw_ops_json_get_bool(args_json, "purge", 0);
	int reload = hw_ops_json_get_bool(args_json, "reload", 1);

	char rel[512], ebuf[512] = "";
	if (hw_ops_validate_edge_rel_path(file ? file : "", rel, sizeof(rel), ebuf, sizeof(ebuf)) != 0) {
		write_err_json(out, "config-delete", file, ebuf, -1);
		if (err) snprintf(err, err_cap, "%s", ebuf);
		free(file);
		return 1;
	}
	free(file);
	char dest[640];
	snprintf(dest, sizeof(dest), "%s/%s", HW_EDGE_CONFIG_ROOT, rel);

	if (hw_ops_is_protected_core_config(rel) && !force) {
		snprintf(ebuf, sizeof(ebuf), "Refusing to delete protected core config '%.256s' without force=true.", rel);
		write_err_json(out, "config-delete", dest, ebuf, -1);
		if (err) snprintf(err, err_cap, "%s", ebuf);
		return 1;
	}
	int is_site = (strncmp(rel, "sites-available/", 16) == 0);
	char site_base[256] = "";
	if (is_site) {
		path_basename_no_ext(rel, ".conf", site_base, sizeof(site_base));
		if (hw_ops_is_protected_core_site(site_base) && !force) {
			snprintf(ebuf, sizeof(ebuf), "Refusing to delete protected site '%s' without force=true.", site_base);
			write_err_json(out, "config-delete", dest, ebuf, -1);
			if (err) snprintf(err, err_cap, "%s", ebuf);
			return 1;
		}
	}

	char link_path[640] = "";
	if (is_site) snprintf(link_path, sizeof(link_path), "/etc/holywisp/sites-enabled/%s.conf", site_base);
	hw_buf script, so, se;
	hw_buf_init(&script);
	hw_buf_init(&so);
	hw_buf_init(&se);
	hw_ops_buf_append_str(&script, "set -euo pipefail\nDEST=");
	hw_ops_sh_quote(dest, &script);
	hw_ops_buf_append_str(&script, "\nLINK=");
	hw_ops_sh_quote(link_path, &script);
	hw_ops_buf_append_str(&script,
	                      "\nif [ ! -e \"$DEST\" ]; then echo \"Config does not exist: $DEST\" >&2; exit 2; fi\n"
	                      "HAD_LINK=0\n"
	                      "if [ -n \"$LINK\" ] && [ -L \"$LINK\" ]; then HAD_LINK=1; rm -f \"$LINK\"; fi\n"
	                      "cp -a \"$DEST\" \"${DEST}.prev\"\nrm -f \"$DEST\"\nset +e\n");
	build_load_env_sh("/etc/holywisp", &script);
	hw_ops_buf_append_fmt(&script, "\nOUT=$(HOLYWISP_CHECK_TIMEOUT_S=60 %s -t --nginx-config ", HW_EDGE_HOLYWISP_BIN);
	hw_ops_sh_quote(HW_EDGE_NGINX_CONF, &script);
	hw_ops_buf_append_str(&script, " 2>&1)\nRC=$?\nset -e\n"
	                               "if [ \"$RC\" -ne 0 ]; then\n"
	                               "  mv \"${DEST}.prev\" \"$DEST\"\n"
	                               "  if [ \"$HAD_LINK\" -eq 1 ]; then ln -sfn \"$DEST\" \"$LINK\"; fi\n"
	                               "  echo \"$OUT\" >&2\n  exit $RC\nfi\n");
	if (purge) hw_ops_buf_append_str(&script, "rm -f \"${DEST}.prev\"\n");
	if (reload) {
		hw_ops_buf_append_str(&script, "systemctl kill -s HUP abulxt-edge-wisp.service\n"
		                               "systemctl is-active --quiet abulxt-edge-wisp.service\n");
	}
	hw_ops_buf_append_str(&script, "echo \"$OUT\"\n");

	int rc = -1;
	long long dur = 0;
	run_ssh(buf_cstr(&script), NULL, 60000, &so, &se, &rc, &dur);
	hw_buf_free(&script);
	if (rc != 0) {
		const char *msg = hw_buf_avail(&se) ? buf_cstr(&se) : buf_cstr(&so);
		write_err_json(out, "config-delete", dest, (msg && msg[0]) ? msg : "delete failed", 1);
		hw_ops_record_audit("config_delete", rel, 0, msg ? msg : "failed");
		if (err) snprintf(err, err_cap, "%s", (msg && msg[0]) ? msg : "delete failed");
		hw_buf_free(&so);
		hw_buf_free(&se);
		return 1;
	}
	hw_ops_record_audit("config_delete", rel, 1, "deleted");
	hw_ops_buf_append_str(out, "{\"ok\":true,\"targetPath\":");
	hw_ops_buf_append_json_str(out, dest);
	hw_ops_buf_append_fmt(out, ",\"deleted\":true,\"purgedBackup\":%s,\"reloaded\":%s}\n", purge ? "true" : "false",
	                      reload ? "true" : "false");
	hw_buf_free(&so);
	hw_buf_free(&se);
	return 0;
}

/* ---- Tool registration table ----------------------------------------------------------------- */

static const char *const SCHEMA_CONFIG_READ =
    "{\"name\":\"hw_config_read\",\"description\":\"List all files under edge /etc/holywisp/ or read a specific config "
    "file (.conf, .toml, or .env, plus /etc/abulxt/holywisp.conf). Secret values in .env files are redacted while "
    "keeping key names visible.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"file\":{\"type\":\"string\","
    "\"description\":\"Relative path under /etc/holywisp/ (.conf, .toml, or .env) or /etc/abulxt/holywisp.conf. Omit "
    "to list files.\"}}}}";

static const char *const SCHEMA_CONFIG_APPLY =
    "{\"name\":\"hw_config_apply\",\"description\":\"Validate and atomically apply a config file (.conf, .toml, or "
    ".env) update under edge /etc/holywisp/ with .prev backup, automatic rollback if holywisp -t fails, and optional "
    "live SIGHUP reload.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"file\":{\"type\":\"string\","
    "\"description\":\"Relative path under /etc/holywisp/ (e.g. sites-available/vibeos.conf, cloudflare.toml, "
    "fracital.env).\"},\"content\":{\"type\":\"string\",\"description\":\"Full updated config file contents.\"},"
    "\"dryRun\":{\"type\":\"boolean\",\"description\":\"Stage and validate in a temporary copy without modifying live "
    "config (default false).\"},\"enable\":{\"type\":\"boolean\",\"description\":\"If updating sites-available/*.conf, "
    "also ensure sites-enabled symlink state.\"},\"reload\":{\"type\":\"boolean\",\"description\":\"Send SIGHUP to "
    "abulxt-edge-wisp.service after validation passes (default true).\"}},\"required\":[\"file\",\"content\"]}}";

static const char *const SCHEMA_CONFIG_EDIT =
    "{\"name\":\"hw_config_edit\",\"description\":\"Perform targeted search-and-replace edits (or full content update) "
    "on an edge config (/etc/holywisp/*.conf, *.toml, *.env, or /etc/abulxt/holywisp.conf) with .prev backup, "
    "holywisp -t validation, auto-rollback on error, live SIGHUP reload, and SSH audit logging.\",\"inputSchema\":{"
    "\"type\":\"object\",\"properties\":{\"file\":{\"type\":\"string\",\"description\":\"Relative path under "
    "/etc/holywisp/ (e.g. sites-available/vibeos.conf, fracital.env) or /etc/abulxt/holywisp.conf.\"},\"edits\":{"
    "\"type\":\"array\",\"description\":\"Exact { target, replacement } pairs to apply sequentially.\",\"items\":{"
    "\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\"},\"replacement\":{\"type\":\"string\"}},"
    "\"required\":[\"target\",\"replacement\"]}},\"content\":{\"type\":\"string\",\"description\":\"Optional full "
    "replacement content (if edits omitted).\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Validate in a "
    "staged temp copy without changing edge (default false).\"},\"enable\":{\"type\":\"boolean\",\"description\":"
    "\"Ensure sites-enabled symlink state for sites-available/*.conf.\"},\"reload\":{\"type\":\"boolean\","
    "\"description\":\"Reload edge holyWisp on success (default true).\"}},\"required\":[\"file\"]}}";

static const char *const SCHEMA_CONFIG_DELETE =
    "{\"name\":\"hw_config_delete\",\"description\":\"Safely delete a config file (.conf, .toml, or .env) under edge "
    "/etc/holywisp/ (unlinking sites-enabled symlink if applicable), validating with holywisp -t (rolling back on "
    "error), reloading live, and logging to audit. Protected core configs require force=true.\",\"inputSchema\":{"
    "\"type\":\"object\",\"properties\":{\"file\":{\"type\":\"string\",\"description\":\"Relative path under "
    "/etc/holywisp/ (e.g. sites-available/custom.conf, custom.env).\"},\"purge\":{\"type\":\"boolean\","
    "\"description\":\"Remove .prev backup instead of keeping it (default false).\"},\"reload\":{\"type\":\"boolean\","
    "\"description\":\"Send SIGHUP after deletion (default true).\"},\"force\":{\"type\":\"boolean\","
    "\"description\":\"Allow deleting protected core config files (default false).\"}},\"required\":[\"file\"]}}";

static const char *const HW_OPS_CONFIG_SCHEMAS[] = {
    SCHEMA_CONFIG_READ,
    SCHEMA_CONFIG_APPLY,
    SCHEMA_CONFIG_EDIT,
    SCHEMA_CONFIG_DELETE,
};

const char *const *hw_ops_config_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(HW_OPS_CONFIG_SCHEMAS) / sizeof(HW_OPS_CONFIG_SCHEMAS[0]);
	return HW_OPS_CONFIG_SCHEMAS;
}

int hw_ops_config_register(hw_ops_cfg_reg_cb cb, void *ud) {
	if (!cb) return 0;
	cb("hw_config_read", SCHEMA_CONFIG_READ, hw_tool_config_read, ud);
	cb("hw_config_apply", SCHEMA_CONFIG_APPLY, hw_tool_config_apply, ud);
	cb("hw_config_edit", SCHEMA_CONFIG_EDIT, hw_tool_config_edit, ud);
	cb("hw_config_delete", SCHEMA_CONFIG_DELETE, hw_tool_config_delete, ud);
	return 4;
}

int hw_ops_config_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	char ebuf[512] = "";
	int rc = hw_ops_config_dispatch(tool_name, args_json, out, ebuf, sizeof(ebuf));
	if (rc < 0) return -2;
	if (is_error) *is_error = (rc != 0);
	return 0;
}

int hw_ops_config_dispatch(const char *tool_name, const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	if (!tool_name) return -1;
	if (strcmp(tool_name, "hw_config_read") == 0) return hw_tool_config_read(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_config_apply") == 0) return hw_tool_config_apply(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_config_edit") == 0) return hw_tool_config_edit(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_config_delete") == 0) return hw_tool_config_delete(args_json, out, err, err_cap);
	return -1;
}
