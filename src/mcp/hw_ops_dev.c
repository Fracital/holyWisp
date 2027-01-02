/*
 * src/mcp/hw_ops_dev.c - Pure C11 implementation of hw_dev_start, hw_dev_stop,
 * hw_dev_restart, hw_dev_list, and hw_dev_logs MCP tools.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_dev.h"

#include "hw_ops_test.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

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
	if (hw_buf_reserve(b, 1) == 0) b->data[b->len] = '\0';
}

static void get_dev_dir(char *out, size_t cap) {
	const char *st = getenv("HOLYWISP_MCP_STATE_DIR");
	if (st && st[0]) {
		snprintf(out, cap, "%s/dev", st);
	} else {
		snprintf(out, cap, "/tmp/holywisp-mcp/dev");
	}
}

static void ensure_dir_p(const char *path) {
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s", path);
	size_t len = strlen(tmp);
	if (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	(void)mkdir(tmp, 0755);
}

static int ensure_dev_dir(char *out, size_t cap) {
	get_dev_dir(out, cap);
	ensure_dir_p(out);
	return 0;
}

static void dev_meta_path(const char *id, char *out, size_t cap) {
	char dir[512];
	get_dev_dir(dir, sizeof(dir));
	char tmp[1024];
	int n = snprintf(tmp, sizeof(tmp), "%.500s/%.500s.json", dir, id);
	if (n < 0) n = 0;
	if ((size_t)n >= cap) n = (int)(cap - 1);
	memcpy(out, tmp, (size_t)n);
	out[n] = '\0';
}

static void dev_log_path(const char *id, char *out, size_t cap) {
	char dir[512];
	get_dev_dir(dir, sizeof(dir));
	snprintf(out, cap, "%s/%s.log", dir, id);
}

static void dev_cfg_path(const char *id, char *out, size_t cap) {
	char dir[512];
	get_dev_dir(dir, sizeof(dir));
	snprintf(out, cap, "%s/%s.nginx.conf", dir, id);
}

static int is_pid_alive(int pid) {
	if (pid <= 1) return 0;
	if (kill((pid_t)pid, 0) == 0) return 1;
	return errno == EPERM;
}

static void reap_if_child(int pid) {
	if (pid <= 1) return;
	int st = 0;
	(void)waitpid((pid_t)pid, &st, WNOHANG);
}

static int read_file_buf(const char *path, hw_buf *out) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	char tmp[8192];
	for (;;) {
		ssize_t n = read(fd, tmp, sizeof(tmp));
		if (n > 0) {
			if (hw_buf_append(out, tmp, (size_t)n) != 0) {
				close(fd);
				return -1;
			}
		} else if (n == 0) {
			break;
		} else if (errno == EINTR) {
			continue;
		} else {
			close(fd);
			return -1;
		}
	}
	close(fd);
	buf_nul(out);
	return 0;
}

static void iso_now(char *out, size_t cap) {
	time_t t = time(NULL);
	struct tm tm;
	gmtime_r(&t, &tm);
	strftime(out, cap, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

static void gen_id(const char *project, char *out, size_t cap) {
	char pfx[32];
	size_t o = 0;
	const char *src = (project && project[0]) ? project : "dev";
	for (const char *p = src; *p && o + 1 < sizeof(pfx); p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c) || c == '_' || c == '-') pfx[o++] = (char)tolower(c);
	}
	pfx[o] = '\0';
	if (!pfx[0]) snprintf(pfx, sizeof(pfx), "dev");
	unsigned int r = (unsigned int)(hw_dt_now_ms() ^ ((uint64_t)getpid() << 12));
	snprintf(out, cap, "%s-%06x", pfx, r & 0xffffffu);
}

int hw_ops_dev_allocate_port(void) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	int one = 1;
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = 0;
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return -1;
	}
	socklen_t len = sizeof(addr);
	if (getsockname(fd, (struct sockaddr *)&addr, &len) != 0) {
		close(fd);
		return -1;
	}
	int port = ntohs(addr.sin_port);
	close(fd);
	return port > 0 ? port : -1;
}

typedef struct dev_meta {
	char id[128];
	char project[64];
	char mode[64];
	char cwd[512];
	char worktree_path[512];
	char host[32];
	int port;
	char url[128];
	char command[1024];
	int pid;
	char log_path[640];
	char cleanup_file[640];
	char ready_path[256];
	int keep_alive;
	char started_at[40];
	char stopped_at[40];
	int running;
} dev_meta;

static int save_meta(const dev_meta *m) {
	char dir[512];
	(void)ensure_dev_dir(dir, sizeof(dir));
	char path[640], tmp[648];
	dev_meta_path(m->id, path, sizeof(path));
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);

	hw_buf b;
	hw_buf_init(&b);
	buf_puts(&b, "{\"id\":");
	hw_dt_buf_append_json_str(&b, m->id);
	buf_puts(&b, ",\"project\":");
	hw_dt_buf_append_json_str(&b, m->project);
	buf_puts(&b, ",\"mode\":");
	hw_dt_buf_append_json_str(&b, m->mode);
	buf_puts(&b, ",\"cwd\":");
	hw_dt_buf_append_json_str(&b, m->cwd);
	buf_puts(&b, ",\"worktreePath\":");
	if (m->worktree_path[0])
		hw_dt_buf_append_json_str(&b, m->worktree_path);
	else
		buf_puts(&b, "null");
	buf_puts(&b, ",\"host\":");
	hw_dt_buf_append_json_str(&b, m->host[0] ? m->host : "127.0.0.1");
	buf_printf(&b, ",\"port\":%d,\"url\":", m->port);
	hw_dt_buf_append_json_str(&b, m->url);
	buf_puts(&b, ",\"command\":");
	hw_dt_buf_append_json_str(&b, m->command);
	buf_printf(&b, ",\"pid\":%d,\"logPath\":", m->pid);
	hw_dt_buf_append_json_str(&b, m->log_path);
	buf_puts(&b, ",\"cleanupFiles\":[");
	if (m->cleanup_file[0]) hw_dt_buf_append_json_str(&b, m->cleanup_file);
	buf_puts(&b, "],\"readyPath\":");
	if (m->ready_path[0])
		hw_dt_buf_append_json_str(&b, m->ready_path);
	else
		buf_puts(&b, "null");
	buf_printf(&b, ",\"keepAlive\":%s,\"startedAt\":", m->keep_alive ? "true" : "false");
	hw_dt_buf_append_json_str(&b, m->started_at);
	if (m->stopped_at[0]) {
		buf_puts(&b, ",\"stoppedAt\":");
		hw_dt_buf_append_json_str(&b, m->stopped_at);
	}
	buf_printf(&b, ",\"running\":%s}\n", m->running ? "true" : "false");

	FILE *fp = fopen(tmp, "wb");
	if (!fp) {
		hw_buf_free(&b);
		return -1;
	}
	int bad = (fwrite(b.data, 1, b.len, fp) != b.len);
	fclose(fp);
	hw_buf_free(&b);
	if (bad) {
		unlink(tmp);
		return -1;
	}
	return rename(tmp, path);
}

static int load_meta(const char *id, dev_meta *m) {
	if (!hw_dt_is_safe_id(id)) return -1;
	char path[640];
	dev_meta_path(id, path, sizeof(path));
	hw_buf b;
	hw_buf_init(&b);
	if (read_file_buf(path, &b) != 0) {
		hw_buf_free(&b);
		return -1;
	}
	const char *j = (const char *)b.data;
	memset(m, 0, sizeof(*m));
	(void)hw_dt_json_get_str(j, "id", m->id, sizeof(m->id));
	(void)hw_dt_json_get_str(j, "project", m->project, sizeof(m->project));
	(void)hw_dt_json_get_str(j, "mode", m->mode, sizeof(m->mode));
	(void)hw_dt_json_get_str(j, "cwd", m->cwd, sizeof(m->cwd));
	(void)hw_dt_json_get_str(j, "worktreePath", m->worktree_path, sizeof(m->worktree_path));
	(void)hw_dt_json_get_str(j, "host", m->host, sizeof(m->host));
	m->port = (int)hw_dt_json_get_i64(j, "port", 0);
	(void)hw_dt_json_get_str(j, "url", m->url, sizeof(m->url));
	(void)hw_dt_json_get_str(j, "command", m->command, sizeof(m->command));
	m->pid = (int)hw_dt_json_get_i64(j, "pid", 0);
	(void)hw_dt_json_get_str(j, "logPath", m->log_path, sizeof(m->log_path));
	(void)hw_dt_json_get_str(j, "readyPath", m->ready_path, sizeof(m->ready_path));
	m->keep_alive = hw_dt_json_get_bool(j, "keepAlive", 0);
	(void)hw_dt_json_get_str(j, "startedAt", m->started_at, sizeof(m->started_at));
	(void)hw_dt_json_get_str(j, "stoppedAt", m->stopped_at, sizeof(m->stopped_at));
	reap_if_child(m->pid);
	m->running = is_pid_alive(m->pid);
	hw_buf_free(&b);
	return m->id[0] ? 0 : -1;
}

static void emit_meta_fields(hw_buf *b, const dev_meta *m) {
	buf_puts(b, "\"id\":");
	hw_dt_buf_append_json_str(b, m->id);
	buf_puts(b, ",\"project\":");
	hw_dt_buf_append_json_str(b, m->project);
	buf_puts(b, ",\"mode\":");
	hw_dt_buf_append_json_str(b, m->mode);
	buf_puts(b, ",\"cwd\":");
	hw_dt_buf_append_json_str(b, m->cwd);
	buf_puts(b, ",\"worktreePath\":");
	if (m->worktree_path[0])
		hw_dt_buf_append_json_str(b, m->worktree_path);
	else
		buf_puts(b, "null");
	buf_puts(b, ",\"host\":");
	hw_dt_buf_append_json_str(b, m->host[0] ? m->host : "127.0.0.1");
	buf_printf(b, ",\"port\":%d,\"url\":", m->port);
	hw_dt_buf_append_json_str(b, m->url);
	buf_puts(b, ",\"command\":");
	hw_dt_buf_append_json_str(b, m->command);
	buf_printf(b, ",\"pid\":%d,\"logPath\":", m->pid);
	hw_dt_buf_append_json_str(b, m->log_path);
	buf_puts(b, ",\"readyPath\":");
	if (m->ready_path[0])
		hw_dt_buf_append_json_str(b, m->ready_path);
	else
		buf_puts(b, "null");
	buf_printf(b, ",\"keepAlive\":%s,\"startedAt\":", m->keep_alive ? "true" : "false");
	hw_dt_buf_append_json_str(b, m->started_at);
	if (m->stopped_at[0]) {
		buf_puts(b, ",\"stoppedAt\":");
		hw_dt_buf_append_json_str(b, m->stopped_at);
	}
	buf_printf(b, ",\"running\":%s", m->running ? "true" : "false");
}

static int probe_http_loopback(int port, const char *path) {
	if (port <= 0 || port > 65535) return 0;
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return 0;
	struct timeval tv = {.tv_sec = 0, .tv_usec = 500000};
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((uint16_t)port);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		close(fd);
		return 0;
	}
	char req[512];
	int rn = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
	                  (path && path[0]) ? path : "/", port);
	if (rn > 0 && (size_t)rn < sizeof(req)) {
		(void)send(fd, req, (size_t)rn, 0);
	}
	char resp[64];
	ssize_t n = recv(fd, resp, sizeof(resp) - 1, 0);
	close(fd);
	if (n > 0) {
		resp[n] = '\0';
		return strncmp(resp, "HTTP/", 5) == 0;
	}
	return 0;
}

static int extract_args_array(const char *json, char args_out[][256], int max_args, int port) {
	const char *p = strstr(json, "\"args\"");
	if (!p) return 0;
	p = strchr(p + 6, '[');
	if (!p) return 0;
	p++;
	int cnt = 0;
	while (*p && cnt < max_args) {
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
		if (*p == ']' || !*p) break;
		if (*p != '"') break;
		p++;
		char raw[256];
		size_t o = 0;
		while (*p && *p != '"' && o + 1 < sizeof(raw)) {
			if (*p == '\\' && p[1]) p++;
			raw[o++] = *p++;
		}
		raw[o] = '\0';
		if (*p == '"') p++;
		// Replace {port} placeholders.
		char port_str[16];
		snprintf(port_str, sizeof(port_str), "%d", port);
		size_t dst = 0;
		for (size_t i = 0; raw[i] && dst + 1 < 256;) {
			if (strncmp(raw + i, "{port}", 6) == 0) {
				size_t pl = strlen(port_str);
				if (dst + pl < 256) {
					memcpy(args_out[cnt] + dst, port_str, pl);
					dst += pl;
				}
				i += 6;
			} else {
				args_out[cnt][dst++] = raw[i++];
			}
		}
		args_out[cnt][dst] = '\0';
		cnt++;
	}
	return cnt;
}

static const char *find_holywisp_bin(void) {
	if (access("/home/dev/src/holyWisp/build/release/holywisp", X_OK) == 0) {
		return "/home/dev/src/holyWisp/build/release/holywisp";
	}
	return "holywisp";
}

typedef struct log_slice {
	const char *ptr;
	size_t len;
} log_slice;

static int tail_log_json(const char *raw, int max_lines, hw_buf *out) {
	if (max_lines <= 0 || !raw || !*raw) {
		buf_puts(out, "[]");
		return 0;
	}
	size_t cap = (size_t)max_lines;
	log_slice *ring = malloc(cap * sizeof(*ring));
	if (!ring) {
		buf_puts(out, "[]");
		return 0;
	}
	size_t head = 0, cnt = 0;
	size_t total_nonempty = 0;
	const char *p = raw;
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		if (len > 0 && p[len - 1] == '\r') len--;
		if (cnt < cap) {
			ring[(head + cnt) % cap].ptr = p;
			ring[(head + cnt) % cap].len = len;
			cnt++;
		} else {
			ring[head].ptr = p;
			ring[head].len = len;
			head = (head + 1u) % cap;
		}
		if (len > 0) total_nonempty = cnt;
		else if (cnt == cap) {
			/* Trailing empty lines trimmed below. */
		}
		if (!nl) break;
		p = nl + 1;
	}
	(void)total_nonempty;
	while (cnt > 0 && ring[(head + cnt - 1u) % cap].len == 0) cnt--;
	buf_puts(out, "[");
	char stack_line[1024];
	for (size_t i = 0; i < cnt; i++) {
		if (i > 0) buf_puts(out, ",");
		log_slice sl = ring[(head + i) % cap];
		if (sl.len < sizeof(stack_line)) {
			memcpy(stack_line, sl.ptr, sl.len);
			stack_line[sl.len] = '\0';
			hw_dt_buf_append_json_str(out, stack_line);
		} else {
			char *heap_line = malloc(sl.len + 1);
			if (heap_line) {
				memcpy(heap_line, sl.ptr, sl.len);
				heap_line[sl.len] = '\0';
				hw_dt_buf_append_json_str(out, heap_line);
				free(heap_line);
			} else {
				buf_puts(out, "\"\"");
			}
		}
	}
	buf_puts(out, "]");
	free(ring);
	return (int)cnt;
}

