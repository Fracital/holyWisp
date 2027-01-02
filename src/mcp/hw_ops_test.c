/*
 * src/mcp/hw_ops_test.c - Pure C11 implementation of hw_diagnose_error, hw_build,
 * hw_test, hw_test_list, and hw_test_suite MCP tools.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_test.h"

#include "hw_ci.h"
#include "hw_ops_config.h"
#include "hw_ops_libs.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

extern char **environ;

// ---- Shared small helpers --------------------------------------------------------------------

static void buf_puts(hw_buf *b, const char *s) {
	if (!b || !s) return;
	(void)hw_buf_append(b, s, strlen(s));
}

static void buf_printf(hw_buf *b, const char *fmt, ...) {
	if (!b || !fmt) return;
	char stack[1024];
	va_list ap, ap2;
	va_start(ap, fmt);
	va_copy(ap2, ap);
	int n = vsnprintf(stack, sizeof(stack), fmt, ap);
	va_end(ap);
	if (n < 0) {
		va_end(ap2);
		return;
	}
	if ((size_t)n < sizeof(stack)) {
		(void)hw_buf_append(b, stack, (size_t)n);
		va_end(ap2);
		return;
	}
	char *heap = malloc((size_t)n + 1);
	if (heap) {
		vsnprintf(heap, (size_t)n + 1, fmt, ap2);
		(void)hw_buf_append(b, heap, (size_t)n);
		free(heap);
	}
	va_end(ap2);
}

static void buf_nul(hw_buf *b) {
	if (!b) return;
	if (hw_buf_reserve(b, 1) == 0) {
		b->data[b->len] = '\0';
	}
}

static const char DT_HEX_LOWER[] = "0123456789abcdef";

static const uint8_t DT_WS_LUT[256] = {
	[' '] = 1, ['\t'] = 1, ['\r'] = 1, ['\n'] = 1,
};

static const uint8_t DT_SAFE_ID_LUT[256] = {
	['-'] = 1, ['.'] = 1, ['_'] = 1,
	['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1,
	['5'] = 1, ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
	['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1,
	['F'] = 1, ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1,
	['K'] = 1, ['L'] = 1, ['M'] = 1, ['N'] = 1, ['O'] = 1,
	['P'] = 1, ['Q'] = 1, ['R'] = 1, ['S'] = 1, ['T'] = 1,
	['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1, ['Y'] = 1, ['Z'] = 1,
	['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1,
	['f'] = 1, ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1,
	['k'] = 1, ['l'] = 1, ['m'] = 1, ['n'] = 1, ['o'] = 1,
	['p'] = 1, ['q'] = 1, ['r'] = 1, ['s'] = 1, ['t'] = 1,
	['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1, ['y'] = 1, ['z'] = 1,
};

void hw_dt_buf_append_json_str(hw_buf *b, const char *s) {
	buf_puts(b, "\"");
	const unsigned char *p = (const unsigned char *)(s ? s : "");
	while (*p) {
		const unsigned char *run = p;
		while (*p >= 0x20 && *p != '"' && *p != '\\') p++;
		if (p > run) (void)hw_buf_append(b, run, (size_t)(p - run));
		if (!*p) break;
		unsigned char c = *p++;
		if (c == '"') {
			buf_puts(b, "\\\"");
		} else if (c == '\\') {
			buf_puts(b, "\\\\");
		} else if (c == '\n') {
			buf_puts(b, "\\n");
		} else if (c == '\r') {
			buf_puts(b, "\\r");
		} else if (c == '\t') {
			buf_puts(b, "\\t");
		} else if (c == '\b') {
			buf_puts(b, "\\b");
		} else if (c == '\f') {
			buf_puts(b, "\\f");
		} else {
			char esc[6] = {'\\', 'u', '0', '0', DT_HEX_LOWER[(c >> 4) & 0xf], DT_HEX_LOWER[c & 0xf]};
			(void)hw_buf_append(b, esc, sizeof(esc));
		}
	}
	buf_puts(b, "\"");
}

static const char *find_json_key(const char *json, const char *key) {
	if (!json || !key || !key[0]) return NULL;
	size_t klen = strlen(key);
	if (klen + 2 >= 128) return NULL;
	char pat[128];
	pat[0] = '"';
	memcpy(pat + 1, key, klen);
	pat[1 + klen] = '"';
	pat[2 + klen] = '\0';
	size_t pn = klen + 2;
	const char *p = json;
	while ((p = strstr(p, pat)) != NULL) {
		const char *after = p + pn;
		while (DT_WS_LUT[(unsigned char)*after]) after++;
		if (*after == ':') {
			after++;
			while (DT_WS_LUT[(unsigned char)*after]) after++;
			return after;
		}
		p += pn;
	}
	return NULL;
}

int hw_dt_json_get_str(const char *json, const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	const char *v = find_json_key(json, key);
	if (!v || *v != '"') return 0;
	v++;
	size_t o = 0;
	while (*v && *v != '"' && o + 1 < cap) {
		if (*v == '\\' && v[1] != '\0') {
			v++;
			if (*v == 'n')
				out[o++] = '\n';
			else if (*v == 'r')
				out[o++] = '\r';
			else if (*v == 't')
				out[o++] = '\t';
			else if (*v == 'b')
				out[o++] = '\b';
			else if (*v == 'f')
				out[o++] = '\f';
			else
				out[o++] = *v;
			v++;
		} else {
			out[o++] = *v++;
		}
	}
	out[o] = '\0';
	return 1;
}

int hw_dt_json_get_bool(const char *json, const char *key, int default_val) {
	const char *v = find_json_key(json, key);
	if (!v) return default_val;
	if (strncmp(v, "true", 4) == 0) return 1;
	if (strncmp(v, "false", 5) == 0) return 0;
	return default_val;
}

int64_t hw_dt_json_get_i64(const char *json, const char *key, int64_t default_val) {
	const char *v = find_json_key(json, key);
	if (!v) return default_val;
	char *end = NULL;
	errno = 0;
	long long n = strtoll(v, &end, 10);
	if (errno != 0 || end == v) return default_val;
	return (int64_t)n;
}

int hw_dt_is_safe_name(const char *s) {
	if (!s || !s[0]) return 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		unsigned char c = *p;
		if (!DT_SAFE_ID_LUT[c] && c != '/') return 0;
	}
	return 1;
}

int hw_dt_is_safe_id(const char *s) {
	if (!s || !s[0]) return 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (!DT_SAFE_ID_LUT[*p]) return 0;
	}
	return 1;
}

uint64_t hw_dt_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static int path_is_dir(const char *p) {
	struct stat st;
	return p && p[0] && stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static int path_is_regular(const char *p) {
	struct stat st;
	return p && p[0] && stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

// ---- Subprocess runner (direct execvp, no shell, bounded timeout) ----------------------------

static void set_nonblock(int fd) {
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int drain_fd(int fd, hw_buf *dst) {
	char tmp[4096];
	for (;;) {
		ssize_t n = read(fd, tmp, sizeof(tmp));
		if (n > 0) {
			if (dst) (void)hw_buf_append(dst, tmp, (size_t)n);
		} else if (n == 0) {
			return 0; // EOF
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			return 1; // would block
		} else if (errno == EINTR) {
			continue;
		} else {
			return 0;
		}
	}
}

int hw_dt_run_argv(const char *const *argv, const char *cwd, const char *const *extra_env, uint64_t timeout_ms,
                   hw_buf *out_stdout, hw_buf *out_stderr, int *exit_code_out, int *signal_out,
                   uint64_t *duration_ms_out) {
	if (out_stdout) hw_buf_clear(out_stdout);
	if (out_stderr) hw_buf_clear(out_stderr);
	if (exit_code_out) *exit_code_out = -1;
	if (signal_out) *signal_out = 0;
	if (duration_ms_out) *duration_ms_out = 0;
	if (!argv || !argv[0]) return -1;

	int out_pipe[2] = {-1, -1};
	int err_pipe[2] = {-1, -1};
	if (pipe(out_pipe) != 0) return -1;
	if (pipe(err_pipe) != 0) {
		close(out_pipe[0]);
		close(out_pipe[1]);
		return -1;
	}

	uint64_t t0 = hw_dt_now_ms();
	pid_t pid = fork();
	if (pid < 0) {
		close(out_pipe[0]);
		close(out_pipe[1]);
		close(err_pipe[0]);
		close(err_pipe[1]);
		return -1;
	}
	if (pid == 0) {
		(void)setsid();
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			(void)dup2(devnull, STDIN_FILENO);
			close(devnull);
		}
		(void)dup2(out_pipe[1], STDOUT_FILENO);
		(void)dup2(err_pipe[1], STDERR_FILENO);
		close(out_pipe[0]);
		close(out_pipe[1]);
		close(err_pipe[0]);
		close(err_pipe[1]);
		if (cwd && cwd[0]) {
			if (chdir(cwd) != 0) _exit(126);
		}
		if (extra_env) {
			for (size_t i = 0; extra_env[i]; i++) {
				const char *eq = strchr(extra_env[i], '=');
				if (eq && eq > extra_env[i]) {
					size_t klen = (size_t)(eq - extra_env[i]);
					char key[128];
					if (klen < sizeof(key)) {
						memcpy(key, extra_env[i], klen);
						key[klen] = '\0';
						(void)setenv(key, eq + 1, 1);
					}
				}
			}
		}
		execvp(argv[0], (char *const *)argv);
		_exit(127);
	}

	close(out_pipe[1]);
	close(err_pipe[1]);
	set_nonblock(out_pipe[0]);
	set_nonblock(err_pipe[0]);

	int out_open = 1, err_open = 1;
	int status = 0;
	int reaped = 0;
	int timed_out = 0;
	uint64_t limit_ms = timeout_ms > 0 ? timeout_ms : 60000ULL;

	while (out_open || err_open || !reaped) {
		if (!reaped) {
			pid_t wr = waitpid(pid, &status, WNOHANG);
			if (wr == pid) reaped = 1;
		}
		uint64_t elapsed = hw_dt_now_ms() - t0;
		if (!reaped && elapsed >= limit_ms && !timed_out) {
			timed_out = 1;
			(void)kill(-pid, SIGTERM);
			(void)kill(pid, SIGTERM);
		} else if (!reaped && timed_out && elapsed >= limit_ms + 1500ULL) {
			(void)kill(-pid, SIGKILL);
			(void)kill(pid, SIGKILL);
		}

		struct pollfd fds[2];
		nfds_t nfds = 0;
		if (out_open) {
			fds[nfds].fd = out_pipe[0];
			fds[nfds].events = POLLIN | POLLHUP | POLLERR;
			nfds++;
		}
		if (err_open) {
			fds[nfds].fd = err_pipe[0];
			fds[nfds].events = POLLIN | POLLHUP | POLLERR;
			nfds++;
		}
		if (nfds > 0) {
			(void)poll(fds, nfds, 25);
			if (out_open && drain_fd(out_pipe[0], out_stdout) == 0) {
				close(out_pipe[0]);
				out_open = 0;
			}
			if (err_open && drain_fd(err_pipe[0], out_stderr) == 0) {
				close(err_pipe[0]);
				err_open = 0;
			}
		} else if (!reaped) {
			struct timespec ts = {.tv_sec = 0, .tv_nsec = 20000000L};
			nanosleep(&ts, NULL);
		}
	}

	if (out_stdout) buf_nul(out_stdout);
	if (out_stderr) buf_nul(out_stderr);
	if (duration_ms_out) *duration_ms_out = hw_dt_now_ms() - t0;

	if (WIFEXITED(status)) {
		int code = WEXITSTATUS(status);
		if (exit_code_out) *exit_code_out = code;
		return timed_out ? -1 : code;
	}
	if (WIFSIGNALED(status)) {
		if (signal_out) *signal_out = WTERMSIG(status);
		return -1;
	}
	return -1;
}

// ---- Project registry (aligned with mcp/lib/registry.mjs) ------------------------------------

typedef struct project_def {
	const char *name;
	const char *aliases[4];
	const char *repo;
	const char *default_build_mode;
} project_def;

static const project_def g_projects[] = {
    {"holywisp", {"holyWisp", "wisp", NULL, NULL}, "/home/dev/src/holyWisp", "release"},
    {"powermouse", {"powerMouse", "stomp", "stomp-edge", "powermouse-edge"}, "/home/dev/src/powermouse", "default"},
    {"vibeos", {"vibeOS", NULL, NULL, NULL}, "/home/dev/src/vibeos", "default"},
    {"fracital", {"Fracital", NULL, NULL, NULL}, "/home/dev/src/fracital", "default"},
    {"cloaks-fracital", {"cloaks", NULL, NULL, NULL}, "/home/dev/src/cloaks-fracital", "default"},
    {"kewl", {"holywisp-kewl", "kewl-hw", NULL, NULL}, "/home/dev/src/kewl", "all"},
    {"holt", {NULL, NULL, NULL, NULL}, "/home/dev/src/holt", "so"},
    {"fg", {"flyinggorilla", "FlyingGorilla", NULL, NULL}, "/home/dev/src/FlyingGorilla", "so"},
    {"wispbaby", {"wisp.baby", NULL, NULL, NULL}, "/home/dev/src/wisp.baby", "web"},
    {"abstractv2", {"abstract", "abulxt", NULL, NULL}, "/home/dev/src/abstractv2", "spa"},
    {"ultraviolet", {"@sysce/ultraviolet", "UltravioletV4", "UltravioletV2", "uv"}, "/home/dev/src/Ultraviolet2",
     "default"},
    {"pm-cdn", {"pm", "npm-cdn", "pm.eli.gift"}, "/home/dev/src/holyWisp", "worker"},
};

static const project_def *find_project_def(const char *name_or_alias) {
	if (!name_or_alias || !name_or_alias[0]) return NULL;
	for (size_t i = 0; i < sizeof(g_projects) / sizeof(g_projects[0]); i++) {
		if (strcasecmp(g_projects[i].name, name_or_alias) == 0) return &g_projects[i];
		for (size_t a = 0; a < 4 && g_projects[i].aliases[a]; a++) {
			if (strcasecmp(g_projects[i].aliases[a], name_or_alias) == 0) return &g_projects[i];
		}
	}
	return NULL;
}

int hw_dt_resolve_project(const char *name_or_alias, const char **canon_name_out, const char **repo_path_out) {
	if (!name_or_alias || !name_or_alias[0]) return 0;
	const project_def *p = find_project_def(name_or_alias);
	if (p) {
		if (canon_name_out) *canon_name_out = p->name;
		if (repo_path_out) *repo_path_out = p->repo;
		return 1;
	}
	const hw_ci_repo *cr = hw_ci_find_repo(name_or_alias);
	if (cr) {
		if (canon_name_out) *canon_name_out = cr->slug;
		if (repo_path_out) *repo_path_out = cr->repo_path;
		return 1;
	}
	return 0;
}

// ---- Structured diagnostics parser (mirrors mcp/lib/diagnostics.mjs) -------------------------

typedef struct diag_item {
	char tool[24];
	char severity[16];
	char file[256];
	int has_line;
	int line;
	int has_col;
	int col;
	char code[64];
	char message[512];
} diag_item;

#define MAX_DIAGS 80

static const char *trim_left(const char *s) {
	while (*s == ' ' || *s == '\t') s++;
	return s;
}

static void trim_right(char *s) {
	size_t n = strlen(s);
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) {
		s[--n] = '\0';
	}
}

static int parse_digits_u(const char *s, int *out, const char **end_out) {
	if (!s || !isdigit((unsigned char)*s)) return 0;
	long val = 0;
	while (isdigit((unsigned char)*s)) {
		if (val < 100000000L) val = val * 10 + (*s - '0');
		s++;
	}
	*out = (int)val;
	if (end_out) *end_out = s;
	return 1;
}

static int split_lines(const char *text, char ***out_lines) {
	int cap = 64, cnt = 0;
	char **lines = malloc((size_t)cap * sizeof(char *));
	if (!lines) return 0;
	const char *p = text ? text : "";
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		if (len > 0 && p[len - 1] == '\r') len--;
		char *copy = malloc(len + 1);
		if (!copy) break;
		memcpy(copy, p, len);
		copy[len] = '\0';
		if (cnt == cap) {
			cap *= 2;
			char **nlines = realloc(lines, (size_t)cap * sizeof(char *));
			if (!nlines) {
				free(copy);
				break;
			}
			lines = nlines;
		}
		lines[cnt++] = copy;
		if (!nl) break;
		p = nl + 1;
	}
	*out_lines = lines;
	return cnt;
}

static void free_lines(char **lines, int cnt) {
	if (!lines) return;
	for (int i = 0; i < cnt; i++) free(lines[i]);
	free(lines);
}

static void append_tail_lines_json(hw_buf *out, const char *text, int max_lines) {
	char **lines = NULL;
	int cnt = split_lines(text, &lines);
	while (cnt > 0 && lines[cnt - 1][0] == '\0') {
		free(lines[--cnt]);
	}
	int start = cnt > max_lines ? cnt - max_lines : 0;
	buf_puts(out, "[");
	for (int i = start; i < cnt; i++) {
		if (i > start) buf_puts(out, ",");
		hw_dt_buf_append_json_str(out, lines[i]);
	}
	buf_puts(out, "]");
	free_lines(lines, cnt);
}

static int diag_exists(const diag_item *list, int count, const diag_item *cand) {
	for (int i = 0; i < count; i++) {
		if (strcmp(list[i].severity, cand->severity) == 0 && strcmp(list[i].file, cand->file) == 0 &&
		    list[i].line == cand->line && strcmp(list[i].code, cand->code) == 0 &&
		    strcmp(list[i].message, cand->message) == 0) {
			return 1;
		}
	}
	return 0;
}

static void push_diag(diag_item *list, int *count, int *total_errors, int *total_warnings, const diag_item *cand) {
	if (diag_exists(list, *count, cand)) return;
	if (strcmp(cand->severity, "error") == 0)
		(*total_errors)++;
	else if (strcmp(cand->severity, "warning") == 0)
		(*total_warnings)++;
	if (*count < MAX_DIAGS) {
		list[*count] = *cand;
		(*count)++;
	}
}

static int starts_with_ci(const char *s, const char *prefix) {
	size_t n = strlen(prefix);
	return strncasecmp(s, prefix, n) == 0;
}

static int match_tsc_paren(const char *line, diag_item *d) {
	// file(line,col): error|warning TS1234: msg
	const char *lp = strchr(line, '(');
	if (!lp || lp == line || isspace((unsigned char)line[0])) return 0;
	const char *p = lp + 1;
	int ln = 0, col = 0;
	if (!parse_digits_u(p, &ln, &p) || *p != ',') return 0;
	p++;
	if (!parse_digits_u(p, &col, &p) || *p != ')' || p[1] != ':') return 0;
	p = trim_left(p + 2);
	const char *sev = NULL;
	if (strncmp(p, "error ", 6) == 0) {
		sev = "error";
		p += 6;
	} else if (strncmp(p, "warning ", 8) == 0) {
		sev = "warning";
		p += 8;
	} else {
		return 0;
	}
	p = trim_left(p);
	if (p[0] != 'T' || p[1] != 'S' || !isdigit((unsigned char)p[2])) return 0;
	const char *code_start = p;
	p += 2;
	while (isdigit((unsigned char)*p)) p++;
	if (*p != ':') return 0;
	memset(d, 0, sizeof(*d));
	snprintf(d->tool, sizeof(d->tool), "tsc");
	snprintf(d->severity, sizeof(d->severity), "%s", sev);
	size_t flen = (size_t)(lp - line);
	if (flen >= sizeof(d->file)) flen = sizeof(d->file) - 1;
	memcpy(d->file, line, flen);
	d->file[flen] = '\0';
	trim_right(d->file);
	d->has_line = 1;
	d->line = ln;
	d->has_col = 1;
	d->col = col;
	size_t clen = (size_t)(p - code_start);
	if (clen >= sizeof(d->code)) clen = sizeof(d->code) - 1;
	memcpy(d->code, code_start, clen);
	d->code[clen] = '\0';
	snprintf(d->message, sizeof(d->message), "%s", trim_left(p + 1));
	trim_right(d->message);
	return 1;
}

static int match_tsc_colon(const char *line, diag_item *d) {
	// file:line:col - error|warning TS1234: msg
	if (!line[0] || isspace((unsigned char)line[0])) return 0;
	const char *dash = strstr(line, " - ");
	if (!dash) return 0;
	const char *p = trim_left(dash + 3);
	const char *sev = NULL;
	if (strncmp(p, "error ", 6) == 0) {
		sev = "error";
		p += 6;
	} else if (strncmp(p, "warning ", 8) == 0) {
		sev = "warning";
		p += 8;
	} else {
		return 0;
	}
	p = trim_left(p);
	if (p[0] != 'T' || p[1] != 'S' || !isdigit((unsigned char)p[2])) return 0;
	const char *code_start = p;
	p += 2;
	while (isdigit((unsigned char)*p)) p++;
	if (*p != ':') return 0;

	const char *c2 = dash;
	while (c2 > line && *c2 != ':') c2--;
	if (c2 == line) return 0;
	const char *c1 = c2 - 1;
	while (c1 > line && *c1 != ':') c1--;
	if (c1 == line) return 0;
	int ln = 0, col = 0;
	const char *tmp = c1 + 1;
	if (!parse_digits_u(tmp, &ln, &tmp) || tmp != c2) return 0;
	tmp = c2 + 1;
	if (!parse_digits_u(tmp, &col, &tmp) || tmp != dash) return 0;

	memset(d, 0, sizeof(*d));
	snprintf(d->tool, sizeof(d->tool), "tsc");
	snprintf(d->severity, sizeof(d->severity), "%s", sev);
	size_t flen = (size_t)(c1 - line);
	if (flen >= sizeof(d->file)) flen = sizeof(d->file) - 1;
	memcpy(d->file, line, flen);
	d->file[flen] = '\0';
	trim_right(d->file);
	d->has_line = 1;
	d->line = ln;
	d->has_col = 1;
	d->col = col;
	size_t clen = (size_t)(p - code_start);
	if (clen >= sizeof(d->code)) clen = sizeof(d->code) - 1;
	memcpy(d->code, code_start, clen);
	d->code[clen] = '\0';
	snprintf(d->message, sizeof(d->message), "%s", trim_left(p + 1));
	trim_right(d->message);
	return 1;
}

static int match_gcc(const char *line, diag_item *d) {
	// file:line:[col:] (fatal error|error|warning|note): msg
	if (!line[0] || isspace((unsigned char)line[0])) return 0;
	const char *kind = NULL;
	const char *sev = NULL;
	static const struct {
		const char *tok;
		const char *sev;
	} pats[] = {
	    {": fatal error: ", "error"},
	    {": error: ", "error"},
	    {": warning: ", "warning"},
	    {": note: ", "note"},
	};
	const char *hit = NULL;
	for (size_t i = 0; i < 4; i++) {
		const char *h = strstr(line, pats[i].tok);
		if (h && (!hit || h < hit)) {
			hit = h;
			kind = pats[i].tok;
			sev = pats[i].sev;
		}
	}
	if (!hit || hit == line) return 0;

	const char *msg = trim_left(hit + strlen(kind));
	// Walk backwards from hit to extract :line or :line:col
	const char *p = hit;
	int n1 = 0, n2 = 0;
	const char *c1 = p - 1;
	while (c1 > line && isdigit((unsigned char)*c1)) c1--;
	if (c1 <= line || *c1 != ':') return 0;
	const char *tmp = c1 + 1;
	if (!parse_digits_u(tmp, &n1, &tmp) || tmp != p) return 0;

	int has_col = 0, ln = n1, col = 0;
	const char *file_end = c1;
	const char *c0 = c1 - 1;
	while (c0 > line && isdigit((unsigned char)*c0)) c0--;
	if (c0 > line && *c0 == ':') {
		const char *t2 = c0 + 1;
		if (parse_digits_u(t2, &n2, &t2) && t2 == c1) {
			ln = n2;
			col = n1;
			has_col = 1;
			file_end = c0;
		}
	}
	if (file_end == line) return 0;

	memset(d, 0, sizeof(*d));
	snprintf(d->tool, sizeof(d->tool), "cc");
	snprintf(d->severity, sizeof(d->severity), "%s", sev);
	size_t flen = (size_t)(file_end - line);
	if (flen >= sizeof(d->file)) flen = sizeof(d->file) - 1;
	memcpy(d->file, line, flen);
	d->file[flen] = '\0';
	d->has_line = 1;
	d->line = ln;
	d->has_col = has_col;
	d->col = col;
	snprintf(d->message, sizeof(d->message), "%s", msg);
	trim_right(d->message);
	return 1;
}

static int match_rust_head(const char *line, char **lines, int idx, int total, diag_item *d) {
	const char *sev = NULL;
	const char *p = line;
	if (strncmp(p, "error", 5) == 0) {
		sev = "error";
		p += 5;
	} else if (strncmp(p, "warning", 7) == 0) {
		sev = "warning";
		p += 7;
	} else {
		return 0;
	}
	char code[32] = "";
	if (*p == '[') {
		p++;
		if (*p != 'E' || !isdigit((unsigned char)p[1])) return 0;
		size_t ci = 0;
		code[ci++] = *p++;
		while (isdigit((unsigned char)*p) && ci + 1 < sizeof(code)) code[ci++] = *p++;
		code[ci] = '\0';
		if (*p != ']') return 0;
		p++;
	}
	if (*p != ':' || (p[1] != ' ' && p[1] != '\t')) return 0;
	const char *msg = trim_left(p + 1);

	memset(d, 0, sizeof(*d));
	snprintf(d->tool, sizeof(d->tool), "cargo");
	snprintf(d->severity, sizeof(d->severity), "%s", sev);
	snprintf(d->code, sizeof(d->code), "%s", code);
	snprintf(d->message, sizeof(d->message), "%s", msg);
	trim_right(d->message);

	for (int j = idx + 1; j < total && j < idx + 5; j++) {
		const char *lp = trim_left(lines[j]);
		if (strncmp(lp, "-->", 3) == 0) {
			const char *fp = trim_left(lp + 3);
			const char *c1 = strrchr(fp, ':');
			if (c1 && c1 > fp) {
				int col = 0, ln = 0;
				const char *t = c1 + 1;
				if (parse_digits_u(t, &col, &t) && *trim_left(t) == '\0') {
					const char *c0 = c1 - 1;
					while (c0 > fp && *c0 != ':') c0--;
					const char *t2 = c0 + 1;
					if (c0 > fp && parse_digits_u(t2, &ln, &t2) && t2 == c1) {
						size_t flen = (size_t)(c0 - fp);
						if (flen >= sizeof(d->file)) flen = sizeof(d->file) - 1;
						memcpy(d->file, fp, flen);
						d->file[flen] = '\0';
						d->has_line = 1;
						d->line = ln;
						d->has_col = 1;
						d->col = col;
						break;
					}
				}
			}
		}
	}
	return 1;
}

static int match_cmake_err(const char *line, char **lines, int idx, int total, diag_item *d) {
	if (strncmp(line, "CMake Error", 11) != 0) return 0;
	const char *p = line + 11;
	memset(d, 0, sizeof(*d));
	snprintf(d->tool, sizeof(d->tool), "cmake");
	snprintf(d->severity, sizeof(d->severity), "error");
	if (strncmp(p, " at ", 4) == 0) {
		p += 4;
		const char *colon = strchr(p, ':');
		if (!colon) return 0;
		size_t flen = (size_t)(colon - p);
		if (flen >= sizeof(d->file)) flen = sizeof(d->file) - 1;
		memcpy(d->file, p, flen);
		d->file[flen] = '\0';
		p = colon + 1;
		int ln = 0;
		if (!parse_digits_u(p, &ln, &p)) return 0;
		d->has_line = 1;
		d->line = ln;
		p = trim_left(p);
		if (*p == '(') {
			const char *rp = strchr(p, ')');
			if (rp) {
				size_t clen = (size_t)(rp - (p + 1));
				if (clen >= sizeof(d->code)) clen = sizeof(d->code) - 1;
				memcpy(d->code, p + 1, clen);
				d->code[clen] = '\0';
				p = rp + 1;
			}
		}
	}
	if (*p != ':') return 0;
	const char *tail = trim_left(p + 1);
	const char *next = (idx + 1 < total) ? trim_left(lines[idx + 1]) : "";
	if (tail[0] && next[0])
		snprintf(d->message, sizeof(d->message), "%s %s", tail, next);
	else
		snprintf(d->message, sizeof(d->message), "%s", tail[0] ? tail : next);
	trim_right(d->message);
	return 1;
}

static int match_holywisp_cfg_refused(const char *line, diag_item *d) {
	const char *pfx = "holywisp: configuration refused: ";
	if (strncmp(line, pfx, strlen(pfx)) != 0) return 0;
	const char *p = line + strlen(pfx);
	const char *c1 = strchr(p, ':');
	if (!c1 || c1 == p) return 0;
	int ln = 0;
	const char *t = c1 + 1;
	if (!parse_digits_u(t, &ln, &t) || *t != ':') return 0;
	memset(d, 0, sizeof(*d));
	snprintf(d->tool, sizeof(d->tool), "holywisp-config");
	snprintf(d->severity, sizeof(d->severity), "error");
	size_t flen = (size_t)(c1 - p);
	if (flen >= sizeof(d->file)) flen = sizeof(d->file) - 1;
	memcpy(d->file, p, flen);
	d->file[flen] = '\0';
	d->has_line = 1;
	d->line = ln;
	snprintf(d->message, sizeof(d->message), "%s", trim_left(t + 1));
	trim_right(d->message);
	return 1;
}

static int match_holywisp_log(const char *line, diag_item *d) {
	// YYYY-MM-DDT... [error|warn] msg
	if (strlen(line) < 20 || !isdigit((unsigned char)line[0]) || line[4] != '-' || line[7] != '-' || line[10] != 'T')
		return 0;
	const char *sp = strchr(line, ' ');
	if (!sp) return 0;
	sp = trim_left(sp);
	const char *sev = NULL;
	const char *msg = NULL;
	if (strncmp(sp, "[error] ", 8) == 0) {
		sev = "error";
		msg = trim_left(sp + 8);
	} else if (strncmp(sp, "[warn] ", 7) == 0) {
		sev = "warning";
		msg = trim_left(sp + 7);
	} else {
		return 0;
	}
	memset(d, 0, sizeof(*d));
	snprintf(d->tool, sizeof(d->tool), "holywisp");
	snprintf(d->severity, sizeof(d->severity), "%s", sev);
	snprintf(d->message, sizeof(d->message), "%s", msg);
	trim_right(d->message);
	return 1;
}

static int match_vite_file(const char *line, char **lines, int idx, diag_item *d) {
	const char *p = trim_left(line);
	if (strncmp(p, "file:", 5) != 0) return 0;
	p = trim_left(p + 5);
	const char *c2 = strrchr(p, ':');
	if (!c2 || c2 <= p) return 0;
	int col = 0, ln = 0;
	const char *t = c2 + 1;
	if (!parse_digits_u(t, &col, &t) || *trim_left(t) != '\0') return 0;
	const char *c1 = c2 - 1;
	while (c1 > p && *c1 != ':') c1--;
	const char *t2 = c1 + 1;
	if (c1 <= p || !parse_digits_u(t2, &ln, &t2) || t2 != c2) return 0;

	memset(d, 0, sizeof(*d));
	snprintf(d->tool, sizeof(d->tool), "vite/rollup");
	snprintf(d->severity, sizeof(d->severity), "error");
	size_t flen = (size_t)(c1 - p);
	if (flen >= sizeof(d->file)) flen = sizeof(d->file) - 1;
	memcpy(d->file, p, flen);
	d->file[flen] = '\0';
	d->has_line = 1;
	d->line = ln;
	d->has_col = 1;
	d->col = col;
	snprintf(d->message, sizeof(d->message), "%s", idx > 0 ? trim_left(lines[idx - 1]) : "Build error");
	trim_right(d->message);
	return 1;
}

static int match_esbuild(const char *line, char **lines, int idx, int total, diag_item *d) {
	const char *p = trim_left(line);
	const char *sev = NULL;
	if (strncmp(p, "X [ERROR] ", 10) == 0) {
		sev = "error";
		p += 10;
	} else if (strncmp(p, "X [WARNING] ", 12) == 0) {
		sev = "warning";
		p += 12;
	} else if (strncmp(p, "\xe2\x96\xb2 [WARNING] ", 14) == 0) {
		sev = "warning";
		p += 14;
	} else if (strncmp(p, "\xe2\x96\xb2 [ERROR] ", 12) == 0) {
		sev = "error";
		p += 12;
	} else {
		return 0;
	}
	memset(d, 0, sizeof(*d));
	snprintf(d->tool, sizeof(d->tool), "esbuild/vite");
	snprintf(d->severity, sizeof(d->severity), "%s", sev);
	snprintf(d->message, sizeof(d->message), "%s", trim_left(p));
	trim_right(d->message);
	for (int j = idx + 1; j < total && j < idx + 6; j++) {
		const char *lp = trim_left(lines[j]);
		const char *c1 = strchr(lp, ':');
		if (!c1 || c1 == lp) continue;
		int ln = 0, col = 0;
		const char *t = c1 + 1;
		if (parse_digits_u(t, &ln, &t) && *t == ':' && parse_digits_u(t + 1, &col, &t) && *t == ':') {
			size_t flen = (size_t)(c1 - lp);
			if (flen >= sizeof(d->file)) flen = sizeof(d->file) - 1;
			memcpy(d->file, lp, flen);
			d->file[flen] = '\0';
			d->has_line = 1;
			d->line = ln;
			d->has_col = 1;
			d->col = col;
			break;
		}
	}
	return 1;
}

int hw_dt_parse_diagnostics_json(const char *raw_output, const char *category_hint, hw_buf *out) {
	if (!out) return -1;
	char **lines = NULL;
	int nlines = split_lines(raw_output ? raw_output : "", &lines);
	diag_item *diags = calloc(MAX_DIAGS, sizeof(diag_item));
	if (!diags) {
		free_lines(lines, nlines);
		return -1;
	}
	int dcount = 0, err_count = 0, warn_count = 0;

	for (int i = 0; i < nlines; i++) {
		const char *line = lines[i];
		const char *tl = trim_left(line);
		if (!tl[0]) continue;
		diag_item d;
		if (match_tsc_paren(line, &d) || match_tsc_colon(line, &d) || match_gcc(line, &d) ||
		    match_rust_head(line, lines, i, nlines, &d) || match_cmake_err(line, lines, i, nlines, &d) ||
		    match_esbuild(line, lines, i, nlines, &d) || match_vite_file(line, lines, i, &d) ||
		    match_holywisp_log(line, &d) || match_holywisp_cfg_refused(line, &d)) {
			push_diag(diags, &dcount, &err_count, &warn_count, &d);
			continue;
		}
		if (starts_with_ci(tl, "ssh:") || starts_with_ci(tl, "rsync:") || starts_with_ci(tl, "FATAL:") ||
		    starts_with_ci(tl, "Permission denied") || starts_with_ci(tl, "Host key verification failed") ||
		    starts_with_ci(tl, "Connection refused") || starts_with_ci(tl, "Connection timed out") ||
		    starts_with_ci(tl, "systemctl:") || (starts_with_ci(tl, "Job for ") && strstr(tl, "failed") != NULL)) {
			memset(&d, 0, sizeof(d));
			snprintf(d.tool, sizeof(d.tool), "deploy/ssh");
			snprintf(d.severity, sizeof(d.severity), "error");
			snprintf(d.message, sizeof(d.message), "%s", tl);
			trim_right(d.message);
			push_diag(diags, &dcount, &err_count, &warn_count, &d);
		}
	}

	const char *cat = (category_hint && category_hint[0]) ? category_hint : "unknown";
	if (strcmp(cat, "unknown") == 0) {
		for (int i = 0; i < dcount; i++) {
			if (strcmp(diags[i].tool, "tsc") == 0) {
				cat = "typecheck";
				break;
			}
			if (strcmp(diags[i].tool, "cc") == 0 || strcmp(diags[i].tool, "cargo") == 0 ||
			    strcmp(diags[i].tool, "cmake") == 0) {
				cat = "compile";
			} else if (strcmp(cat, "unknown") == 0 &&
			           (strcmp(diags[i].tool, "esbuild/vite") == 0 || strcmp(diags[i].tool, "vite/rollup") == 0)) {
				cat = "bundler";
			} else if (strcmp(cat, "unknown") == 0 && strcmp(diags[i].tool, "holywisp-config") == 0) {
				cat = "config";
			} else if (strcmp(cat, "unknown") == 0 && strcmp(diags[i].tool, "deploy/ssh") == 0) {
				cat = "deploy";
			}
		}
	}

	char summary[1024];
	if (err_count > 0) {
		const diag_item *first = NULL;
		for (int i = 0; i < dcount; i++) {
			if (strcmp(diags[i].severity, "error") == 0) {
				first = &diags[i];
				break;
			}
		}
		char loc[320] = "";
		if (first && first->file[0]) {
			if (first->has_line)
				snprintf(loc, sizeof(loc), "%s:%d: ", first->file, first->line);
			else
				snprintf(loc, sizeof(loc), "%s: ", first->file);
		}
		snprintf(summary, sizeof(summary), "%s error (%d error(s), %d warning(s)): %s%s", cat, err_count, warn_count,
		         loc, first ? first->message : "");
	} else if (warn_count > 0) {
		snprintf(summary, sizeof(summary), "%d warning(s), 0 parsed errors", warn_count);
	} else {
		// Last 3 non-empty lines joined with " | ".
		int end = nlines;
		while (end > 0 && lines[end - 1][0] == '\0') end--;
		int start = end > 3 ? end - 3 : 0;
		size_t off = 0;
		summary[0] = '\0';
		for (int i = start; i < end && off + 4 < sizeof(summary); i++) {
			if (i > start) off += (size_t)snprintf(summary + off, sizeof(summary) - off, " | ");
			off += (size_t)snprintf(summary + off, sizeof(summary) - off, "%s", lines[i]);
		}
		if (!summary[0]) snprintf(summary, sizeof(summary), "Command failed with no structured diagnostic lines.");
	}

	buf_puts(out, "{\"category\":");
	hw_dt_buf_append_json_str(out, cat);
	buf_puts(out, ",\"summary\":");
	hw_dt_buf_append_json_str(out, summary);
	buf_printf(out, ",\"errorCount\":%d,\"warningCount\":%d,\"diagnostics\":[", err_count, warn_count);
	for (int i = 0; i < dcount; i++) {
		if (i > 0) buf_puts(out, ",");
		buf_puts(out, "{\"tool\":");
		hw_dt_buf_append_json_str(out, diags[i].tool);
		buf_puts(out, ",\"severity\":");
		hw_dt_buf_append_json_str(out, diags[i].severity);
		buf_puts(out, ",\"file\":");
		if (diags[i].file[0])
			hw_dt_buf_append_json_str(out, diags[i].file);
		else
			buf_puts(out, "null");
		buf_puts(out, ",\"line\":");
		if (diags[i].has_line)
			buf_printf(out, "%d", diags[i].line);
		else
			buf_puts(out, "null");
		buf_puts(out, ",\"col\":");
		if (diags[i].has_col)
			buf_printf(out, "%d", diags[i].col);
		else
			buf_puts(out, "null");
		buf_puts(out, ",\"code\":");
		if (diags[i].code[0])
			hw_dt_buf_append_json_str(out, diags[i].code);
		else
			buf_puts(out, "null");
		buf_puts(out, ",\"message\":");
		hw_dt_buf_append_json_str(out, diags[i].message);
		buf_puts(out, "}");
	}
	buf_puts(out, "]}");
	buf_nul(out);

	free(diags);
	free_lines(lines, nlines);
	return 0;
}

int hw_ops_diagnose_error(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	if (!args_json || !out) {
		if (is_error) *is_error = 1;
		return -1;
	}
	// Allocate a generous buffer for raw output (logs can exceed 64 KiB).
	size_t cap = strlen(args_json) + 64;
	char *raw = malloc(cap);
	char cat[64] = "";
	if (!raw) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"out of memory\"}");
		buf_nul(out);
		return -1;
	}
	if (!hw_dt_json_get_str(args_json, "output", raw, cap)) {
		free(raw);
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Missing required argument: output\"}");
		buf_nul(out);
		return -1;
	}
	(void)hw_dt_json_get_str(args_json, "category", cat, sizeof(cat));
	int rc = hw_dt_parse_diagnostics_json(raw, cat[0] ? cat : NULL, out);
	free(raw);
	return rc;
}

// ---- Failure report helper -------------------------------------------------------------------

static void emit_failure_report(hw_buf *out, const char *stage, const char *cmd, int exit_code, int sig,
                                uint64_t duration_ms, const char *stdout_txt, const char *stderr_txt,
                                const char *category) {
	hw_buf combined;
	hw_buf_init(&combined);
	if (stderr_txt && stderr_txt[0]) {
		buf_puts(&combined, stderr_txt);
		if (stdout_txt && stdout_txt[0]) buf_puts(&combined, "\n");
	}
	if (stdout_txt && stdout_txt[0]) buf_puts(&combined, stdout_txt);
	buf_nul(&combined);

	hw_buf diag;
	hw_buf_init(&diag);
	(void)hw_dt_parse_diagnostics_json(combined.data ? (const char *)combined.data : "", category, &diag);

	buf_puts(out, "{\"ok\":false,\"stage\":");
	hw_dt_buf_append_json_str(out, stage ? stage : "command");
	buf_puts(out, ",\"command\":");
	hw_dt_buf_append_json_str(out, cmd ? cmd : "");
	buf_printf(out, ",\"exitCode\":%d,\"signal\":", exit_code);
	if (sig > 0)
		buf_printf(out, "%d", sig);
	else
		buf_puts(out, "null");
	buf_printf(out, ",\"durationMs\":%llu,", (unsigned long long)duration_ms);
	// Splice inner fields of parsed diagnostics object ({...}).
	if (diag.len >= 2 && diag.data[0] == '{' && diag.data[diag.len - 1] == '}') {
		(void)hw_buf_append(out, diag.data + 1, diag.len - 2);
		buf_puts(out, ",");
	}
	buf_puts(out, "\"stderrTail\":");
	append_tail_lines_json(out, stderr_txt ? stderr_txt : "", 40);
	buf_puts(out, ",\"stdoutTail\":");
	append_tail_lines_json(out, stdout_txt ? stdout_txt : "", 30);
	buf_puts(out, "}");
	buf_nul(out);

	hw_buf_free(&diag);
	hw_buf_free(&combined);
}

// ---- hw_build --------------------------------------------------------------------------------

static int count_warnings_in_text(const char *txt) {
	hw_buf d;
	hw_buf_init(&d);
	(void)hw_dt_parse_diagnostics_json(txt ? txt : "", NULL, &d);
	int w = (int)hw_dt_json_get_i64(d.data ? (const char *)d.data : "", "warningCount", 0);
	hw_buf_free(&d);
	return w;
}

extern int hw_ci_resolve_jobs(void);

static int resolve_build_cmd(const char *project, const char *mode, const char *root, const char *jobs_str,
                             char *shell_buf, size_t shell_cap, char *cwd_out, size_t cwd_cap, char *artifact_out,
                             size_t art_cap, char *cmd_str_out, size_t cmd_cap, const char **argv, size_t argv_cap,
                             char *err_out, size_t err_cap) {
	snprintf(cwd_out, cwd_cap, "%s", root);
	snprintf(artifact_out, art_cap, "%s", root);
	if (strcmp(project, "holywisp") == 0) {
		if (strcmp(mode, "release") == 0) {
			argv[0] = "cmake";
			argv[1] = "--build";
			argv[2] = "build/release";
			argv[3] = "--target";
			argv[4] = "holywisp";
			argv[5] = "-j";
			argv[6] = jobs_str;
			argv[7] = NULL;
			snprintf(artifact_out, art_cap, "%s/build/release/holywisp", root);
		} else if (strcmp(mode, "release-all") == 0) {
			argv[0] = "cmake";
			argv[1] = "--build";
			argv[2] = "build/release";
			argv[3] = "-j";
			argv[4] = jobs_str;
			argv[5] = NULL;
			snprintf(artifact_out, art_cap, "%s/build/release/holywisp", root);
		} else if (strcmp(mode, "debug") == 0) {
			argv[0] = "cmake";
			argv[1] = "--build";
			argv[2] = "build/debug";
			argv[3] = "--target";
			argv[4] = "holywisp";
			argv[5] = "-j";
			argv[6] = jobs_str;
			argv[7] = NULL;
			snprintf(artifact_out, art_cap, "%s/build/debug/holywisp", root);
		} else if (strcmp(mode, "configure") == 0) {
			argv[0] = "cmake";
			argv[1] = "--preset";
			argv[2] = "release";
			argv[3] = NULL;
			snprintf(artifact_out, art_cap, "%s/build/release", root);
		} else {
			snprintf(err_out, err_cap,
			         "No build mode '%s' for 'holywisp'. Available: release, release-all, debug, configure", mode);
			return -1;
		}
	} else if (strcmp(project, "powermouse") == 0 && strcmp(mode, "so") == 0) {
		snprintf(cwd_out, cwd_cap, "%s/rust/stomp-edge", root);
		argv[0] = "cargo";
		argv[1] = "build";
		argv[2] = "--release";
		argv[3] = NULL;
		snprintf(artifact_out, art_cap, "%s/rust/stomp-edge/target/release/libstomp_edge.so", root);
	} else if (strcmp(project, "holt") == 0 && strcmp(mode, "so") == 0) {
		argv[0] = "cmake";
		argv[1] = "--build";
		argv[2] = "build-c-release";
		argv[3] = "-j";
		argv[4] = jobs_str;
		argv[5] = NULL;
		snprintf(artifact_out, art_cap, "%s/build-c-release/libhw_holt.so", root);
	} else if (strcmp(project, "fg") == 0 && strcmp(mode, "so") == 0) {
		snprintf(shell_buf, shell_cap,
		         "[ -f server/build-c/CMakeCache.txt ] || cmake -S server -B server/build-c -DCMAKE_BUILD_TYPE=Release "
		         "-DFG_WERROR=ON && cmake --build server/build-c -j %s",
		         jobs_str);
		argv[0] = "bash";
		argv[1] = "-lc";
		argv[2] = shell_buf;
		argv[3] = NULL;
		snprintf(artifact_out, art_cap, "%s/server/build-c/libhw_flyinggorilla.so", root);
	} else if (strcmp(project, "kewl") == 0 && strcmp(mode, "so") == 0) {
		snprintf(shell_buf, shell_cap,
		         "cmake -S apps/holywisp-kewl -B apps/holywisp-kewl/build -G Ninja -DCMAKE_BUILD_TYPE=Release && "
		         "cmake --build apps/holywisp-kewl/build -j %s",
		         jobs_str);
		argv[0] = "bash";
		argv[1] = "-lc";
		argv[2] = shell_buf;
		argv[3] = NULL;
		snprintf(artifact_out, art_cap, "%s/apps/holywisp-kewl/build/libhw_kewl.so", root);
	} else if (strcmp(project, "vibeos") == 0 && strcmp(mode, "wasm") == 0) {
		argv[0] = "bash";
		argv[1] = "tooling/build-vibe-core-wasm.sh";
		argv[2] = NULL;
		snprintf(artifact_out, art_cap, "%s/public/vibedos-wasm", root);
	} else if (strcmp(project, "vibeos") == 0 && strcmp(mode, "snapshots") == 0) {
		argv[0] = "node";
		argv[1] = "tooling/build-snapshot-manifest.mjs";
		argv[2] = NULL;
		snprintf(artifact_out, art_cap, "%s/public/vibedos-states", root);
	} else if (strcmp(project, "vibeos") == 0 && strcmp(mode, "precompress") == 0) {
		argv[0] = "node";
		argv[1] = "tooling/precompress-dist.mjs";
		argv[2] = "dist";
		argv[3] = NULL;
		snprintf(artifact_out, art_cap, "%s/dist", root);
	} else if (strcmp(project, "vibeos") == 0 && strcmp(mode, "cli") == 0) {
		argv[0] = "sh";
		argv[1] = "-c";
		argv[2] =
		    "CARGO_TARGET_DIR=${CARGO_TARGET_DIR:-/home/dev/.cache/vibeos-cargo-target} cargo build --manifest-path rust/Cargo.toml --release -p vibe-box && node tooling/stage-vibebox-cli.mjs";
		argv[3] = NULL;
		snprintf(artifact_out, art_cap, "%s/public/vibebox", root);
	} else {
		snprintf(err_out, err_cap, "No native C11 build mode '%s' for '%s'.", mode, project);
		return -1;
	}
	(void)argv_cap;
	size_t off = 0;
	cmd_str_out[0] = '\0';
	for (size_t i = 0; argv[i] && off + 4 < cmd_cap; i++) {
		if (i > 0) off += (size_t)snprintf(cmd_str_out + off, cmd_cap - off, " ");
		off += (size_t)snprintf(cmd_str_out + off, cmd_cap - off, "%s", argv[i]);
	}
	return 0;
}

int hw_ops_build(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char project[128] = "", wt[512] = "", mode[64] = "", offload[128] = "";
	(void)hw_dt_json_get_str(args_json, "project", project, sizeof(project));
	(void)hw_dt_json_get_str(args_json, "worktreePath", wt, sizeof(wt));
	(void)hw_dt_json_get_str(args_json, "mode", mode, sizeof(mode));
	(void)hw_dt_json_get_str(args_json, "offloadHost", offload, sizeof(offload));

	const char *canon = NULL, *repo = NULL;
	if (!hw_dt_resolve_project(project[0] ? project : wt, &canon, &repo) && !wt[0]) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Provide a known `project` or explicit `worktreePath`.\"}");
		buf_nul(out);
		return -1;
	}
	if (!canon) canon = project[0] ? project : "custom";
	const char *root = wt[0] ? wt : repo;
	if (!root || !path_is_dir(root)) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":");
		char emsg[600];
		snprintf(emsg, sizeof(emsg), "Build root does not exist: %s", root ? root : "");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		return -1;
	}
	if (offload[0] && !hw_dt_is_safe_id(offload)) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Unsafe offloadHost\"}");
		buf_nul(out);
		return -1;
	}
	const project_def *pd = find_project_def(canon);
	const char *build_mode = mode[0] ? mode : (pd ? pd->default_build_mode : "default");

	char cwd[512], artifact[640], cmd_str[1024], shell_buf[512], jobs_str[16], err[256];
	snprintf(jobs_str, sizeof(jobs_str), "%d", hw_ci_resolve_jobs());
	const char *argv[12];
	if (resolve_build_cmd(canon, build_mode, root, jobs_str, shell_buf, sizeof(shell_buf), cwd, sizeof(cwd), artifact,
	                      sizeof(artifact), cmd_str, sizeof(cmd_str), argv, 12, err, sizeof(err)) != 0) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":");
		hw_dt_buf_append_json_str(out, err);
		buf_puts(out, "}");
		buf_nul(out);
		return -1;
	}

	hw_buf so, se;
	hw_buf_init(&so);
	hw_buf_init(&se);
	int exit_code = -1, sig = 0;
	uint64_t dur = 0;
	int rc = hw_dt_run_argv(argv, cwd, NULL, 600000ULL, &so, &se, &exit_code, &sig, &dur);
	if (rc != 0) {
		if (is_error) *is_error = 1;
		emit_failure_report(out, "build", cmd_str, exit_code, sig, dur, so.data ? (const char *)so.data : "",
		                    se.data ? (const char *)se.data : "", "compile");
		hw_buf_free(&so);
		hw_buf_free(&se);
		return -1;
	}

	hw_buf combined;
	hw_buf_init(&combined);
	if (so.len) (void)hw_buf_append(&combined, so.data, so.len);
	buf_puts(&combined, "\n");
	if (se.len) (void)hw_buf_append(&combined, se.data, se.len);
	buf_nul(&combined);
	int warnings = count_warnings_in_text(combined.data ? (const char *)combined.data : "");

	buf_puts(out, "{\"ok\":true,\"project\":");
	hw_dt_buf_append_json_str(out, canon);
	buf_puts(out, ",\"mode\":");
	hw_dt_buf_append_json_str(out, build_mode);
	buf_puts(out, ",\"cwd\":");
	hw_dt_buf_append_json_str(out, cwd);
	buf_puts(out, ",\"artifact\":");
	hw_dt_buf_append_json_str(out, artifact);
	buf_printf(out, ",\"durationMs\":%llu,\"parsedWarnings\":%d,\"stdoutTail\":", (unsigned long long)dur, warnings);
	append_tail_lines_json(out, so.data ? (const char *)so.data : "", 15);
	buf_puts(out, "}");
	buf_nul(out);

	hw_buf_free(&combined);
	hw_buf_free(&so);
	hw_buf_free(&se);
	return 0;
}

// ---- Test summary parsing --------------------------------------------------------------------

static void parse_test_summary(const char *runner, const char *stdout_txt, const char *stderr_txt, int *passed_out,
                               int *failed_out, int *skipped_out, hw_buf *failed_names_json) {
	int passed = 0, failed = 0, skipped = 0;
	int first_fail = 1;
	buf_puts(failed_names_json, "[");

	hw_buf comb;
	hw_buf_init(&comb);
	if (stdout_txt) buf_puts(&comb, stdout_txt);
	buf_puts(&comb, "\n");
	if (stderr_txt) buf_puts(&comb, stderr_txt);
	buf_nul(&comb);
	const char *txt = comb.data ? (const char *)comb.data : "";

	if (strcmp(runner, "ctest") == 0) {
		const char *p = strstr(txt, " tests passed,");
		if (p) {
			const char *f = strstr(p, " tests failed out of ");
			if (f) {
				const char *num_f = f;
				while (num_f > p && isdigit((unsigned char)num_f[-1])) num_f--;
				int tot = atoi(f + strlen(" tests failed out of "));
				failed = atoi(num_f);
				passed = tot > failed ? tot - failed : 0;
			}
		}
		char **lines = NULL;
		int n = split_lines(txt, &lines);
		for (int i = 0; i < n; i++) {
			const char *t = strstr(lines[i], "Test #");
			const char *bad = strstr(lines[i], "***Failed");
			if (t && bad) {
				const char *col = strchr(t, ':');
				if (col) {
					const char *nm = trim_left(col + 1);
					const char *end = nm;
					while (*end && !isspace((unsigned char)*end)) end++;
					char name[128];
					size_t len = (size_t)(end - nm);
					if (len >= sizeof(name)) len = sizeof(name) - 1;
					memcpy(name, nm, len);
					name[len] = '\0';
					if (!first_fail) buf_puts(failed_names_json, ",");
					first_fail = 0;
					hw_dt_buf_append_json_str(failed_names_json, name);
				}
			}
		}
		free_lines(lines, n);
	} else if (strcmp(runner, "cargo") == 0) {
		char **lines = NULL;
		int n = split_lines(txt, &lines);
		for (int i = 0; i < n; i++) {
			const char *tl = trim_left(lines[i]);
			if (strncmp(tl, "test result:", 12) == 0) {
				const char *dot = strstr(tl, ". ");
				if (dot) {
					const char *p = dot + 2;
					int pp = 0, ff = 0, ig = 0;
					if (parse_digits_u(p, &pp, &p)) passed += pp;
					const char *fp = strstr(tl, "passed; ");
					if (fp) {
						fp += 8;
						if (parse_digits_u(fp, &ff, &fp)) failed += ff;
					}
					const char *ip = strstr(tl, "failed; ");
					if (ip) {
						ip += 8;
						if (parse_digits_u(ip, &ig, &ip)) skipped += ig;
					}
				}
			} else if (strncmp(tl, "test ", 5) == 0 && strstr(tl, "... FAILED") != NULL) {
				const char *nm = tl + 5;
				const char *end = nm;
				while (*end && !isspace((unsigned char)*end)) end++;
				char name[128];
				size_t len = (size_t)(end - nm);
				if (len >= sizeof(name)) len = sizeof(name) - 1;
				memcpy(name, nm, len);
				name[len] = '\0';
				if (!first_fail) buf_puts(failed_names_json, ",");
				first_fail = 0;
				hw_dt_buf_append_json_str(failed_names_json, name);
			}
		}
		free_lines(lines, n);
	}

	buf_puts(failed_names_json, "]");
	hw_buf_free(&comb);
	*passed_out = passed;
	*failed_out = failed;
	*skipped_out = skipped;
}

// ---- hw_test_list ----------------------------------------------------------------------------

static void discover_one_project(const char *proj_name, const char *root, hw_buf *out) {
	buf_puts(out, "{\"project\":");
	hw_dt_buf_append_json_str(out, proj_name);
	buf_puts(out, ",\"repo\":");
	hw_dt_buf_append_json_str(out, root);
	buf_puts(out, ",\"suites\":[");
	int first = 1;

	static const char *const ctest_dirs[] = {"build/release", "build/debug", "build-c-release", "server/build-c"};
	for (size_t i = 0; i < 4; i++) {
		char marker[640];
		snprintf(marker, sizeof(marker), "%s/%s/CTestTestfile.cmake", root, ctest_dirs[i]);
		if (path_is_regular(marker)) {
			char sname[64], cmd[256];
			const char *slash = strrchr(ctest_dirs[i], '/');
			snprintf(sname, sizeof(sname), "ctest:%s", slash ? slash + 1 : ctest_dirs[i]);
			snprintf(cmd, sizeof(cmd), "ctest --test-dir %s --output-on-failure", ctest_dirs[i]);
			if (!first) buf_puts(out, ",");
			first = 0;
			buf_puts(out, "{\"name\":");
			hw_dt_buf_append_json_str(out, sname);
			buf_puts(out, ",\"runner\":\"ctest\",\"dir\":");
			hw_dt_buf_append_json_str(out, ctest_dirs[i]);
			buf_puts(out, ",\"command\":");
			hw_dt_buf_append_json_str(out, cmd);
			buf_puts(out, "}");
		}
	}

	static const char *const cargo_dirs[] = {".", "rust/stomp-edge", "rust"};
	for (size_t i = 0; i < 3; i++) {
		char manifest[640];
		if (strcmp(cargo_dirs[i], ".") == 0)
			snprintf(manifest, sizeof(manifest), "%s/Cargo.toml", root);
		else
			snprintf(manifest, sizeof(manifest), "%s/%s/Cargo.toml", root, cargo_dirs[i]);
		if (path_is_regular(manifest)) {
			char sname[64], rel[96], cmd[256];
			if (strcmp(cargo_dirs[i], ".") == 0) {
				snprintf(sname, sizeof(sname), "cargo");
				snprintf(rel, sizeof(rel), "Cargo.toml");
			} else {
				snprintf(sname, sizeof(sname), "cargo:%s", cargo_dirs[i]);
				snprintf(rel, sizeof(rel), "%s/Cargo.toml", cargo_dirs[i]);
			}
			snprintf(cmd, sizeof(cmd), "cargo test --manifest-path %s", rel);
			if (!first) buf_puts(out, ",");
			first = 0;
			buf_puts(out, "{\"name\":");
			hw_dt_buf_append_json_str(out, sname);
			buf_puts(out, ",\"runner\":\"cargo\",\"manifest\":");
			hw_dt_buf_append_json_str(out, rel);
			buf_puts(out, ",\"command\":");
			hw_dt_buf_append_json_str(out, cmd);
			buf_puts(out, "}");
		}
	}

	char mcp_test[640];
	snprintf(mcp_test, sizeof(mcp_test), "%s/mcp/test/server.test.mjs", root);
	if (path_is_regular(mcp_test)) {
		if (!first) buf_puts(out, ",");
		first = 0;
		buf_puts(out,
		         "{\"name\":\"mcp\",\"runner\":\"node-test\",\"command\":\"node --test mcp/test/server.test.mjs\"}");
	}

	// Check for test/suites/*.mjs browser suites.
	char bdir[640];
	snprintf(bdir, sizeof(bdir), "%s/test/suites", root);
	int bcount = 0;
	hw_buf bs_json;
	hw_buf_init(&bs_json);
	buf_puts(&bs_json, "[");
	if (path_is_dir(bdir)) {
		DIR *d = opendir(bdir);
		if (d) {
			struct dirent *de;
			while ((de = readdir(d)) != NULL) {
				size_t len = strlen(de->d_name);
				if (len > 4 && strcmp(de->d_name + len - 4, ".mjs") == 0) {
					char stem[128];
					size_t sl = len - 4;
					if (sl >= sizeof(stem)) sl = sizeof(stem) - 1;
					memcpy(stem, de->d_name, sl);
					stem[sl] = '\0';
					if (bcount > 0) buf_puts(&bs_json, ",");
					hw_dt_buf_append_json_str(&bs_json, stem);
					bcount++;
				}
			}
			closedir(d);
		}
	}
	buf_puts(&bs_json, "]");
	buf_nul(&bs_json);

	buf_puts(out, "]");
	if (bcount > 0) {
		buf_puts(out, ",\"browserSuites\":");
		buf_puts(out, (const char *)bs_json.data);
	}
	hw_buf_free(&bs_json);
	buf_puts(out, "}");
}

int hw_ops_test_list(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char project[128] = "", repo_path[512] = "";
	(void)hw_dt_json_get_str(args_json, "project", project, sizeof(project));
	(void)hw_dt_json_get_str(args_json, "repoPath", repo_path, sizeof(repo_path));

	buf_puts(out, "{\"ok\":true,\"namedSuites\":{");
	buf_puts(out, "\"quick\":[\"holywisp:core-c\",\"holywisp:mcp\",\"config:edge\",\"edge:smoke\"],");
	buf_puts(out, "\"core\":[\"holywisp:ctest-release\",\"holywisp:mcp\",\"config:edge\"],");
	buf_puts(out, "\"edge\":[\"config:edge\",\"edge:smoke\",\"edge:libs-health\",\"edge:anomalies\"],");
	buf_puts(out, "\"apps\":[\"powermouse:stomp-edge\",\"holt:ctest\",\"fg:ctest\"],");
	buf_puts(out, "\"web\":[\"fracital:test\",\"vibeos:check\"],");
	buf_puts(out, "\"mcp\":[\"holywisp:mcp\"],");
	buf_puts(
	    out,
	    "\"all\":[\"holywisp:ctest-release\",\"holywisp:mcp\",\"config:edge\",\"edge:smoke\",\"edge:libs-health\",\"powermouse:stomp-edge\",\"holt:ctest\",\"fg:ctest\",\"fracital:test\",\"vibeos:check\"]");
	buf_puts(
	    out,
	    "},\"backboneSuites\":[\"config-edge\",\"config-infra\",\"edge-smoke\",\"libs-health\",\"anomalies\"],\"projects\":[");

	int pcount = 0;
	if (project[0]) {
		const char *canon = NULL, *repo = NULL;
		if (hw_dt_resolve_project(project, &canon, &repo) && repo && path_is_dir(repo)) {
			discover_one_project(canon, repo, out);
			pcount++;
		}
	} else if (repo_path[0]) {
		if (path_is_dir(repo_path)) {
			const char *slash = strrchr(repo_path, '/');
			const char *name = (slash && slash[1]) ? slash + 1 : repo_path;
			discover_one_project(name, repo_path, out);
			pcount++;
		} else {
			if (is_error) *is_error = 1;
			hw_buf_clear(out);
			buf_puts(out, "{\"ok\":false,\"error\":");
			char emsg[600];
			snprintf(emsg, sizeof(emsg), "Repository directory does not exist: %s", repo_path);
			hw_dt_buf_append_json_str(out, emsg);
			buf_puts(out, "}");
			buf_nul(out);
			return -1;
		}
	} else {
		for (size_t i = 0; i < sizeof(g_projects) / sizeof(g_projects[0]); i++) {
			if (path_is_dir(g_projects[i].repo)) {
				if (pcount > 0) buf_puts(out, ",");
				discover_one_project(g_projects[i].name, g_projects[i].repo, out);
				pcount++;
			}
		}
	}
	buf_puts(out, "]}");
	buf_nul(out);
	return 0;
}

// ---- hw_test ---------------------------------------------------------------------------------

int hw_ops_test(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char project[128] = "", wt[512] = "", suite[128] = "default", filter[256] = "";
	(void)hw_dt_json_get_str(args_json, "project", project, sizeof(project));
	(void)hw_dt_json_get_str(args_json, "worktreePath", wt, sizeof(wt));
	(void)hw_dt_json_get_str(args_json, "suite", suite, sizeof(suite));
	(void)hw_dt_json_get_str(args_json, "filter", filter, sizeof(filter));
	if (!suite[0]) snprintf(suite, sizeof(suite), "default");

	uint64_t t0 = hw_dt_now_ms();

	if (strcmp(suite, "libs-health") == 0) {
		hw_buf lbuf;
		hw_buf_init(&lbuf);
		int lerr = 0;
		(void)hw_ops_libs_health("{\"checkEndpoints\":true}", &lbuf, &lerr);
		int count = (int)hw_dt_json_get_i64(lbuf.data ? (const char *)lbuf.data : "", "count", 0);
		int unhealthy = (int)hw_dt_json_get_i64(lbuf.data ? (const char *)lbuf.data : "", "unhealthyCount", 0);
		int ok = (!lerr && unhealthy == 0);
		if (!ok && is_error) *is_error = 1;
		char sum[128];
		snprintf(sum, sizeof(sum), "%d/%d edge .so libraries healthy", count - unhealthy, count);
		buf_printf(
		    out,
		    "{\"ok\":%s,\"project\":\"backbone\",\"suite\":\"libs-health\",\"runner\":\"libs-health\",\"durationMs\":%llu,\"passed\":%d,\"failed\":%d,\"skipped\":0,\"failedTests\":[],\"summary\":",
		    ok ? "true" : "false", (unsigned long long)(hw_dt_now_ms() - t0), count - unhealthy, unhealthy);
		hw_dt_buf_append_json_str(out, sum);
		buf_puts(out, "}");
		buf_nul(out);
		hw_buf_free(&lbuf);
		return ok ? 0 : -1;
	}

	if (strcmp(suite, "config-edge") == 0) {
		const char *argv[] = {
		    "ssh", hw_ops_edge_host(),
		    "HOLYWISP_CHECK_TIMEOUT_S=60 /usr/local/bin/holywisp --check-config -c /etc/holywisp/holywisp.conf",
		    NULL};
		hw_buf so, se;
		hw_buf_init(&so);
		hw_buf_init(&se);
		int ec = -1, sig = 0;
		uint64_t dur = 0;
		int rc = hw_dt_run_argv(argv, NULL, NULL, 60000ULL, &so, &se, &ec, &sig, &dur);
		int ok = (rc == 0);
		if (!ok && is_error) *is_error = 1;
		buf_printf(
		    out,
		    "{\"ok\":%s,\"project\":\"backbone\",\"suite\":\"config-edge\",\"runner\":\"holywisp -t\",\"durationMs\":%llu,\"passed\":%d,\"failed\":%d,\"skipped\":0,\"stdoutTail\":",
		    ok ? "true" : "false", (unsigned long long)dur, ok ? 1 : 0, ok ? 0 : 1);
		append_tail_lines_json(out, so.data ? (const char *)so.data : "", 10);
		buf_puts(out, "}");
		buf_nul(out);
		hw_buf_free(&so);
		hw_buf_free(&se);
		return ok ? 0 : -1;
	}

	if (strcmp(suite, "config-infra") == 0 || strcmp(suite, "edge-smoke") == 0 || strcmp(suite, "anomalies") == 0) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"project\":\"backbone\",\"suite\":");
		hw_dt_buf_append_json_str(out, suite);
		buf_puts(out, ",\"error\":\"Backbone suite is handled by edge/anomalies module\"}");
		buf_nul(out);
		return -1;
	}

	const char *canon = NULL, *repo = NULL;
	if (!hw_dt_resolve_project(project[0] ? project : wt, &canon, &repo) && !wt[0]) {
		if (is_error) *is_error = 1;
		buf_puts(
		    out,
		    "{\"ok\":false,\"error\":\"Provide a known `project`, `worktreePath`, or backbone suite (config-edge, config-infra, edge-smoke, libs-health, anomalies).\"}");
		buf_nul(out);
		return -1;
	}
	if (!canon) canon = project[0] ? project : "custom";
	const char *root = wt[0] ? wt : repo;
	if (!root || !path_is_dir(root)) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Test root directory does not exist\"}");
		buf_nul(out);
		return -1;
	}

	const char *runner = "ctest";
	const char *argv[16];
	size_t argc = 0;
	char test_dir[640];
	char manifest[640];
	char script_path[640];
	char ctest_jobs[16];

	if (strcmp(suite, "ctest") == 0 || strncmp(suite, "ctest:", 6) == 0 ||
	    (strcmp(canon, "holywisp") == 0 &&
	     (strcmp(suite, "default") == 0 || strcmp(suite, "fast") == 0 || strcmp(suite, "debug") == 0))) {
		runner = "ctest";
		const char *sub = "build/release";
		if (strncmp(suite, "ctest:", 6) == 0) {
			sub = suite + 6;
		} else if (strcmp(suite, "debug") == 0) {
			sub = "build/debug";
		}
		snprintf(test_dir, sizeof(test_dir), "%s/%s", root, sub);
		argv[argc++] = "ctest";
		argv[argc++] = "--test-dir";
		argv[argc++] = test_dir;
		argv[argc++] = "--output-on-failure";
		if (strcmp(canon, "holywisp") == 0 && strcmp(suite, "fast") == 0) {
			argv[argc++] = "-E";
			argv[argc++] = "^(test_e2e|test_e2e_wt|test_flow|test_dns|test_abuse|test_udp_warp)$";
		}
		if (filter[0]) {
			argv[argc++] = "-R";
			argv[argc++] = filter;
		}
		snprintf(ctest_jobs, sizeof(ctest_jobs), "%d", hw_ci_resolve_jobs());
		argv[argc++] = "-j";
		argv[argc++] = ctest_jobs;
		argv[argc] = NULL;
	} else if (strcmp(suite, "so") == 0 && strcmp(canon, "powermouse") == 0) {
		runner = "cargo";
		snprintf(manifest, sizeof(manifest), "%s/rust/stomp-edge/Cargo.toml", root);
		argv[argc++] = "cargo";
		argv[argc++] = "test";
		argv[argc++] = "--manifest-path";
		argv[argc++] = manifest;
		if (filter[0]) argv[argc++] = filter;
		argv[argc] = NULL;
	} else if (strcmp(suite, "cargo") == 0 || strncmp(suite, "cargo:", 6) == 0) {
		runner = "cargo";
		const char *sub = strcmp(suite, "cargo") == 0 ? "." : suite + 6;
		if (strcmp(sub, ".") == 0)
			snprintf(manifest, sizeof(manifest), "%s/Cargo.toml", root);
		else
			snprintf(manifest, sizeof(manifest), "%s/%s/Cargo.toml", root, sub);
		argv[argc++] = "cargo";
		argv[argc++] = "test";
		argv[argc++] = "--manifest-path";
		argv[argc++] = manifest;
		if (filter[0]) argv[argc++] = filter;
		argv[argc] = NULL;
	} else if (strcmp(suite, "mcp") == 0) {
		runner = "node-test";
		snprintf(script_path, sizeof(script_path), "%s/mcp/test/server.test.mjs", root);
		argv[argc++] = "node";
		if (filter[0]) {
			argv[argc++] = "--test-name-pattern";
			argv[argc++] = filter;
		}
		argv[argc++] = "--test";
		argv[argc++] = script_path;
		argv[argc] = NULL;
	} else if (strcmp(canon, "holt") == 0 && strcmp(suite, "default") == 0) {
		runner = "ctest";
		snprintf(test_dir, sizeof(test_dir), "%s/build-c-release", root);
		argv[argc++] = "ctest";
		argv[argc++] = "--test-dir";
		argv[argc++] = test_dir;
		argv[argc++] = "--output-on-failure";
		if (filter[0]) {
			argv[argc++] = "-R";
			argv[argc++] = filter;
		}
		argv[argc] = NULL;
	} else if (strcmp(canon, "fg") == 0 && strcmp(suite, "default") == 0) {
		runner = "ctest";
		snprintf(test_dir, sizeof(test_dir), "%s/server/build-c", root);
		argv[argc++] = "ctest";
		argv[argc++] = "--test-dir";
		argv[argc++] = test_dir;
		argv[argc++] = "--output-on-failure";
		if (filter[0]) {
			argv[argc++] = "-R";
			argv[argc++] = filter;
		}
		argv[argc] = NULL;
	} else {
		if (is_error) *is_error = 1;
		char emsg[256];
		snprintf(emsg, sizeof(emsg), "No test suite '%s' found for '%s'. Use hw_test_list to inspect available suites.",
		         suite, canon);
		buf_puts(out, "{\"ok\":false,\"error\":");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		return -1;
	}

	hw_buf so, se, fnames;
	hw_buf_init(&so);
	hw_buf_init(&se);
	hw_buf_init(&fnames);
	int ec = -1, sig = 0;
	uint64_t dur = 0;
	int rc = hw_dt_run_argv(argv, root, NULL, 600000ULL, &so, &se, &ec, &sig, &dur);
	int passed = 0, failed = 0, skipped = 0;
	parse_test_summary(runner, so.data ? (const char *)so.data : "", se.data ? (const char *)se.data : "", &passed,
	                   &failed, &skipped, &fnames);
	buf_nul(&fnames);

	if (rc != 0) {
		if (is_error) *is_error = 1;
		char cmd_str[1024] = "";
		size_t off = 0;
		for (size_t i = 0; argv[i] && off + 4 < sizeof(cmd_str); i++) {
			if (i > 0) off += (size_t)snprintf(cmd_str + off, sizeof(cmd_str) - off, " ");
			off += (size_t)snprintf(cmd_str + off, sizeof(cmd_str) - off, "%s", argv[i]);
		}
		emit_failure_report(out, "test", cmd_str, ec, sig, dur, so.data ? (const char *)so.data : "",
		                    se.data ? (const char *)se.data : "", "test");
		hw_buf_free(&so);
		hw_buf_free(&se);
		hw_buf_free(&fnames);
		return -1;
	}

	char sum[128];
	snprintf(sum, sizeof(sum), "%d passed in %llums", passed > 0 ? passed : 1, (unsigned long long)dur);
	buf_puts(out, "{\"ok\":true,\"project\":");
	hw_dt_buf_append_json_str(out, canon);
	buf_puts(out, ",\"suite\":");
	hw_dt_buf_append_json_str(out, suite);
	buf_puts(out, ",\"runner\":");
	hw_dt_buf_append_json_str(out, runner);
	buf_puts(out, ",\"worktreePath\":");
	hw_dt_buf_append_json_str(out, root);
	buf_printf(out, ",\"durationMs\":%llu,\"passed\":%d,\"failed\":%d,\"skipped\":%d,\"failedTests\":%s,\"summary\":",
	           (unsigned long long)dur, passed > 0 ? passed : 1, failed, skipped,
	           fnames.data ? (const char *)fnames.data : "[]");
	hw_dt_buf_append_json_str(out, sum);
	buf_puts(out, ",\"stdoutTail\":");
	append_tail_lines_json(out, so.data ? (const char *)so.data : "", 20);
	buf_puts(out, "}");
	buf_nul(out);

	hw_buf_free(&so);
	hw_buf_free(&se);
	hw_buf_free(&fnames);
	return 0;
}

// ---- hw_test_suite ---------------------------------------------------------------------------

typedef struct suite_item {
	const char *project;
	const char *suite;
	const char *filter;
	const char *label;
} suite_item;

static const suite_item g_suite_quick[] = {
    {"holywisp", "default", "test_log|test_config|test_nginx_conf|test_app_framework", "holywisp:core-c"},
    {NULL, "libs-health", NULL, "edge:libs-health"},
};
static const suite_item g_suite_core[] = {
    {"holywisp", "default", NULL, "holywisp:ctest-release"},
    {NULL, "config-edge", NULL, "config:edge"},
};
static const suite_item g_suite_apps[] = {
    {"powermouse", "so", NULL, "powermouse:stomp-edge"},
    {"holt", "default", NULL, "holt:ctest"},
    {"fg", "default", NULL, "fg:ctest"},
};
static const suite_item g_suite_edge[] = {
    {NULL, "config-edge", NULL, "config:edge"},
    {NULL, "libs-health", NULL, "edge:libs-health"},
};

typedef struct suite_worker_ctx {
	const suite_item *plan;
	size_t count;
	size_t next_idx;
	int fail_fast;
	int aborted;
	pthread_mutex_t mu;
	hw_buf *results;
	int *oks;
	int *passed_counts;
} suite_worker_ctx;

static void *suite_worker_fn(void *arg) {
	suite_worker_ctx *ctx = (suite_worker_ctx *)arg;
	for (;;) {
		pthread_mutex_lock(&ctx->mu);
		if (ctx->aborted || ctx->next_idx >= ctx->count) {
			pthread_mutex_unlock(&ctx->mu);
			return NULL;
		}
		size_t idx = ctx->next_idx++;
		pthread_mutex_unlock(&ctx->mu);

		const suite_item *it = &ctx->plan[idx];
		hw_buf args;
		hw_buf_init(&args);
		buf_puts(&args, "{");
		int first = 1;
		if (it->project) {
			buf_puts(&args, "\"project\":");
			hw_dt_buf_append_json_str(&args, it->project);
			first = 0;
		}
		if (it->suite) {
			if (!first) buf_puts(&args, ",");
			buf_puts(&args, "\"suite\":");
			hw_dt_buf_append_json_str(&args, it->suite);
			first = 0;
		}
		if (it->filter) {
			if (!first) buf_puts(&args, ",");
			buf_puts(&args, "\"filter\":");
			hw_dt_buf_append_json_str(&args, it->filter);
		}
		buf_puts(&args, "}");
		buf_nul(&args);

		int err = 0;
		int rc = hw_ops_test((const char *)args.data, &ctx->results[idx], &err);
		hw_buf_free(&args);
		int ok = (rc == 0 && !err);
		ctx->oks[idx] = ok;
		ctx->passed_counts[idx] = (int)hw_dt_json_get_i64(
		    ctx->results[idx].data ? (const char *)ctx->results[idx].data : "", "passed", 0);
		if (ctx->fail_fast && !ok) {
			pthread_mutex_lock(&ctx->mu);
			ctx->aborted = 1;
			pthread_mutex_unlock(&ctx->mu);
		}
	}
}

int hw_ops_test_suite(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char suite[64] = "quick";
	(void)hw_dt_json_get_str(args_json, "suite", suite, sizeof(suite));
	if (!suite[0]) snprintf(suite, sizeof(suite), "quick");
	int conc = (int)hw_dt_json_get_i64(args_json, "concurrency", 2);
	if (conc < 1) conc = 1;
	if (conc > 3) conc = 3;
	int fail_fast = hw_dt_json_get_bool(args_json, "failFast", 0);

	const suite_item *plan = NULL;
	size_t count = 0;
	suite_item single_item = {0};

	if (strcmp(suite, "quick") == 0) {
		plan = g_suite_quick;
		count = sizeof(g_suite_quick) / sizeof(g_suite_quick[0]);
	} else if (strcmp(suite, "core") == 0) {
		plan = g_suite_core;
		count = sizeof(g_suite_core) / sizeof(g_suite_core[0]);
	} else if (strcmp(suite, "apps") == 0) {
		plan = g_suite_apps;
		count = sizeof(g_suite_apps) / sizeof(g_suite_apps[0]);
	} else if (strcmp(suite, "edge") == 0) {
		plan = g_suite_edge;
		count = sizeof(g_suite_edge) / sizeof(g_suite_edge[0]);
	} else if (strcmp(suite, "libs-health") == 0 || strcmp(suite, "config-edge") == 0) {
		single_item.suite = suite;
		single_item.label = suite;
		plan = &single_item;
		count = 1;
	} else {
		const char *canon = NULL, *repo = NULL;
		if (hw_dt_resolve_project(suite, &canon, &repo)) {
			single_item.project = canon;
			single_item.suite = "default";
			single_item.label = canon;
			plan = &single_item;
			count = 1;
		} else {
			if (is_error) *is_error = 1;
			char emsg[256];
			snprintf(emsg, sizeof(emsg), "Unknown test suite or project '%s'. Try: quick, core, edge, apps.", suite);
			buf_puts(out, "{\"ok\":false,\"error\":");
			hw_dt_buf_append_json_str(out, emsg);
			buf_puts(out, "}");
			buf_nul(out);
			return -1;
		}
	}

	uint64_t t0 = hw_dt_now_ms();
	hw_buf *results = calloc(count, sizeof(hw_buf));
	int *oks = calloc(count, sizeof(int));
	int *passed_counts = calloc(count, sizeof(int));
	if (!results || !oks || !passed_counts) {
		free(results);
		free(oks);
		free(passed_counts);
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"out of memory\"}");
		buf_nul(out);
		return -1;
	}
	for (size_t i = 0; i < count; i++) hw_buf_init(&results[i]);

	suite_worker_ctx ctx;
	memset(&ctx, 0, sizeof(ctx));
	ctx.plan = plan;
	ctx.count = count;
	ctx.fail_fast = fail_fast;
	ctx.results = results;
	ctx.oks = oks;
	ctx.passed_counts = passed_counts;
	pthread_mutex_init(&ctx.mu, NULL);

	size_t nworkers = (size_t)conc < count ? (size_t)conc : count;
	pthread_t threads[3];
	for (size_t i = 0; i < nworkers; i++) {
		(void)pthread_create(&threads[i], NULL, suite_worker_fn, &ctx);
	}
	for (size_t i = 0; i < nworkers; i++) {
		(void)pthread_join(threads[i], NULL);
	}
	pthread_mutex_destroy(&ctx.mu);

	int run_cnt = 0, pass_cnt = 0, fail_cnt = 0, total_cases = 0;
	for (size_t i = 0; i < count; i++) {
		if (results[i].len == 0) continue;
		run_cnt++;
		if (oks[i])
			pass_cnt++;
		else
			fail_cnt++;
		total_cases += passed_counts[i];
	}
	uint64_t dur = hw_dt_now_ms() - t0;
	int all_ok = (fail_cnt == 0 && (size_t)run_cnt == count);
	if (!all_ok && is_error) *is_error = 1;

	char msg[256];
	snprintf(msg, sizeof(msg), "%s: %d/%d suites passed in %llums", suite, pass_cnt, run_cnt, (unsigned long long)dur);
	buf_printf(out, "{\"ok\":%s,\"jobId\":null,\"suite\":", all_ok ? "true" : "false");
	hw_dt_buf_append_json_str(out, suite);
	buf_printf(
	    out,
	    ",\"suitesRun\":%d,\"suitesPassed\":%d,\"suitesFailed\":%d,\"totalTestCasesPassed\":%d,\"durationMs\":%llu,\"results\":[",
	    run_cnt, pass_cnt, fail_cnt, total_cases, (unsigned long long)dur);
	int first = 1;
	for (size_t i = 0; i < count; i++) {
		if (results[i].len == 0) continue;
		if (!first) buf_puts(out, ",");
		first = 0;
		if (results[i].len >= 2 && results[i].data[0] == '{' && results[i].data[results[i].len - 1] == '}') {
			buf_puts(out, "{");
			(void)hw_buf_append(out, results[i].data + 1, results[i].len - 2);
			buf_puts(out, ",\"label\":");
			hw_dt_buf_append_json_str(out, plan[i].label);
			buf_puts(out, "}");
		} else {
			buf_puts(out, (const char *)results[i].data);
		}
	}
	buf_puts(out, "],\"message\":");
	hw_dt_buf_append_json_str(out, msg);
	buf_puts(out, "}");
	buf_nul(out);

	for (size_t i = 0; i < count; i++) hw_buf_free(&results[i]);
	free(results);
	free(oks);
	free(passed_counts);
	return all_ok ? 0 : -1;
}

// ---- Registration table (schemas copied verbatim from mcp/server.mjs) ------------------------

static const char *const TEST_TOOL_SCHEMAS[] = {
    "{\"name\":\"hw_build\",\"description\":\"Build a project (holywisp, powermouse/so, vibeos, fracital, holt, fg, kewl, abstractv2) or worktree and parse compile/tsc/cargo/cmake/vite errors.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"project\":{\"type\":\"string\",\"description\":\"Project name (holywisp, powermouse, vibeos, fracital, holt, fg, kewl, abstractv2).\"},\"worktreePath\":{\"type\":\"string\",\"description\":\"Optional git worktree path to build instead of the primary checkout.\"},\"mode\":{\"type\":\"string\",\"description\":\"Build mode (e.g. release, debug, so, default, lite, web, wasm, cli, snapshots, quick, precompress).\"},\"offloadHost\":{\"type\":\"string\",\"description\":\"Optional SSH host (e.g. host-bench) to run heavy builds off devbox under capped concurrency/RAM.\"}},\"required\":[\"project\"]}}",
    "{\"name\":\"hw_test\",\"description\":\"Drive any project's test suite (ctest, cargo, node --test, vitest/jest/tsx, or backbone suite) with structured pass/fail counts, failure names, and optional powerMouse accelerated native-holywisp mode.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"project\":{\"type\":\"string\",\"description\":\"Project name (or omit for backbone suites config-edge/edge-smoke/libs-health/anomalies).\"},\"worktreePath\":{\"type\":\"string\",\"description\":\"Optional git worktree path.\"},\"suite\":{\"type\":\"string\",\"description\":\"Suite name (e.g. default, so, fast, mcp, check, config-edge, edge-smoke, libs-health).\"},\"filter\":{\"type\":\"string\",\"description\":\"Optional test regex/filter or space-separated suite names.\"},\"accelerated\":{\"type\":\"boolean\",\"description\":\"For powermouse: spawn dedicated multi-worker native holywisp relay + shared browser + tuned PARALLEL.\"},\"parallel\":{\"type\":\"integer\",\"description\":\"Override parallel workers for accelerated runs.\"}}}}",
    "{\"name\":\"hw_test_list\",\"description\":\"Discover all available CTest, Cargo, Node --test, npm/pnpm script, browser suite, named composite suite, and backbone suites across managed projects.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"project\":{\"type\":\"string\",\"description\":\"Optional project name to filter discovery.\"},\"repoPath\":{\"type\":\"string\",\"description\":\"Optional explicit repo directory.\"}}}}",
    "{\"name\":\"hw_test_suite\",\"description\":\"Run a composite multi-project or custom list of test suites in parallel (quick, core, edge, apps, web, mcp, all, or custom targets[]) with live progress, callbacks, and a summary table.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"suite\":{\"type\":\"string\",\"description\":\"Named suite (quick, core, edge, apps, web, mcp, all) or project name (default quick).\"},\"targets\":{\"type\":\"array\",\"description\":\"Optional explicit array of project/suite strings or { project, suite, filter, worktreePath } objects.\"},\"concurrency\":{\"type\":\"integer\",\"description\":\"Concurrent suites (1-3, default 2).\"},\"failFast\":{\"type\":\"boolean\",\"description\":\"Stop queueing new suites after first failure (default false).\"},\"async\":{\"type\":\"boolean\",\"description\":\"Run asynchronously and return jobId immediately (default false).\"},\"callbackAgent\":{\"type\":\"string\",\"description\":\"Optional agy-agents conversation ID to notify on completion.\"},\"callbackUrl\":{\"type\":\"string\",\"description\":\"Optional webhook URL for completion JSON.\"}}}}",
    "{\"name\":\"hw_diagnose_error\",\"description\":\"Parse arbitrary compiler, tsc, Cargo, CMake, Vite/Astro, or holyWisp error output into structured file/line/severity diagnostics.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"output\":{\"type\":\"string\",\"description\":\"Raw stdout/stderr output to diagnose.\"},\"category\":{\"type\":\"string\",\"description\":\"Optional category hint.\"}},\"required\":[\"output\"]}}",
};

const char *const *hw_ops_test_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(TEST_TOOL_SCHEMAS) / sizeof(TEST_TOOL_SCHEMAS[0]);
	return TEST_TOOL_SCHEMAS;
}

int hw_ops_test_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(TEST_TOOL_SCHEMAS) / sizeof(TEST_TOOL_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		int rc = add_tool(TEST_TOOL_SCHEMAS[i], ud);
		if (rc != 0) return rc;
	}
	return 0;
}

int hw_ops_test_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name) return 0;
	if (strcmp(tool_name, "hw_diagnose_error") == 0) {
		(void)hw_ops_diagnose_error(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_build") == 0) {
		(void)hw_ops_build(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_test") == 0) {
		(void)hw_ops_test(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_test_list") == 0) {
		(void)hw_ops_test_list(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_test_suite") == 0) {
		(void)hw_ops_test_suite(args_json, out, is_error);
		return 1;
	}
	return 0;
}