int hw_ops_dev_start(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char dir[512];
	(void)ensure_dev_dir(dir, sizeof(dir));

	char id[128] = "", project[64] = "", mode[64] = "", wt[512] = "", root_dir[512] = "";
	char config_path[512] = "", command[512] = "", ready_path[256] = "";
	(void)hw_dt_json_get_str(args_json, "id", id, sizeof(id));
	(void)hw_dt_json_get_str(args_json, "project", project, sizeof(project));
	(void)hw_dt_json_get_str(args_json, "mode", mode, sizeof(mode));
	(void)hw_dt_json_get_str(args_json, "worktreePath", wt, sizeof(wt));
	(void)hw_dt_json_get_str(args_json, "rootDir", root_dir, sizeof(root_dir));
	(void)hw_dt_json_get_str(args_json, "configPath", config_path, sizeof(config_path));
	(void)hw_dt_json_get_str(args_json, "command", command, sizeof(command));
	(void)hw_dt_json_get_str(args_json, "readyPath", ready_path, sizeof(ready_path));
	int port = (int)hw_dt_json_get_i64(args_json, "port", 0);
	int ready_timeout_ms = (int)hw_dt_json_get_i64(args_json, "readyTimeoutMs", 15000);
	int keep_alive = hw_dt_json_get_bool(args_json, "keepAlive", 0);

	if (!id[0] || !hw_dt_is_safe_id(id)) {
		gen_id(project[0] ? project : "dev", id, sizeof(id));
	}

	dev_meta existing;
	if (load_meta(id, &existing) == 0 && existing.running) {
		buf_puts(out, "{\"ok\":true,\"alreadyRunning\":true,");
		emit_meta_fields(out, &existing);
		buf_puts(out, "}");
		buf_nul(out);
		return 0;
	}

	if (port <= 0) port = hw_ops_dev_allocate_port();
	if (port <= 0) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Failed to allocate ephemeral loopback port\"}");
		buf_nul(out);
		return -1;
	}

	const char *canon = NULL, *repo = NULL;
	if (project[0]) (void)hw_dt_resolve_project(project, &canon, &repo);

	char cwd[512] = "";
	if (wt[0])
		snprintf(cwd, sizeof(cwd), "%s", wt);
	else if (repo)
		snprintf(cwd, sizeof(cwd), "%s", repo);
	else if (root_dir[0])
		snprintf(cwd, sizeof(cwd), "%s", root_dir);
	else if (!getcwd(cwd, sizeof(cwd)))
		snprintf(cwd, sizeof(cwd), "/tmp");

	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%d", port);

	char custom_args[32][256];
	const char *argv[40];
	size_t argc = 0;
	char cleanup_file[640] = "";
	char proj_name[64] = "";
	char mode_name[64] = "";

	if (command[0]) {
		snprintf(proj_name, sizeof(proj_name), "%s", canon ? canon : (project[0] ? project : "custom"));
		snprintf(mode_name, sizeof(mode_name), "%s", mode[0] ? mode : "custom");
		argv[argc++] = command;
		int nargs = extract_args_array(args_json, custom_args, 32, port);
		for (int i = 0; i < nargs; i++) argv[argc++] = custom_args[i];
		argv[argc] = NULL;
		if (!ready_path[0]) snprintf(ready_path, sizeof(ready_path), "/");
	} else if (config_path[0]) {
		snprintf(proj_name, sizeof(proj_name), "%s", canon ? canon : "holywisp");
		snprintf(mode_name, sizeof(mode_name), "config");
		argv[argc++] = find_holywisp_bin();
		argv[argc++] = "--host";
		argv[argc++] = "127.0.0.1";
		argv[argc++] = "--port";
		argv[argc++] = port_str;
		argv[argc++] = "--nginx-config";
		argv[argc++] = config_path;
		argv[argc] = NULL;
		if (!ready_path[0]) snprintf(ready_path, sizeof(ready_path), "/health");
	} else if (strcmp(project, "static") == 0 || strcmp(mode, "static") == 0 || (!canon && root_dir[0])) {
		char serve_root[528];
		if (root_dir[0])
			snprintf(serve_root, sizeof(serve_root), "%s", root_dir);
		else
			snprintf(serve_root, sizeof(serve_root), "%s/dist", cwd);
		struct stat st;
		if (stat(serve_root, &st) != 0 || !S_ISDIR(st.st_mode)) {
			if (is_error) *is_error = 1;
			char emsg[600];
			snprintf(emsg, sizeof(emsg), "Static root does not exist: %s", serve_root);
			buf_puts(out, "{\"ok\":false,\"error\":");
			hw_dt_buf_append_json_str(out, emsg);
			buf_puts(out, "}");
			buf_nul(out);
			return -1;
		}
		dev_cfg_path(id, cleanup_file, sizeof(cleanup_file));
		FILE *cf = fopen(cleanup_file, "wb");
		if (cf) {
			fprintf(
			    cf,
			    "server {\n    listen %d;\n    server_name _;\n    root %s;\n    location / {\n        try_files $uri $uri.html $uri/ /index.html;\n    }\n}\n",
			    port, serve_root);
			fclose(cf);
		}
		snprintf(proj_name, sizeof(proj_name), "%s", canon ? canon : "static");
		snprintf(mode_name, sizeof(mode_name), "static");
		argv[argc++] = find_holywisp_bin();
		argv[argc++] = "--host";
		argv[argc++] = "127.0.0.1";
		argv[argc++] = "--port";
		argv[argc++] = port_str;
		argv[argc++] = "--workers";
		argv[argc++] = "2";
		argv[argc++] = "--nginx-config";
		argv[argc++] = cleanup_file;
		argv[argc] = NULL;
		if (!ready_path[0]) snprintf(ready_path, sizeof(ready_path), "/");
	} else if (canon && strcmp(canon, "holywisp") == 0) {
		snprintf(proj_name, sizeof(proj_name), "holywisp");
		snprintf(mode_name, sizeof(mode_name), "%s", mode[0] ? mode : "default");
		argv[argc++] = find_holywisp_bin();
		argv[argc++] = "--host";
		argv[argc++] = "127.0.0.1";
		argv[argc++] = "--port";
		argv[argc++] = port_str;
		argv[argc++] = "--workers";
		argv[argc++] = "2";
		argv[argc++] = "--local-runtime";
		argv[argc++] = "on";
		argv[argc++] = "--allow-loopback";
		argv[argc++] = "on";
		argv[argc] = NULL;
		if (!ready_path[0]) snprintf(ready_path, sizeof(ready_path), "/health");
	} else {
		if (is_error) *is_error = 1;
		char emsg[256];
		snprintf(emsg, sizeof(emsg), "Unknown project '%s'. Pass a known project or explicit rootDir/command.",
		         project);
		buf_puts(out, "{\"ok\":false,\"error\":");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		return -1;
	}

	char log_path[640];
	dev_log_path(id, log_path, sizeof(log_path));
	int log_fd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (log_fd < 0) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Failed to open dev server log file\"}");
		buf_nul(out);
		return -1;
	}

	pid_t pid = fork();
	if (pid < 0) {
		close(log_fd);
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"fork() failed\"}");
		buf_nul(out);
		return -1;
	}
	if (pid == 0) {
		(void)setsid();
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			(void)dup2(devnull, STDIN_FILENO);
			close(devnull);
		}
		(void)dup2(log_fd, STDOUT_FILENO);
		(void)dup2(log_fd, STDERR_FILENO);
		close(log_fd);
		if (cwd[0] && chdir(cwd) != 0) _exit(126);
		(void)setenv("PORT", port_str, 1);
		execvp(argv[0], (char *const *)argv);
		_exit(127);
	}
	close(log_fd);

	dev_meta m;
	memset(&m, 0, sizeof(m));
	snprintf(m.id, sizeof(m.id), "%s", id);
	snprintf(m.project, sizeof(m.project), "%s", proj_name);
	snprintf(m.mode, sizeof(m.mode), "%s", mode_name);
	snprintf(m.cwd, sizeof(m.cwd), "%s", cwd);
	if (wt[0]) snprintf(m.worktree_path, sizeof(m.worktree_path), "%s", wt);
	snprintf(m.host, sizeof(m.host), "127.0.0.1");
	m.port = port;
	snprintf(m.url, sizeof(m.url), "http://127.0.0.1:%d", port);
	size_t off = 0;
	for (size_t i = 0; argv[i] && off + 4 < sizeof(m.command); i++) {
		if (i > 0) off += (size_t)snprintf(m.command + off, sizeof(m.command) - off, " ");
		off += (size_t)snprintf(m.command + off, sizeof(m.command) - off, "%s", argv[i]);
	}
	m.pid = (int)pid;
	snprintf(m.log_path, sizeof(m.log_path), "%s", log_path);
	snprintf(m.cleanup_file, sizeof(m.cleanup_file), "%s", cleanup_file);
	snprintf(m.ready_path, sizeof(m.ready_path), "%s", ready_path);
	m.keep_alive = keep_alive;
	iso_now(m.started_at, sizeof(m.started_at));
	m.running = 1;
	(void)save_meta(&m);

	// Wait briefly for HTTP readiness or early exit.
	uint64_t deadline = hw_dt_now_ms() + (uint64_t)(ready_timeout_ms > 0 ? ready_timeout_ms : 15000);
	int ready = 0;
	int exited_early = 0;
	while (hw_dt_now_ms() < deadline) {
		int st = 0;
		pid_t wr = waitpid(pid, &st, WNOHANG);
		if (wr == pid || !is_pid_alive((int)pid)) {
			exited_early = 1;
			break;
		}
		if (m.ready_path[0] && probe_http_loopback(port, m.ready_path)) {
			ready = 1;
			break;
		}
		struct timespec ts = {.tv_sec = 0, .tv_nsec = 100000000L};
		nanosleep(&ts, NULL);
	}

	if (exited_early) {
		m.running = 0;
		iso_now(m.stopped_at, sizeof(m.stopped_at));
		(void)save_meta(&m);
		hw_buf lbuf, diag;
		hw_buf_init(&lbuf);
		hw_buf_init(&diag);
		(void)read_file_buf(m.log_path, &lbuf);
		(void)hw_dt_parse_diagnostics_json(lbuf.data ? (const char *)lbuf.data : "", "dev-server", &diag);
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"id\":");
		hw_dt_buf_append_json_str(out, m.id);
		buf_puts(out, ",\"project\":");
		hw_dt_buf_append_json_str(out, m.project);
		buf_puts(out, ",\"mode\":");
		hw_dt_buf_append_json_str(out, m.mode);
		buf_printf(out, ",\"port\":%d,", m.port);
		if (diag.len >= 2 && diag.data[0] == '{' && diag.data[diag.len - 1] == '}') {
			(void)hw_buf_append(out, diag.data + 1, diag.len - 2);
			buf_puts(out, ",");
		}
		buf_puts(out, "\"logTail\":");
		tail_log_json(lbuf.data ? (const char *)lbuf.data : "", 40, out);
		buf_puts(out, "}");
		buf_nul(out);
		hw_buf_free(&lbuf);
		hw_buf_free(&diag);
		return -1;
	}

	buf_printf(out, "{\"ok\":true,\"ready\":%s,", ready ? "true" : "false");
	emit_meta_fields(out, &m);
	buf_puts(out, "}");
	buf_nul(out);
	return 0;
}

static int stop_meta_proc(dev_meta *m) {
	int was_running = is_pid_alive(m->pid);
	if (was_running) {
		if (kill(-(pid_t)m->pid, SIGTERM) != 0) (void)kill((pid_t)m->pid, SIGTERM);
		uint64_t deadline = hw_dt_now_ms() + 3000ULL;
		while (hw_dt_now_ms() < deadline) {
			reap_if_child(m->pid);
			if (!is_pid_alive(m->pid)) break;
			struct timespec ts = {.tv_sec = 0, .tv_nsec = 50000000L};
			nanosleep(&ts, NULL);
		}
		if (is_pid_alive(m->pid)) {
			if (kill(-(pid_t)m->pid, SIGKILL) != 0) (void)kill((pid_t)m->pid, SIGKILL);
			struct timespec ts = {.tv_sec = 0, .tv_nsec = 100000000L};
			nanosleep(&ts, NULL);
			reap_if_child(m->pid);
		}
	}
	m->running = 0;
	iso_now(m->stopped_at, sizeof(m->stopped_at));
	if (m->cleanup_file[0]) (void)unlink(m->cleanup_file);
	(void)save_meta(m);
	return was_running;
}

int hw_ops_dev_stop(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char id[128] = "";
	if (!hw_dt_json_get_str(args_json, "id", id, sizeof(id)) || !id[0]) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Missing required argument: id\"}");
		buf_nul(out);
		return -1;
	}
	dev_meta m;
	if (load_meta(id, &m) != 0) {
		if (is_error) *is_error = 1;
		char emsg[200];
		snprintf(emsg, sizeof(emsg), "Unknown dev server '%s'", id);
		buf_puts(out, "{\"ok\":false,\"error\":");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		return -1;
	}
	int was = stop_meta_proc(&m);
	buf_puts(out, "{\"ok\":true,\"id\":");
	hw_dt_buf_append_json_str(out, m.id);
	buf_printf(out, ",\"stopped\":%s,\"pid\":%d,\"port\":%d}", was ? "true" : "false", m.pid, m.port);
	buf_nul(out);
	return 0;
}

int hw_ops_dev_restart(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char id[128] = "";
	if (!hw_dt_json_get_str(args_json, "id", id, sizeof(id)) || !id[0]) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Missing required argument: id\"}");
		buf_nul(out);
		return -1;
	}
	dev_meta m;
	if (load_meta(id, &m) != 0) {
		if (is_error) *is_error = 1;
		char emsg[200];
		snprintf(emsg, sizeof(emsg), "Unknown dev server '%s'", id);
		buf_puts(out, "{\"ok\":false,\"error\":");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		return -1;
	}
	int new_port = (int)hw_dt_json_get_i64(args_json, "port", m.port);
	(void)stop_meta_proc(&m);

	hw_buf start_args;
	hw_buf_init(&start_args);
	buf_puts(&start_args, "{\"id\":");
	hw_dt_buf_append_json_str(&start_args, m.id);
	buf_puts(&start_args, ",\"project\":");
	hw_dt_buf_append_json_str(&start_args, m.project);
	buf_puts(&start_args, ",\"mode\":");
	hw_dt_buf_append_json_str(&start_args, m.mode);
	buf_puts(&start_args, ",\"worktreePath\":");
	hw_dt_buf_append_json_str(&start_args, m.worktree_path[0] ? m.worktree_path : m.cwd);
	buf_printf(&start_args, ",\"port\":%d,\"keepAlive\":%s}", new_port, m.keep_alive ? "true" : "false");
	buf_nul(&start_args);
	int rc = hw_ops_dev_start((const char *)start_args.data, out, is_error);
	hw_buf_free(&start_args);
	return rc;
}

int hw_ops_dev_list(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	int include_stopped = hw_dt_json_get_bool(args_json, "includeStopped", 0);
	char dir[512];
	(void)ensure_dev_dir(dir, sizeof(dir));

	buf_puts(out, "{\"ok\":true,\"servers\":[");
	DIR *d = opendir(dir);
	int count = 0;
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)) != NULL) {
			size_t len = strlen(de->d_name);
			if (len <= 5 || strcmp(de->d_name + len - 5, ".json") != 0) continue;
			char id[128];
			size_t il = len - 5;
			if (il >= sizeof(id)) continue;
			memcpy(id, de->d_name, il);
			id[il] = '\0';
			dev_meta m;
			if (load_meta(id, &m) != 0) continue;
			if (!include_stopped && !m.running) continue;
			if (count > 0) buf_puts(out, ",");
			buf_puts(out, "{");
			emit_meta_fields(out, &m);
			buf_puts(out, "}");
			count++;
		}
		closedir(d);
	}
	buf_puts(out, "]}");
	buf_nul(out);
	return 0;
}

int hw_ops_dev_logs(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char id[128] = "";
	if (!hw_dt_json_get_str(args_json, "id", id, sizeof(id)) || !id[0]) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Missing required argument: id\"}");
		buf_nul(out);
		return -1;
	}
	int lines = (int)hw_dt_json_get_i64(args_json, "lines", 80);
	if (lines < 1) lines = 80;
	int parse_errors = hw_dt_json_get_bool(args_json, "parseErrors", 1);

	dev_meta m;
	if (load_meta(id, &m) != 0) {
		if (is_error) *is_error = 1;
		char emsg[200];
		snprintf(emsg, sizeof(emsg), "Unknown dev server '%s'", id);
		buf_puts(out, "{\"ok\":false,\"error\":");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		return -1;
	}

	hw_buf raw;
	hw_buf_init(&raw);
	if (m.log_path[0]) (void)read_file_buf(m.log_path, &raw);
	const char *txt = raw.data ? (const char *)raw.data : "";

	hw_buf ljson;
	hw_buf_init(&ljson);
	int lcnt = tail_log_json(txt, lines, &ljson);
	buf_nul(&ljson);

	buf_puts(out, "{\"ok\":true,\"id\":");
	hw_dt_buf_append_json_str(out, m.id);
	buf_printf(out, ",\"running\":%s,\"pid\":%d,\"port\":%d,\"url\":", m.running ? "true" : "false", m.pid, m.port);
	hw_dt_buf_append_json_str(out, m.url);
	buf_printf(out, ",\"lineCount\":%d,\"lines\":%s", lcnt, ljson.data ? (const char *)ljson.data : "[]");
	if (parse_errors) {
		hw_buf diag;
		hw_buf_init(&diag);
		(void)hw_dt_parse_diagnostics_json(txt, "dev-server", &diag);
		buf_puts(out, ",\"diagnostics\":");
		buf_puts(out, diag.data ? (const char *)diag.data : "{}");
		hw_buf_free(&diag);
	}
	buf_puts(out, "}");
	buf_nul(out);

	hw_buf_free(&ljson);
	hw_buf_free(&raw);
	return 0;
}

static int path_matches_prefix(const char *candidate, const char *root) {
	if (!candidate || !candidate[0] || !root || !root[0]) return 0;
	size_t rlen = strlen(root);
	if (strncmp(candidate, root, rlen) != 0) return 0;
	return candidate[rlen] == '\0' || candidate[rlen] == '/';
}

int hw_ops_dev_stop_for_worktree(const char *worktree_path, hw_buf *ids_json_array) {
	int stopped = 0;
	if (ids_json_array) buf_puts(ids_json_array, "[");
	char dir[512];
	(void)ensure_dev_dir(dir, sizeof(dir));
	DIR *d = opendir(dir);
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)) != NULL) {
			size_t len = strlen(de->d_name);
			if (len <= 5 || strcmp(de->d_name + len - 5, ".json") != 0) continue;
			char id[128];
			size_t il = len - 5;
			if (il >= sizeof(id)) continue;
			memcpy(id, de->d_name, il);
			id[il] = '\0';
			dev_meta m;
			if (load_meta(id, &m) != 0 || !m.running) continue;
			if (path_matches_prefix(m.cwd, worktree_path) || path_matches_prefix(m.worktree_path, worktree_path)) {
				(void)stop_meta_proc(&m);
				if (ids_json_array) {
					if (stopped > 0) buf_puts(ids_json_array, ",");
					hw_dt_buf_append_json_str(ids_json_array, m.id);
				}
				stopped++;
			}
		}
		closedir(d);
	}
	if (ids_json_array) {
		buf_puts(ids_json_array, "]");
		buf_nul(ids_json_array);
	}
	return stopped;
}

// ---- Registration table (schemas copied verbatim from mcp/server.mjs) ------------------------

static const char *const DEV_TOOL_SCHEMAS[] = {
    "{\"name\":\"hw_dev_start\",\"description\":\"Start an isolated local dev server or holyWisp static/config server on an ephemeral loopback port for any project or git worktree.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\",\"description\":\"Optional server ID (auto-generated if omitted).\"},\"project\":{\"type\":\"string\",\"description\":\"Project name (holywisp, powermouse, vibeos, fracital, wispbaby, static).\"},\"mode\":{\"type\":\"string\",\"description\":\"Dev mode (default, static, wisp, backend, demo, config).\"},\"worktreePath\":{\"type\":\"string\",\"description\":\"Run inside this git worktree instead of main checkout.\"},\"rootDir\":{\"type\":\"string\",\"description\":\"Static document root (when project='static' or mode='static').\"},\"configPath\":{\"type\":\"string\",\"description\":\"Explicit nginx/site config file to serve with local holywisp.\"},\"port\":{\"type\":\"integer\",\"description\":\"Explicit loopback port (allocates free ephemeral port if omitted).\"},\"command\":{\"type\":\"string\",\"description\":\"Custom executable if running an arbitrary command.\"},\"args\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Custom args ({port} is substituted).\"},\"readyPath\":{\"type\":\"string\",\"description\":\"HTTP readiness path on 127.0.0.1:<port> (e.g. / or /health).\"},\"readyTimeoutMs\":{\"type\":\"integer\",\"description\":\"Wait timeout in ms (default 15000).\"},\"keepAlive\":{\"type\":\"boolean\",\"description\":\"Keep running after this MCP stdio session closes (default false).\"}}}}",
    "{\"name\":\"hw_dev_stop\",\"description\":\"Stop a managed local dev server and its entire process group cleanly.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\",\"description\":\"Dev server ID.\"}},\"required\":[\"id\"]}}",
    "{\"name\":\"hw_dev_restart\",\"description\":\"Stop and restart a managed local dev server on the same port and worktree.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\",\"description\":\"Dev server ID.\"},\"port\":{\"type\":\"integer\",\"description\":\"Optional replacement port.\"}},\"required\":[\"id\"]}}",
    "{\"name\":\"hw_dev_list\",\"description\":\"List managed local dev servers with running status, PID, port, URL, and bound worktree.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"includeStopped\":{\"type\":\"boolean\",\"description\":\"Include exited dev servers (default false).\"}}}}",
    "{\"name\":\"hw_dev_logs\",\"description\":\"Read recent stdout/stderr logs for a managed local dev server, with optional error parsing.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\",\"description\":\"Dev server ID.\"},\"lines\":{\"type\":\"integer\",\"description\":\"Tail line count (default 80).\"},\"parseErrors\":{\"type\":\"boolean\",\"description\":\"Parse compiler/runtime diagnostics (default true).\"}},\"required\":[\"id\"]}}",
};

const char *const *hw_ops_dev_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(DEV_TOOL_SCHEMAS) / sizeof(DEV_TOOL_SCHEMAS[0]);
	return DEV_TOOL_SCHEMAS;
}

int hw_ops_dev_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(DEV_TOOL_SCHEMAS) / sizeof(DEV_TOOL_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		int rc = add_tool(DEV_TOOL_SCHEMAS[i], ud);
		if (rc != 0) return rc;
	}
	return 0;
}

int hw_ops_dev_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name) return 0;
	if (strcmp(tool_name, "hw_dev_start") == 0) {
		(void)hw_ops_dev_start(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_dev_stop") == 0) {
		(void)hw_ops_dev_stop(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_dev_restart") == 0) {
		(void)hw_ops_dev_restart(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_dev_list") == 0) {
		(void)hw_ops_dev_list(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_dev_logs") == 0) {
		(void)hw_ops_dev_logs(args_json, out, is_error);
		return 1;
	}
	return 0;
}
