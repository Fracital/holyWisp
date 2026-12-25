/*
 * src/mcp/hw_ops_backup.c - Pure-C11 encrypted divide backup explorer and CLI.
 *
 * Replaces mcp/lib/backup.mjs and `holywisp backup` / `holywisp backups` in pure C11.
 * Decrypts and browses restic snapshots stored on Google Drive via SSH to `divide`
 * (falling back through `wisp.baby`) or locally when --local is passed.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_backup.h"

#include "holywisp/buf.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define HW_BACKUP_MAX_BUF       (32 * 1024 * 1024)
#define HW_BACKUP_PREVIEW_BYTES (512 * 1024)
#define HW_BACKUP_CACHE_TTL_SEC 20

static const hw_backup_quick_path k_quick_paths[] = {
    {"divide /etc/pve", "/etc/pve", "host"},
    {"terp.db dumps", "/var/backups/terp-db", "db"},
    {"edge (CT 201)", "/var/backups/divide-stage/edge", "ct"},
    {"amph (CT 213)", "/var/backups/divide-stage/amph", "ct"},
    {"db (CT 219)", "/var/backups/divide-stage/db", "ct"},
    {"devbox (CT 218)", "/var/backups/divide-stage/devbox", "ct"},
    {"ci (CT 208)", "/var/backups/divide-stage/ci", "ct"},
    {"snootbox (CT 222)", "/var/backups/divide-stage/snootbox", "ct"},
    {"splash (CT 223)", "/var/backups/divide-stage/splash", "ct"},
    {"achroma (CT 224)", "/var/backups/divide-stage/achroma", "ct"},
};

const hw_backup_quick_path *hw_backup_quick_paths(size_t *count_out) {
	if (count_out) *count_out = sizeof(k_quick_paths) / sizeof(k_quick_paths[0]);
	return k_quick_paths;
}

/* ---------- String, buffer & JSON helpers ---------- */

static void set_err(char *err, size_t cap, const char *fmt, ...) {
	if (!err || cap == 0) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(err, cap, fmt, ap);
	va_end(ap);
}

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

static void trim_ws(char *s) {
	if (!s) return;
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
	size_t start = 0;
	while (s[start] && isspace((unsigned char)s[start])) start++;
	if (start > 0) memmove(s, s + start, len - start + 1);
}

static void buf_append_str(hw_buf *b, const char *s) {
	if (!s) return;
	hw_buf_append(b, s, strlen(s));
}

static void buf_append_fmt(hw_buf *b, const char *fmt, ...) {
	char tmp[2048];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n > 0) {
		if ((size_t)n < sizeof(tmp)) {
			hw_buf_append(b, tmp, (size_t)n);
		} else {
			char *dyn = malloc((size_t)n + 1);
			if (dyn) {
				va_start(ap, fmt);
				vsnprintf(dyn, (size_t)n + 1, fmt, ap);
				va_end(ap);
				hw_buf_append(b, dyn, (size_t)n);
				free(dyn);
			}
		}
	}
}

static void buf_append_json_str(hw_buf *b, const char *s) {
	hw_buf_append(b, "\"", 1);
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			switch (*p) {
			case '"': buf_append_str(b, "\\\""); break;
			case '\\': buf_append_str(b, "\\\\"); break;
			case '\b': buf_append_str(b, "\\b"); break;
			case '\f': buf_append_str(b, "\\f"); break;
			case '\n': buf_append_str(b, "\\n"); break;
			case '\r': buf_append_str(b, "\\r"); break;
			case '\t': buf_append_str(b, "\\t"); break;
			default:
				if (*p < 0x20) {
					buf_append_fmt(b, "\\u%04x", (unsigned)*p);
				} else {
					hw_buf_append(b, p, 1);
				}
				break;
			}
		}
	}
	hw_buf_append(b, "\"", 1);
}

static void buf_append_json_bytes(hw_buf *b, const char *s, size_t len) {
	hw_buf_append(b, "\"", 1);
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)s[i];
		switch (c) {
		case '"': buf_append_str(b, "\\\""); break;
		case '\\': buf_append_str(b, "\\\\"); break;
		case '\b': buf_append_str(b, "\\b"); break;
		case '\f': buf_append_str(b, "\\f"); break;
		case '\n': buf_append_str(b, "\\n"); break;
		case '\r': buf_append_str(b, "\\r"); break;
		case '\t': buf_append_str(b, "\\t"); break;
		default:
			if (c < 0x20) {
				buf_append_fmt(b, "\\u%04x", (unsigned)c);
			} else {
				hw_buf_append(b, &c, 1);
			}
			break;
		}
	}
	hw_buf_append(b, "\"", 1);
}

static char *dup_buf_str(const hw_buf *b) {
	char *s = malloc(b->len + 1);
	if (!s) return NULL;
	if (b->len > 0) memcpy(s, b->data, b->len);
	s[b->len] = '\0';
	return s;
}

static char *dup_cstr(const char *s) {
	if (!s) s = "";
	size_t n = strlen(s);
	char *out = malloc(n + 1);
	if (!out) return NULL;
	memcpy(out, s, n + 1);
	return out;
}

/* ---------- Minimal recursive JSON helpers ---------- */

static const char *j_skip_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *j_skip_value(const char *p);

static const char *j_parse_str_raw(const char *p, char *out, size_t cap) {
	p = j_skip_ws(p);
	if (!p || *p != '"') return NULL;
	p++;
	size_t pos = 0;
	while (*p && *p != '"') {
		unsigned char ch = (unsigned char)*p++;
		if (ch == '\\') {
			if (!*p) return NULL;
			char esc = *p++;
			switch (esc) {
			case '"': ch = '"'; break;
			case '\\': ch = '\\'; break;
			case '/': ch = '/'; break;
			case 'b': ch = '\b'; break;
			case 'f': ch = '\f'; break;
			case 'n': ch = '\n'; break;
			case 'r': ch = '\r'; break;
			case 't': ch = '\t'; break;
			case 'u': {
				unsigned int code = 0;
				for (int i = 0; i < 4 && *p; i++) {
					char h = *p++;
					code <<= 4;
					if (h >= '0' && h <= '9')
						code |= (unsigned)(h - '0');
					else if (h >= 'a' && h <= 'f')
						code |= (unsigned)(10 + h - 'a');
					else if (h >= 'A' && h <= 'F')
						code |= (unsigned)(10 + h - 'A');
				}
				ch = (code < 0x80) ? (unsigned char)code : '?';
				break;
			}
			default: ch = (unsigned char)esc; break;
			}
		}
		if (out && pos + 1 < cap) out[pos++] = (char)ch;
	}
	if (*p != '"') return NULL;
	if (out && cap > 0) out[pos] = '\0';
	return p + 1;
}

static const char *j_skip_value(const char *p) {
	p = j_skip_ws(p);
	if (!p || !*p) return NULL;
	if (*p == '"') return j_parse_str_raw(p, NULL, 0);
	if (*p == '{') {
		p++;
		p = j_skip_ws(p);
		if (*p == '}') return p + 1;
		while (*p) {
			p = j_parse_str_raw(p, NULL, 0);
			if (!p) return NULL;
			p = j_skip_ws(p);
			if (*p != ':') return NULL;
			p = j_skip_value(p + 1);
			if (!p) return NULL;
			p = j_skip_ws(p);
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p == '}') return p + 1;
			return NULL;
		}
		return NULL;
	}
	if (*p == '[') {
		p++;
		p = j_skip_ws(p);
		if (*p == ']') return p + 1;
		while (*p) {
			p = j_skip_value(p);
			if (!p) return NULL;
			p = j_skip_ws(p);
			if (*p == ',') {
				p++;
				continue;
			}
			if (*p == ']') return p + 1;
			return NULL;
		}
		return NULL;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
	return p;
}

/* Find a direct key inside a JSON object starting at obj. Returns pointer to its value. */
static const char *j_obj_find(const char *obj, const char *key) {
	const char *p = j_skip_ws(obj);
	if (!p || *p != '{') return NULL;
	p++;
	char kbuf[128];
	while (*p) {
		p = j_skip_ws(p);
		if (*p == '}') return NULL;
		p = j_parse_str_raw(p, kbuf, sizeof(kbuf));
		if (!p) return NULL;
		p = j_skip_ws(p);
		if (*p != ':') return NULL;
		p = j_skip_ws(p + 1);
		if (strcmp(kbuf, key) == 0) return p;
		p = j_skip_value(p);
		if (!p) return NULL;
		p = j_skip_ws(p);
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '}') return NULL;
	}
	return NULL;
}

static int j_obj_get_str(const char *obj, const char *key, char *out, size_t cap) {
	if (out && cap > 0) out[0] = '\0';
	const char *v = j_obj_find(obj, key);
	if (!v || *v != '"') return -1;
	return j_parse_str_raw(v, out, cap) ? 0 : -1;
}

static int j_obj_get_u64(const char *obj, const char *key, uint64_t *out) {
	const char *v = j_obj_find(obj, key);
	if (!v) return -1;
	if (*v != '-' && !isdigit((unsigned char)*v)) return -1;
	char *end = NULL;
	errno = 0;
	unsigned long long val = strtoull(v, &end, 10);
	if (errno != 0 || end == v) return -1;
	if (out) *out = (uint64_t)val;
	return 0;
}

static int j_obj_get_str_or_num(const char *obj, const char *key, char *out, size_t cap) {
	if (out && cap > 0) out[0] = '\0';
	const char *v = j_obj_find(obj, key);
	if (!v || strncmp(v, "null", 4) == 0) return -1;
	if (*v == '"') return j_parse_str_raw(v, out, cap) ? 0 : -1;
	const char *end = j_skip_value(v);
	if (!end || end <= v) return -1;
	size_t n = (size_t)(end - v);
	if (n >= cap) n = cap - 1;
	memcpy(out, v, n);
	out[n] = '\0';
	return 0;
}

/* ---------- Public validation, quoting & formatting helpers ---------- */

int hw_backup_shell_quote(const char *arg, char *out, size_t cap) {
	if (!out || cap < 3) return -1;
	if (!arg) arg = "";
	size_t pos = 0;
	out[pos++] = '\'';
	for (const char *p = arg; *p; p++) {
		if (*p == '\'') {
			if (pos + 4 >= cap) return -1;
			memcpy(out + pos, "'\\''", 4);
			pos += 4;
		} else {
			if (pos + 1 >= cap) return -1;
			out[pos++] = *p;
		}
	}
	if (pos + 2 > cap) return -1;
	out[pos++] = '\'';
	out[pos] = '\0';
	return 0;
}

int hw_backup_validate_snapshot_id(const char *id, char *out, size_t cap) {
	char tmp[128];
	if (!id || !id[0]) {
		copy_str(tmp, sizeof(tmp), "latest");
	} else {
		copy_str(tmp, sizeof(tmp), id);
		trim_ws(tmp);
		if (!tmp[0]) copy_str(tmp, sizeof(tmp), "latest");
	}
	if (strcmp(tmp, "latest") == 0) {
		if (out && cap > 0) copy_str(out, cap, "latest");
		return 0;
	}
	size_t len = strlen(tmp);
	if (len < 6 || len > 64) return -1;
	for (size_t i = 0; i < len; i++) {
		if (!isxdigit((unsigned char)tmp[i])) return -1;
	}
	if (out && cap > 0) {
		if (len >= cap) return -1;
		copy_str(out, cap, tmp);
	}
	return 0;
}

int hw_backup_normalize_path(const char *input, char *out, size_t cap) {
	if (!out || cap < 2) return -1;
	if (!input) {
		copy_str(out, cap, "/");
		return 0;
	}
	const char *p = input;
	while (*p && isspace((unsigned char)*p)) p++;
	size_t len = strlen(p);
	while (len > 0 && isspace((unsigned char)p[len - 1])) len--;
	if (len == 0 || (len == 1 && p[0] == '/')) {
		copy_str(out, cap, "/");
		return 0;
	}
	if (p[0] != '/') return -1;

	size_t pos = 0;
	size_t i = 0;
	while (i < len) {
		while (i < len && p[i] == '/') i++;
		if (i >= len) break;
		size_t start = i;
		while (i < len && p[i] != '/') i++;
		size_t seg_len = i - start;
		if (seg_len == 2 && p[start] == '.' && p[start + 1] == '.') {
			return -1;
		}
		if (seg_len == 1 && p[start] == '.') {
			continue;
		}
		if (pos + 1 + seg_len >= cap) return -1;
		out[pos++] = '/';
		memcpy(out + pos, p + start, seg_len);
		pos += seg_len;
	}
	if (pos == 0) {
		copy_str(out, cap, "/");
		return 0;
	}
	out[pos] = '\0';
	return 0;
}

int hw_backup_validate_search_pattern(const char *pattern, char *out, size_t cap) {
	if (!pattern) return -1;
	char tmp[300];
	copy_str(tmp, sizeof(tmp), pattern);
	trim_ws(tmp);
	size_t len = strlen(tmp);
	if (len == 0 || len > 256) return -1;
	if (out && cap > 0) {
		if (len >= cap) return -1;
		copy_str(out, cap, tmp);
	}
	return 0;
}

int hw_backup_validate_read_data_subset(const char *subset, char *out, size_t cap) {
	if (!subset) return -1;
	char tmp[64];
	copy_str(tmp, sizeof(tmp), subset);
	trim_ws(tmp);
	if (!tmp[0]) {
		if (out && cap > 0) out[0] = '\0';
		return 0;
	}
	size_t len = strlen(tmp);
	/* Accept ^[0-9]{1,3}%$ */
	if (len >= 2 && len <= 4 && tmp[len - 1] == '%') {
		int ok = 1;
		for (size_t i = 0; i < len - 1; i++) {
			if (!isdigit((unsigned char)tmp[i])) ok = 0;
		}
		if (ok) {
			if (out && cap > 0) copy_str(out, cap, tmp);
			return 0;
		}
	}
	/* Accept ^[0-9]+/[0-9]+$ */
	const char *slash = strchr(tmp, '/');
	if (slash && slash > tmp && slash[1] != '\0') {
		int ok = 1;
		for (const char *p = tmp; p < slash; p++) {
			if (!isdigit((unsigned char)*p)) ok = 0;
		}
		for (const char *p = slash + 1; *p; p++) {
			if (!isdigit((unsigned char)*p)) ok = 0;
		}
		if (ok) {
			if (out && cap > 0) copy_str(out, cap, tmp);
			return 0;
		}
	}
	return -1;
}

void hw_backup_format_bytes(uint64_t bytes, char *out, size_t cap) {
	if (!out || cap == 0) return;
	static const char *const units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
	if (bytes == 0) {
		snprintf(out, cap, "0 B");
		return;
	}
	double val = (double)bytes;
	size_t idx = 0;
	while (val >= 1024.0 && idx < 4) {
		val /= 1024.0;
		idx++;
	}
	if (idx == 0) {
		snprintf(out, cap, "%llu B", (unsigned long long)bytes);
	} else if (val >= 100.0) {
		snprintf(out, cap, "%.0f %s", val, units[idx]);
	} else {
		snprintf(out, cap, "%.1f %s", val, units[idx]);
	}
}

/* ---------- Restic NDJSON / JSON parsers ---------- */

static int entry_cmp(const void *a, const void *b) {
	const hw_backup_entry *ea = (const hw_backup_entry *)a;
	const hw_backup_entry *eb = (const hw_backup_entry *)b;
	int adir = (strcmp(ea->type, "dir") == 0) ? 0 : 1;
	int bdir = (strcmp(eb->type, "dir") == 0) ? 0 : 1;
	if (adir != bdir) return adir - bdir;
	return strcasecmp(ea->name, eb->name) != 0 ? strcasecmp(ea->name, eb->name)
	                                           : strcmp(ea->name, eb->name);
}

static int add_unique_entry(hw_backup_entry **arr, size_t *cnt, size_t *cap,
                            const hw_backup_entry *e) {
	if (!e->name[0] || strcmp(e->name, ".") == 0 || strcmp(e->name, "..") == 0) return 0;
	for (size_t i = 0; i < *cnt; i++) {
		if (strcmp((*arr)[i].name, e->name) == 0) return 0;
	}
	if (*cnt == *cap) {
		size_t ncap = (*cap == 0) ? 16 : (*cap * 2);
		hw_backup_entry *n = realloc(*arr, ncap * sizeof(**arr));
		if (!n) return -1;
		*arr = n;
		*cap = ncap;
	}
	(*arr)[(*cnt)++] = *e;
	return 0;
}

int hw_backup_parse_ls_output(const char *ndjson, const char *target_dir,
                              const char *const *snapshot_paths, size_t snapshot_path_count,
                              hw_backup_entry **out_entries, size_t *out_count) {
	if (!out_entries || !out_count) return -1;
	*out_entries = NULL;
	*out_count = 0;

	char norm_dir[1024];
	if (hw_backup_normalize_path(target_dir ? target_dir : "/", norm_dir, sizeof(norm_dir)) != 0) {
		return -1;
	}

	hw_backup_entry *entries = NULL;
	size_t cnt = 0;
	size_t cap = 0;

	if (strcmp(norm_dir, "/") == 0 && snapshot_paths && snapshot_path_count > 0) {
		for (size_t i = 0; i < snapshot_path_count; i++) {
			char clean[1024];
			if (hw_backup_normalize_path(snapshot_paths[i], clean, sizeof(clean)) != 0) continue;
			if (strcmp(clean, "/") == 0) continue;
			const char *s = clean + 1;
			const char *slash = strchr(s, '/');
			hw_backup_entry e;
			memset(&e, 0, sizeof(e));
			if (slash) {
				size_t tlen = (size_t)(slash - s);
				if (tlen >= sizeof(e.name)) tlen = sizeof(e.name) - 1;
				memcpy(e.name, s, tlen);
				e.name[tlen] = '\0';
			} else {
				copy_str(e.name, sizeof(e.name), s);
			}
			snprintf(e.path, sizeof(e.path), "/%s", e.name);
			copy_str(e.type, sizeof(e.type), "dir");
			copy_str(e.mode, sizeof(e.mode), "drwxr-xr-x");
			if (add_unique_entry(&entries, &cnt, &cap, &e) != 0) {
				free(entries);
				return -1;
			}
		}
	}

	char prefix[1028];
	if (strcmp(norm_dir, "/") == 0) {
		copy_str(prefix, sizeof(prefix), "/");
	} else {
		snprintf(prefix, sizeof(prefix), "%s/", norm_dir);
	}
	size_t prefix_len = strlen(prefix);

	if (ndjson && ndjson[0]) {
		const char *line = ndjson;
		while (*line) {
			const char *eol = strchr(line, '\n');
			size_t llen = eol ? (size_t)(eol - line) : strlen(line);
			while (llen > 0 && (line[llen - 1] == '\r' || isspace((unsigned char)line[llen - 1]))) {
				llen--;
			}
			if (llen > 0) {
				char *lbuf = malloc(llen + 1);
				if (!lbuf) {
					free(entries);
					return -1;
				}
				memcpy(lbuf, line, llen);
				lbuf[llen] = '\0';
				const char *obj = j_skip_ws(lbuf);
				if (*obj == '{') {
					char msg_type[64] = {0};
					char struct_type[64] = {0};
					j_obj_get_str(obj, "message_type", msg_type, sizeof(msg_type));
					j_obj_get_str(obj, "struct_type", struct_type, sizeof(struct_type));
					if (strcmp(msg_type, "snapshot") != 0 && strcmp(struct_type, "snapshot") != 0) {
						char raw_path[1024] = {0};
						if (j_obj_get_str(obj, "path", raw_path, sizeof(raw_path)) == 0 &&
						    raw_path[0]) {
							char item_path[1024];
							if (hw_backup_normalize_path(raw_path, item_path, sizeof(item_path)) ==
							        0 &&
							    strcmp(item_path, norm_dir) != 0 &&
							    strncmp(item_path, prefix, prefix_len) == 0) {
								const char *rel = item_path + prefix_len;
								while (*rel == '/') rel++;
								if (*rel) {
									const char *slash = strchr(rel, '/');
									hw_backup_entry e;
									memset(&e, 0, sizeof(e));
									if (!slash) {
										copy_str(e.name, sizeof(e.name), rel);
										copy_str(e.path, sizeof(e.path), item_path);
										if (j_obj_get_str(obj, "type", e.type, sizeof(e.type)) !=
										        0 ||
										    !e.type[0]) {
											copy_str(e.type, sizeof(e.type), "file");
										}
										j_obj_get_u64(obj, "size", &e.size);
										j_obj_get_str(obj, "mtime", e.mtime, sizeof(e.mtime));
										j_obj_get_str_or_num(obj, "mode", e.mode, sizeof(e.mode));
										j_obj_get_str(obj, "linktarget", e.linktarget,
										              sizeof(e.linktarget));
									} else {
										size_t slen = (size_t)(slash - rel);
										if (slen >= sizeof(e.name)) slen = sizeof(e.name) - 1;
										memcpy(e.name, rel, slen);
										e.name[slen] = '\0';
										size_t plen = strlen(prefix);
										if (plen < sizeof(e.path) - 1) {
											memcpy(e.path, prefix, plen);
											size_t avail = sizeof(e.path) - 1 - plen;
											size_t ncopy = slen < avail ? slen : avail;
											memcpy(e.path + plen, e.name, ncopy);
											e.path[plen + ncopy] = '\0';
										} else {
											copy_str(e.path, sizeof(e.path), prefix);
										}
										copy_str(e.type, sizeof(e.type), "dir");
									}
									if (add_unique_entry(&entries, &cnt, &cap, &e) != 0) {
										free(lbuf);
										free(entries);
										return -1;
									}
								}
							}
						}
					}
				}
				free(lbuf);
			}
			if (!eol) break;
			line = eol + 1;
		}
	}

	if (cnt > 1) qsort(entries, cnt, sizeof(*entries), entry_cmp);
	*out_entries = entries;
	*out_count = cnt;
	return 0;
}

static int parse_find_batch(const char *batch_obj, hw_backup_find_match **arr, size_t *cnt,
                            size_t *cap) {
	const char *m = j_obj_find(batch_obj, "matches");
	if (!m || *m != '[') return 0;
	const char *p = j_skip_ws(m + 1);
	while (*p && *p != ']') {
		if (*p == '{') {
			hw_backup_find_match fm;
			memset(&fm, 0, sizeof(fm));
			if (j_obj_get_str(p, "path", fm.path, sizeof(fm.path)) == 0 && fm.path[0]) {
				if (j_obj_get_str(p, "type", fm.type, sizeof(fm.type)) != 0 || !fm.type[0]) {
					copy_str(fm.type, sizeof(fm.type), "file");
				}
				j_obj_get_u64(p, "size", &fm.size);
				j_obj_get_str(p, "mtime", fm.mtime, sizeof(fm.mtime));
				j_obj_get_str_or_num(p, "mode", fm.mode, sizeof(fm.mode));
				if (*cnt == *cap) {
					size_t ncap = (*cap == 0) ? 16 : (*cap * 2);
					hw_backup_find_match *n = realloc(*arr, ncap * sizeof(**arr));
					if (!n) return -1;
					*arr = n;
					*cap = ncap;
				}
				(*arr)[(*cnt)++] = fm;
			}
		}
		p = j_skip_value(p);
		if (!p) break;
		p = j_skip_ws(p);
		if (*p == ',') p++;
	}
	return 0;
}

int hw_backup_parse_find_output(const char *json, hw_backup_find_match **out_matches,
                                size_t *out_count) {
	if (!out_matches || !out_count) return -1;
	*out_matches = NULL;
	*out_count = 0;
	if (!json) return 0;
	const char *p = j_skip_ws(json);
	if (!*p) return 0;

	hw_backup_find_match *arr = NULL;
	size_t cnt = 0;
	size_t cap = 0;

	if (*p == '[') {
		p = j_skip_ws(p + 1);
		while (*p && *p != ']') {
			if (*p == '{') {
				if (parse_find_batch(p, &arr, &cnt, &cap) != 0) {
					free(arr);
					return -1;
				}
			}
			p = j_skip_value(p);
			if (!p) break;
			p = j_skip_ws(p);
			if (*p == ',') p++;
		}
	} else if (*p == '{') {
		if (parse_find_batch(p, &arr, &cnt, &cap) != 0) {
			free(arr);
			return -1;
		}
	}

	*out_matches = arr;
	*out_count = cnt;
	return 0;
}

/* ---------- Process runner (SSH / restic) ---------- */

static int run_cmd_capture(const char *const argv[], hw_buf *stdout_out, hw_buf *stderr_out,
                           size_t max_bytes) {
	int out_p[2] = {-1, -1};
	int err_p[2] = {-1, -1};
	if (pipe(out_p) != 0 || pipe(err_p) != 0) {
		if (out_p[0] >= 0) close(out_p[0]);
		if (out_p[1] >= 0) close(out_p[1]);
		return -1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(out_p[0]);
		close(out_p[1]);
		close(err_p[0]);
		close(err_p[1]);
		return -1;
	}
	if (pid == 0) {
		dup2(out_p[1], STDOUT_FILENO);
		dup2(err_p[1], STDERR_FILENO);
		close(out_p[0]);
		close(out_p[1]);
		close(err_p[0]);
		close(err_p[1]);
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			close(devnull);
		}
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		_exit(127);
	}
	close(out_p[1]);
	close(err_p[1]);

	int open_fds = 2;
	struct pollfd fds[2];
	fds[0].fd = out_p[0];
	fds[0].events = POLLIN;
	fds[1].fd = err_p[0];
	fds[1].events = POLLIN;
	char buf[16384];
	while (open_fds > 0) {
		int pr = poll(fds, 2, -1);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		for (int i = 0; i < 2; i++) {
			if (fds[i].fd < 0) continue;
			if (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
				ssize_t r = read(fds[i].fd, buf, sizeof(buf));
				if (r <= 0) {
					close(fds[i].fd);
					fds[i].fd = -1;
					open_fds--;
				} else {
					hw_buf *dst = (i == 0) ? stdout_out : stderr_out;
					if (dst && dst->len < max_bytes) {
						size_t keep = (size_t)r;
						if (dst->len + keep > max_bytes) keep = max_bytes - dst->len;
						hw_buf_append(dst, buf, keep);
					}
				}
			}
		}
	}
	if (fds[0].fd >= 0) close(fds[0].fd);
	if (fds[1].fd >= 0) close(fds[1].fd);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
	if (WIFEXITED(st)) return WEXITSTATUS(st);
	return 1;
}

static int run_cmd_stream_to_fd(const char *const argv[], int out_fd, uint64_t *bytes_out,
                                char *err_buf, size_t err_cap) {
	int out_p[2] = {-1, -1};
	int err_p[2] = {-1, -1};
	if (pipe(out_p) != 0 || pipe(err_p) != 0) {
		if (out_p[0] >= 0) close(out_p[0]);
		if (out_p[1] >= 0) close(out_p[1]);
		return -1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(out_p[0]);
		close(out_p[1]);
		close(err_p[0]);
		close(err_p[1]);
		return -1;
	}
	if (pid == 0) {
		dup2(out_p[1], STDOUT_FILENO);
		dup2(err_p[1], STDERR_FILENO);
		close(out_p[0]);
		close(out_p[1]);
		close(err_p[0]);
		close(err_p[1]);
		int devnull = open("/dev/null", O_RDONLY);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			close(devnull);
		}
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		_exit(127);
	}
	close(out_p[1]);
	close(err_p[1]);

	uint64_t total = 0;
	size_t err_len = 0;
	if (err_buf && err_cap > 0) err_buf[0] = '\0';

	int open_fds = 2;
	struct pollfd fds[2];
	fds[0].fd = out_p[0];
	fds[0].events = POLLIN;
	fds[1].fd = err_p[0];
	fds[1].events = POLLIN;
	char buf[32768];
	while (open_fds > 0) {
		int pr = poll(fds, 2, -1);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		for (int i = 0; i < 2; i++) {
			if (fds[i].fd < 0) continue;
			if (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
				ssize_t r = read(fds[i].fd, buf, sizeof(buf));
				if (r <= 0) {
					close(fds[i].fd);
					fds[i].fd = -1;
					open_fds--;
				} else if (i == 0) {
					total += (uint64_t)r;
					size_t off = 0;
					while (off < (size_t)r) {
						ssize_t w = write(out_fd, buf + off, (size_t)r - off);
						if (w <= 0) {
							if (errno == EINTR) continue;
							break;
						}
						off += (size_t)w;
					}
				} else if (err_buf && err_len + 1 < err_cap) {
					size_t take = (size_t)r;
					if (err_len + take >= err_cap) take = err_cap - 1 - err_len;
					memcpy(err_buf + err_len, buf, take);
					err_len += take;
					err_buf[err_len] = '\0';
				}
			}
		}
	}
	if (fds[0].fd >= 0) close(fds[0].fd);
	if (fds[1].fd >= 0) close(fds[1].fd);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
	if (bytes_out) *bytes_out = total;
	if (WIFEXITED(st)) return WEXITSTATUS(st);
	return 1;
}

static int default_ssh_probe(const char *host, const char *identity_file, const char *remote_cmd,
                             char *stdout_buf, size_t stdout_cap, void *ud) {
	(void)ud;
	const char *argv[16];
	int idx = 0;
	argv[idx++] = "ssh";
	argv[idx++] = "-o";
	argv[idx++] = "BatchMode=yes";
	argv[idx++] = "-o";
	argv[idx++] = "ConnectTimeout=5";
	if (identity_file && identity_file[0]) {
		argv[idx++] = "-i";
		argv[idx++] = identity_file;
		argv[idx++] = "-o";
		argv[idx++] = "IdentitiesOnly=yes";
	}
	argv[idx++] = host;
	argv[idx++] = remote_cmd;
	argv[idx] = NULL;

	hw_buf ob = {0}, eb = {0};
	int rc = run_cmd_capture(argv, &ob, &eb, 65536);
	if (stdout_buf && stdout_cap > 0) {
		size_t n = ob.len < stdout_cap - 1 ? ob.len : stdout_cap - 1;
		if (n > 0) memcpy(stdout_buf, ob.data, n);
		stdout_buf[n] = '\0';
	}
	hw_buf_free(&ob);
	hw_buf_free(&eb);
	return rc;
}

static void add_unique_key(char **keys, size_t *cnt, size_t max_cnt, const char *k) {
	if (!k || !k[0] || *cnt >= max_cnt) return;
	for (size_t i = 0; i < *cnt; i++) {
		if (keys[i] && strcmp(keys[i], k) == 0) return;
	}
	keys[(*cnt)++] = dup_cstr(k);
}

static void discover_ssh_keys(const char *home_dir, char **keys, size_t *cnt, size_t max_cnt) {
	static const char *const names[] = {
	    "id_ed25519", "id_ecdsa", "id_rsa", "holywisp_ed25519", "divide_ed25519",
	};
	if (!home_dir || !home_dir[0]) home_dir = getenv("HOME");
	if (!home_dir || !home_dir[0]) return;
	char p[PATH_MAX];
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		snprintf(p, sizeof(p), "%s/.ssh/%s", home_dir, names[i]);
		if (access(p, R_OK) == 0) add_unique_key(keys, cnt, max_cnt, p);
	}
}

int hw_backup_resolve_connection(const hw_backup_conn_opts *opts, hw_backup_conn *out, char *err,
                                 size_t err_cap) {
	if (!out) return -1;
	memset(out, 0, sizeof(*out));
	if (opts && opts->local) {
		out->is_local = 1;
		copy_str(out->host, sizeof(out->host), "local");
		return 0;
	}

	const char *explicit_host = (opts && opts->host && opts->host[0])
	                                ? opts->host
	                                : getenv("HOLYWISP_BACKUP_HOST");
	struct {
		const char *host;
		int via_jump;
	} targets[3];
	size_t target_cnt = 0;
	if (explicit_host && explicit_host[0]) {
		targets[target_cnt].host = explicit_host;
		targets[target_cnt].via_jump = 0;
		target_cnt++;
	} else {
		targets[target_cnt].host = HW_BACKUP_DEFAULT_HOST;
		targets[target_cnt].via_jump = 0;
		target_cnt++;
		targets[target_cnt].host = "divide";
		targets[target_cnt].via_jump = 0;
		target_cnt++;
		targets[target_cnt].host = HW_BACKUP_DEFAULT_WISP_JUMP_HOST;
		targets[target_cnt].via_jump = 1;
		target_cnt++;
	}

	char *keys[32];
	memset(keys, 0, sizeof(keys));
	size_t key_cnt = 0;
	if (opts && opts->ssh_key && opts->ssh_key[0]) {
		add_unique_key(keys, &key_cnt, 30, opts->ssh_key);
	}
	add_unique_key(keys, &key_cnt, 30, getenv("HOLYWISP_BACKUP_SSH_KEY"));
	add_unique_key(keys, &key_cnt, 30, getenv("HOLYWISP_SSH_KEY"));
	/* NULL entry means try default SSH config/agent before discovered key files. */
	keys[key_cnt++] = NULL;

	if (opts && opts->candidate_keys && opts->candidate_key_count > 0) {
		for (size_t i = 0; i < opts->candidate_key_count; i++) {
			add_unique_key(keys, &key_cnt, 32, opts->candidate_keys[i]);
		}
	} else {
		discover_ssh_keys(opts ? opts->home_dir : NULL, keys, &key_cnt, 32);
	}

	hw_backup_probe_fn probe = (opts && opts->probe_fn) ? opts->probe_fn : default_ssh_probe;
	void *pud = opts ? opts->probe_ud : NULL;
	const char *probe_base = "test -r /root/.config/divide-backup/restic-password && echo OK";

	for (size_t ti = 0; ti < target_cnt; ti++) {
		char remote_probe[1024];
		if (targets[ti].via_jump) {
			char qhost[300], qcmd[300];
			hw_backup_shell_quote(HW_BACKUP_DEFAULT_HOST, qhost, sizeof(qhost));
			hw_backup_shell_quote(probe_base, qcmd, sizeof(qcmd));
			snprintf(remote_probe, sizeof(remote_probe),
			         "ssh -o BatchMode=yes -o ConnectTimeout=5 %s %s", qhost, qcmd);
		} else {
			copy_str(remote_probe, sizeof(remote_probe), probe_base);
		}
		for (size_t ki = 0; ki < key_cnt; ki++) {
			char out_buf[256] = {0};
			int rc = probe(targets[ti].host, keys[ki], remote_probe, out_buf, sizeof(out_buf), pud);
			trim_ws(out_buf);
			size_t olen = strlen(out_buf);
			if (rc == 0 && olen >= 2 && strcmp(out_buf + olen - 2, "OK") == 0) {
				out->is_local = 0;
				copy_str(out->host, sizeof(out->host), targets[ti].host);
				if (keys[ki]) copy_str(out->identity_file, sizeof(out->identity_file), keys[ki]);
				out->via_wisp_baby = targets[ti].via_jump;
				for (size_t j = 0; j < key_cnt; j++) free(keys[j]);
				return 0;
			}
		}
	}

	for (size_t j = 0; j < key_cnt; j++) free(keys[j]);
	set_err(err, err_cap,
	        "Could not connect to divide backups via direct SSH or %s: no matching SSH key",
	        HW_BACKUP_DEFAULT_WISP_JUMP_HOST);
	return -1;
}

/* ---------- Live backup client ---------- */

typedef struct {
	char host[256];
	char ssh_key[512];
	int local;
	int conn_resolved;
	hw_backup_conn conn;
	char *snapshots_cache;
	time_t snapshots_cache_at;
} hw_backup_client;

static int client_ensure_conn(hw_backup_client *c, char *err, size_t err_cap) {
	if (c->conn_resolved) return 0;
	hw_backup_conn_opts opts;
	memset(&opts, 0, sizeof(opts));
	opts.host = c->host[0] ? c->host : NULL;
	opts.ssh_key = c->ssh_key[0] ? c->ssh_key : NULL;
	opts.local = c->local;
	if (hw_backup_resolve_connection(&opts, &c->conn, err, err_cap) != 0) return -1;
	c->conn_resolved = 1;
	return 0;
}

static void build_wrapped_remote_cmd(const hw_backup_conn *conn, const char *remote_cmd,
                                     hw_buf *out) {
	if (conn->via_wisp_baby) {
		char qhost[300];
		hw_backup_shell_quote(HW_BACKUP_DEFAULT_HOST, qhost, sizeof(qhost));
		buf_append_fmt(out, "ssh -o BatchMode=yes -o ConnectTimeout=10 %s ", qhost);
		hw_buf quoted = {0};
		buf_append_str(&quoted, "'");
		for (const char *p = remote_cmd; *p; p++) {
			if (*p == '\'')
				buf_append_str(&quoted, "'\\''");
			else
				hw_buf_append(&quoted, p, 1);
		}
		buf_append_str(&quoted, "'");
		hw_buf_append(out, quoted.data, quoted.len);
		hw_buf_free(&quoted);
	} else {
		buf_append_str(out, remote_cmd);
	}
}

static int client_run_remote_shell(hw_backup_client *c, const char *remote_cmd, hw_buf *stdout_out,
                                   hw_buf *stderr_out, char *err, size_t err_cap) {
	if (client_ensure_conn(c, err, err_cap) != 0) return -1;
	hw_buf wrapped = {0};
	build_wrapped_remote_cmd(&c->conn, remote_cmd, &wrapped);
	char *wrapped_cstr = dup_buf_str(&wrapped);
	hw_buf_free(&wrapped);
	if (!wrapped_cstr) return -1;

	const char *argv[20];
	int idx = 0;
	argv[idx++] = "ssh";
	argv[idx++] = "-o";
	argv[idx++] = "BatchMode=yes";
	argv[idx++] = "-o";
	argv[idx++] = "ConnectTimeout=10";
	argv[idx++] = "-o";
	argv[idx++] = "ServerAliveInterval=15";
	if (c->conn.identity_file[0]) {
		argv[idx++] = "-i";
		argv[idx++] = c->conn.identity_file;
		argv[idx++] = "-o";
		argv[idx++] = "IdentitiesOnly=yes";
	}
	argv[idx++] = c->conn.host;
	argv[idx++] = wrapped_cstr;
	argv[idx] = NULL;

	int rc = run_cmd_capture(argv, stdout_out, stderr_out, HW_BACKUP_MAX_BUF);
	free(wrapped_cstr);
	return rc;
}

static int client_run_restic(hw_backup_client *c, int argc, const char *const *args,
                             hw_buf *stdout_out, hw_buf *stderr_out, char *err, size_t err_cap) {
	if (client_ensure_conn(c, err, err_cap) != 0) return -1;
	if (c->conn.is_local) {
		const char *argv[32];
		int idx = 0;
		argv[idx++] = "restic";
		for (int i = 0; i < argc && idx < 30; i++) argv[idx++] = args[i];
		argv[idx] = NULL;
		return run_cmd_capture(argv, stdout_out, stderr_out, HW_BACKUP_MAX_BUF);
	}
	hw_buf cmd = {0};
	buf_append_fmt(&cmd, "%s restic", HW_BACKUP_REMOTE_RESTIC_ENV);
	for (int i = 0; i < argc; i++) {
		char q[2048];
		if (hw_backup_shell_quote(args[i], q, sizeof(q)) != 0) {
			hw_buf_free(&cmd);
			set_err(err, err_cap, "argument too long to quote");
			return -1;
		}
		buf_append_fmt(&cmd, " %s", q);
	}
	char *cmd_cstr = dup_buf_str(&cmd);
	hw_buf_free(&cmd);
	if (!cmd_cstr) return -1;
	int rc = client_run_remote_shell(c, cmd_cstr, stdout_out, stderr_out, err, err_cap);
	free(cmd_cstr);
	return rc;
}

static int client_stream_dump(hw_backup_client *c, const char *snapshot, const char *path,
                              int out_fd, uint64_t *bytes_out, char *err, size_t err_cap) {
	char snap[128], norm[1024];
	if (hw_backup_validate_snapshot_id(snapshot, snap, sizeof(snap)) != 0) {
		set_err(err, err_cap, "Invalid snapshot id: %s", snapshot ? snapshot : "");
		return -1;
	}
	if (hw_backup_normalize_path(path, norm, sizeof(norm)) != 0) {
		set_err(err, err_cap, "Invalid backup path: %s", path ? path : "");
		return -1;
	}
	if (client_ensure_conn(c, err, err_cap) != 0) return -1;
	if (c->conn.is_local) {
		const char *argv[] = {"restic", "dump", snap, norm, NULL};
		int rc = run_cmd_stream_to_fd(argv, out_fd, bytes_out, err, err_cap);
		if (rc != 0 && err && !err[0]) set_err(err, err_cap, "restic dump exited with code %d", rc);
		return rc == 0 ? 0 : -1;
	}
	char qsnap[300], qpath[2200];
	hw_backup_shell_quote(snap, qsnap, sizeof(qsnap));
	hw_backup_shell_quote(norm, qpath, sizeof(qpath));
	hw_buf rcmd = {0};
	buf_append_fmt(&rcmd, "%s restic dump %s %s", HW_BACKUP_REMOTE_RESTIC_ENV, qsnap, qpath);
	char *rcmd_s = dup_buf_str(&rcmd);
	hw_buf_free(&rcmd);
	hw_buf wrapped = {0};
	build_wrapped_remote_cmd(&c->conn, rcmd_s, &wrapped);
	free(rcmd_s);
	char *wrapped_s = dup_buf_str(&wrapped);
	hw_buf_free(&wrapped);

	const char *argv[20];
	int idx = 0;
	argv[idx++] = "ssh";
	argv[idx++] = "-o";
	argv[idx++] = "BatchMode=yes";
	argv[idx++] = "-o";
	argv[idx++] = "ConnectTimeout=10";
	argv[idx++] = "-o";
	argv[idx++] = "ServerAliveInterval=15";
	if (c->conn.identity_file[0]) {
		argv[idx++] = "-i";
		argv[idx++] = c->conn.identity_file;
		argv[idx++] = "-o";
		argv[idx++] = "IdentitiesOnly=yes";
	}
	argv[idx++] = c->conn.host;
	argv[idx++] = wrapped_s;
	argv[idx] = NULL;

	int rc = run_cmd_stream_to_fd(argv, out_fd, bytes_out, err, err_cap);
	free(wrapped_s);
	if (rc != 0 && err && !err[0]) set_err(err, err_cap, "restic dump exited with code %d", rc);
	return rc == 0 ? 0 : -1;
}

static int client_list_snapshots(void *ud, int force, char **out_json, char *err, size_t err_cap) {
	hw_backup_client *c = (hw_backup_client *)ud;
	time_t now = time(NULL);
	if (!force && c->snapshots_cache && now - c->snapshots_cache_at < HW_BACKUP_CACHE_TTL_SEC) {
		*out_json = dup_cstr(c->snapshots_cache);
		return *out_json ? 0 : -1;
	}
	const char *rargs[] = {"snapshots", "--json"};
	hw_buf ob = {0}, eb = {0};
	int rc = client_run_restic(c, 2, rargs, &ob, &eb, err, err_cap);
	if (rc != 0) {
		if (eb.len > 0 && err && !err[0]) {
			char *es = dup_buf_str(&eb);
			if (es) {
				trim_ws(es);
				set_err(err, err_cap, "%s", es);
				free(es);
			}
		} else if (err && !err[0]) {
			set_err(err, err_cap, "restic snapshots exited with code %d", rc);
		}
		hw_buf_free(&ob);
		hw_buf_free(&eb);
		return -1;
	}
	char *raw = dup_buf_str(&ob);
	hw_buf_free(&ob);
	hw_buf_free(&eb);
	if (!raw) return -1;

	free(c->snapshots_cache);
	c->snapshots_cache = dup_cstr(raw);
	c->snapshots_cache_at = now;
	*out_json = raw;
	return 0;
}

static int client_get_status(void *ud, char **out_json, char *err, size_t err_cap) {
	hw_backup_client *c = (hw_backup_client *)ud;
	if (c->local) {
		char *snaps = NULL;
		if (client_list_snapshots(c, 0, &snaps, err, err_cap) != 0) return -1;
		size_t count = 0;
		const char *p = j_skip_ws(snaps);
		if (p && *p == '[') {
			p = j_skip_ws(p + 1);
			while (*p && *p != ']') {
				if (*p == '{') count++;
				p = j_skip_value(p);
				if (!p) break;
				p = j_skip_ws(p);
				if (*p == ',') p++;
			}
		}
		const char *repo = getenv("RESTIC_REPOSITORY");
		if (!repo || !repo[0]) repo = "rclone:gdrive:divide-backups";
		hw_buf jb = {0};
		buf_append_str(&jb, "{\"mode\":\"local\",\"host\":\"local\",\"repository\":");
		buf_append_json_str(&jb, repo);
		buf_append_fmt(&jb,
		               ",\"status\":\"%s\",\"snapshotCount\":%zu,"
		               "\"timer\":null,\"remoteSize\":null,\"containerList\":[]}",
		               count > 0 ? "ok" : "unknown", count);
		free(snaps);
		*out_json = dup_buf_str(&jb);
		hw_buf_free(&jb);
		return *out_json ? 0 : -1;
	}

	const char *script =
	    "echo '@@STATUS@@'; cat /var/backups/divide-backup-status.json 2>/dev/null || echo '{}';"
	    "echo; echo '@@TIMER@@'; systemctl show divide-backup.timer "
	    "--property=ActiveState,NextElapseUSecRealtime --no-pager 2>/dev/null || true;"
	    "echo '@@RSIZE@@'; RCLONE_CONFIG=/root/.config/rclone/rclone.conf "
	    "rclone size gdrive:divide-backups --json 2>/dev/null || echo '{}'";
	hw_buf ob = {0}, eb = {0};
	int rc = client_run_remote_shell(c, script, &ob, &eb, err, err_cap);
	if (rc != 0) {
		if (err && !err[0]) set_err(err, err_cap, "failed to query backup status (exit %d)", rc);
		hw_buf_free(&ob);
		hw_buf_free(&eb);
		return -1;
	}
	char *raw = dup_buf_str(&ob);
	hw_buf_free(&ob);
	hw_buf_free(&eb);
	if (!raw) return -1;

	const char *s_mark = strstr(raw, "@@STATUS@@");
	const char *t_mark = strstr(raw, "@@TIMER@@");
	const char *r_mark = strstr(raw, "@@RSIZE@@");
	const char *status_body = s_mark ? s_mark + strlen("@@STATUS@@") : raw;
	size_t status_len = t_mark && t_mark > status_body ? (size_t)(t_mark - status_body)
	                                                   : strlen(status_body);
	while (status_len > 0 && isspace((unsigned char)status_body[status_len - 1])) status_len--;
	while (status_len > 0 && isspace((unsigned char)*status_body)) {
		status_body++;
		status_len--;
	}

	char active_state[64] = {0};
	char next_run[128] = {0};
	if (t_mark) {
		const char *tb = t_mark + strlen("@@TIMER@@");
		const char *te = r_mark && r_mark > tb ? r_mark : tb + strlen(tb);
		size_t tlen = (size_t)(te - tb);
		char *tcopy = malloc(tlen + 1);
		if (tcopy) {
			memcpy(tcopy, tb, tlen);
			tcopy[tlen] = '\0';
			const char *line = tcopy;
			while (*line) {
				const char *eol = strchr(line, '\n');
				size_t ll = eol ? (size_t)(eol - line) : strlen(line);
				if (ll > 12 && strncmp(line, "ActiveState=", 12) == 0) {
					size_t vl = ll - 12;
					if (vl >= sizeof(active_state)) vl = sizeof(active_state) - 1;
					memcpy(active_state, line + 12, vl);
					active_state[vl] = '\0';
					trim_ws(active_state);
				} else if (ll > 23 && strncmp(line, "NextElapseUSecRealtime=", 23) == 0) {
					size_t vl = ll - 23;
					if (vl >= sizeof(next_run)) vl = sizeof(next_run) - 1;
					memcpy(next_run, line + 23, vl);
					next_run[vl] = '\0';
					trim_ws(next_run);
				}
				if (!eol) break;
				line = eol + 1;
			}
			free(tcopy);
		}
	}

	uint64_t rcount = 0, rbytes = 0;
	int has_rsize = 0;
	if (r_mark) {
		const char *rb = j_skip_ws(r_mark + strlen("@@RSIZE@@"));
		if (*rb == '{') {
			if (j_obj_get_u64(rb, "bytes", &rbytes) == 0) {
				j_obj_get_u64(rb, "count", &rcount);
				has_rsize = 1;
			}
		}
	}

	hw_buf jb = {0};
	if (status_len >= 2 && status_body[0] == '{' && status_body[status_len - 1] == '}') {
		hw_buf_append(&jb, status_body, status_len - 1);
		if (status_len > 2) buf_append_str(&jb, ",");
	} else {
		buf_append_str(&jb, "{");
	}
	buf_append_str(&jb, "\"mode\":\"ssh\",\"timer\":{\"activeState\":");
	if (active_state[0])
		buf_append_json_str(&jb, active_state);
	else
		buf_append_str(&jb, "null");
	buf_append_str(&jb, ",\"nextRun\":");
	if (next_run[0])
		buf_append_json_str(&jb, next_run);
	else
		buf_append_str(&jb, "null");
	buf_append_str(&jb, "},\"remoteSize\":");
	if (has_rsize) {
		buf_append_fmt(&jb, "{\"count\":%llu,\"bytes\":%llu}", (unsigned long long)rcount,
		               (unsigned long long)rbytes);
	} else {
		buf_append_str(&jb, "null");
	}
	const char *id_base = NULL;
	if (c->conn.identity_file[0]) {
		const char *sl = strrchr(c->conn.identity_file, '/');
		id_base = sl ? sl + 1 : c->conn.identity_file;
	}
	buf_append_str(&jb, ",\"resolvedConnection\":{\"host\":");
	buf_append_json_str(&jb, c->conn.host);
	buf_append_fmt(&jb, ",\"viaWispBaby\":%s,\"identityFile\":",
	               c->conn.via_wisp_baby ? "true" : "false");
	if (id_base)
		buf_append_json_str(&jb, id_base);
	else
		buf_append_str(&jb, "null");
	buf_append_str(&jb, "}}");

	free(raw);
	*out_json = dup_buf_str(&jb);
	hw_buf_free(&jb);
	return *out_json ? 0 : -1;
}

static int client_list_dir_entries(hw_backup_client *c, const char *snapshot, const char *dir_path,
                                   hw_backup_entry **out_entries, size_t *out_count,
                                   char *out_short_id, size_t short_cap, char *err,
                                   size_t err_cap) {
	char snap[128], norm[1024];
	if (hw_backup_validate_snapshot_id(snapshot, snap, sizeof(snap)) != 0) {
		set_err(err, err_cap, "Invalid snapshot id: %s", snapshot ? snapshot : "");
		return -1;
	}
	if (hw_backup_normalize_path(dir_path, norm, sizeof(norm)) != 0) {
		set_err(err, err_cap, "Invalid backup path: %s", dir_path ? dir_path : "");
		return -1;
	}

	copy_str(out_short_id, short_cap, snap);

	/* Collect snapshot root paths from cached/live snapshot metadata. */
	char *snaps_json = NULL;
	char *snap_paths[128];
	size_t sp_cnt = 0;
	if (client_list_snapshots(c, 0, &snaps_json, err, err_cap) == 0 && snaps_json) {
		const char *p = j_skip_ws(snaps_json);
		if (p && *p == '[') {
			p = j_skip_ws(p + 1);
			while (*p && *p != ']') {
				if (*p == '{') {
					char sid[128] = {0}, sshort[32] = {0};
					j_obj_get_str(p, "id", sid, sizeof(sid));
					j_obj_get_str(p, "short_id", sshort, sizeof(sshort));
					if (!sshort[0] && sid[0]) {
						size_t sl = strlen(sid) < 8 ? strlen(sid) : 8;
						memcpy(sshort, sid, sl);
						sshort[sl] = '\0';
					}
					int match = (strcmp(snap, "latest") == 0) || (strcmp(sid, snap) == 0) ||
					            (strcmp(sshort, snap) == 0) ||
					            (strncmp(sid, snap, strlen(snap)) == 0);
					if (match) {
						if (sshort[0]) copy_str(out_short_id, short_cap, sshort);
						const char *pa = j_obj_find(p, "paths");
						if (pa && *pa == '[') {
							const char *q = j_skip_ws(pa + 1);
							while (*q && *q != ']' && sp_cnt < 128) {
								char pv[1024] = {0};
								const char *next = j_parse_str_raw(q, pv, sizeof(pv));
								if (!next) break;
								snap_paths[sp_cnt++] = dup_cstr(pv);
								q = j_skip_ws(next);
								if (*q == ',') q++;
							}
						}
						break;
					}
				}
				p = j_skip_value(p);
				if (!p) break;
				p = j_skip_ws(p);
				if (*p == ',') p++;
			}
		}
		free(snaps_json);
	}

	int rc = 0;
	if (strcmp(norm, "/") == 0) {
		rc = hw_backup_parse_ls_output("", "/", (const char *const *)snap_paths, sp_cnt,
		                               out_entries, out_count);
	} else {
		const char *rargs[] = {"ls", snap, "--json", norm};
		hw_buf ob = {0}, eb = {0};
		int rrc = client_run_restic(c, 4, rargs, &ob, &eb, err, err_cap);
		if (rrc != 0) {
			if (err && !err[0]) set_err(err, err_cap, "restic ls exited with code %d", rrc);
			hw_buf_free(&ob);
			hw_buf_free(&eb);
			rc = -1;
		} else {
			char *raw = dup_buf_str(&ob);
			hw_buf_free(&ob);
			hw_buf_free(&eb);
			rc = hw_backup_parse_ls_output(raw ? raw : "", norm, (const char *const *)snap_paths,
			                               sp_cnt, out_entries, out_count);
			free(raw);
		}
	}

	for (size_t i = 0; i < sp_cnt; i++) free(snap_paths[i]);
	return rc;
}

static int client_list_dir_json(void *ud, const char *snap, const char *path, int force,
                                char **out_json, char *err, size_t err_cap) {
	(void)force;
	hw_backup_client *c = (hw_backup_client *)ud;
	hw_backup_entry *entries = NULL;
	size_t cnt = 0;
	char short_id[128] = {0};
	char norm[1024];
	if (hw_backup_normalize_path(path ? path : "/", norm, sizeof(norm)) != 0) {
		set_err(err, err_cap, "Invalid backup path: %s", path ? path : "");
		return -1;
	}
	if (client_list_dir_entries(c, snap, norm, &entries, &cnt, short_id, sizeof(short_id), err,
	                            err_cap) != 0) {
		return -1;
	}
	hw_buf jb = {0};
	buf_append_str(&jb, "{\"snapshot\":");
	buf_append_json_str(&jb, short_id);
	buf_append_str(&jb, ",\"path\":");
	buf_append_json_str(&jb, norm);
	buf_append_str(&jb, ",\"entries\":[");
	for (size_t i = 0; i < cnt; i++) {
		if (i > 0) buf_append_str(&jb, ",");
		buf_append_str(&jb, "{\"name\":");
		buf_append_json_str(&jb, entries[i].name);
		buf_append_str(&jb, ",\"path\":");
		buf_append_json_str(&jb, entries[i].path);
		buf_append_str(&jb, ",\"type\":");
		buf_append_json_str(&jb, entries[i].type);
		buf_append_fmt(&jb, ",\"size\":%llu,\"mtime\":", (unsigned long long)entries[i].size);
		if (entries[i].mtime[0])
			buf_append_json_str(&jb, entries[i].mtime);
		else
			buf_append_str(&jb, "null");
		buf_append_str(&jb, ",\"mode\":");
		buf_append_json_str(&jb, entries[i].mode);
		buf_append_str(&jb, "}");
	}
	buf_append_str(&jb, "]}");
	free(entries);
	*out_json = dup_buf_str(&jb);
	hw_buf_free(&jb);
	return *out_json ? 0 : -1;
}

static int client_find_files_json(void *ud, const char *snap_in, const char *query_in,
                                  char **out_json, char *err, size_t err_cap) {
	hw_backup_client *c = (hw_backup_client *)ud;
	char snap[128], pat[300];
	if (hw_backup_validate_snapshot_id(snap_in, snap, sizeof(snap)) != 0) {
		set_err(err, err_cap, "Invalid snapshot id: %s", snap_in ? snap_in : "");
		return -1;
	}
	if (hw_backup_validate_search_pattern(query_in, pat, sizeof(pat)) != 0) {
		set_err(err, err_cap, "Invalid search pattern");
		return -1;
	}
	const char *rargs[] = {"find", "--json", "-s", snap, pat};
	hw_buf ob = {0}, eb = {0};
	int rc = client_run_restic(c, 5, rargs, &ob, &eb, err, err_cap);
	if (rc != 0) {
		if (err && !err[0]) set_err(err, err_cap, "restic find exited with code %d", rc);
		hw_buf_free(&ob);
		hw_buf_free(&eb);
		return -1;
	}
	char *raw = dup_buf_str(&ob);
	hw_buf_free(&ob);
	hw_buf_free(&eb);
	hw_backup_find_match *matches = NULL;
	size_t cnt = 0;
	hw_backup_parse_find_output(raw ? raw : "", &matches, &cnt);
	free(raw);

	hw_buf jb = {0};
	buf_append_str(&jb, "{\"snapshot\":");
	buf_append_json_str(&jb, snap);
	buf_append_str(&jb, ",\"query\":");
	buf_append_json_str(&jb, pat);
	buf_append_str(&jb, ",\"matches\":[");
	for (size_t i = 0; i < cnt; i++) {
		if (i > 0) buf_append_str(&jb, ",");
		buf_append_str(&jb, "{\"path\":");
		buf_append_json_str(&jb, matches[i].path);
		buf_append_str(&jb, ",\"type\":");
		buf_append_json_str(&jb, matches[i].type);
		buf_append_fmt(&jb, ",\"size\":%llu,\"mtime\":", (unsigned long long)matches[i].size);
		if (matches[i].mtime[0])
			buf_append_json_str(&jb, matches[i].mtime);
		else
			buf_append_str(&jb, "null");
		buf_append_str(&jb, ",\"mode\":");
		buf_append_json_str(&jb, matches[i].mode);
		buf_append_str(&jb, "}");
	}
	buf_append_str(&jb, "]}");
	free(matches);
	*out_json = dup_buf_str(&jb);
	hw_buf_free(&jb);
	return *out_json ? 0 : -1;
}

static int client_preview_file_json(void *ud, const char *snap_in, const char *path_in,
                                    size_t max_bytes, char **out_json, char *err, size_t err_cap) {
	hw_backup_client *c = (hw_backup_client *)ud;
	char snap[128], norm[1024];
	if (hw_backup_validate_snapshot_id(snap_in, snap, sizeof(snap)) != 0) {
		set_err(err, err_cap, "Invalid snapshot id");
		return -1;
	}
	if (hw_backup_normalize_path(path_in, norm, sizeof(norm)) != 0) {
		set_err(err, err_cap, "Invalid backup path");
		return -1;
	}
	if (max_bytes == 0) max_bytes = HW_BACKUP_PREVIEW_BYTES;
	int pfd[2];
	if (pipe(pfd) != 0) return -1;
	uint64_t total = 0;
	int rc = client_stream_dump(c, snap, norm, pfd[1], &total, err, err_cap);
	close(pfd[1]);
	hw_buf data = {0};
	char tmp[16384];
	int truncated = 0;
	for (;;) {
		ssize_t r = read(pfd[0], tmp, sizeof(tmp));
		if (r <= 0) break;
		if (data.len + (size_t)r > max_bytes) {
			size_t rem = max_bytes - data.len;
			if (rem > 0) hw_buf_append(&data, tmp, rem);
			truncated = 1;
			break;
		}
		hw_buf_append(&data, tmp, (size_t)r);
	}
	close(pfd[0]);
	if (rc != 0 && !truncated) {
		hw_buf_free(&data);
		return -1;
	}
	int is_bin = 0;
	if (data.len > 0 && memchr(data.data, 0, data.len) != NULL) is_bin = 1;
	hw_buf jb = {0};
	buf_append_str(&jb, "{\"snapshot\":");
	buf_append_json_str(&jb, snap);
	buf_append_str(&jb, ",\"path\":");
	buf_append_json_str(&jb, norm);
	buf_append_fmt(&jb, ",\"size\":%zu,\"truncated\":%s,\"isBinary\":%s,\"text\":", data.len,
	               truncated ? "true" : "false", is_bin ? "true" : "false");
	if (is_bin) {
		buf_append_str(&jb, "\"\"");
	} else {
		buf_append_json_bytes(&jb, (const char *)data.data, data.len);
	}
	buf_append_str(&jb, "}");
	hw_buf_free(&data);
	*out_json = dup_buf_str(&jb);
	hw_buf_free(&jb);
	return *out_json ? 0 : -1;
}

static int client_stream_file_cb(void *ud, const char *snap, const char *path, int out_fd,
                                 char *err, size_t err_cap) {
	hw_backup_client *c = (hw_backup_client *)ud;
	return client_stream_dump(c, snap, path, out_fd, NULL, err, err_cap);
}

static int client_check_repo_json(void *ud, const char *subset_in, char **out_json, char *err,
                                  size_t err_cap) {
	hw_backup_client *c = (hw_backup_client *)ud;
	char subset[64] = {0};
	if (subset_in && subset_in[0]) {
		if (hw_backup_validate_read_data_subset(subset_in, subset, sizeof(subset)) != 0) {
			set_err(err, err_cap, "Invalid read-data-subset: %s", subset_in);
			return -1;
		}
	}
	char subset_arg[96];
	const char *rargs[2];
	int rargc = 1;
	rargs[0] = "check";
	if (subset[0]) {
		snprintf(subset_arg, sizeof(subset_arg), "--read-data-subset=%s", subset);
		rargs[rargc++] = subset_arg;
	}
	hw_buf ob = {0}, eb = {0};
	int rc = client_run_restic(c, rargc, rargs, &ob, &eb, err, err_cap);
	hw_buf comb = {0};
	if (ob.len > 0) hw_buf_append(&comb, ob.data, ob.len);
	if (eb.len > 0) hw_buf_append(&comb, eb.data, eb.len);
	hw_buf_free(&ob);
	hw_buf_free(&eb);
	char *out_s = dup_buf_str(&comb);
	hw_buf_free(&comb);
	if (out_s) trim_ws(out_s);
	hw_buf jb = {0};
	buf_append_fmt(&jb, "{\"ok\":%s,\"output\":", rc == 0 ? "true" : "false");
	buf_append_json_str(&jb, out_s ? out_s : "");
	buf_append_str(&jb, "}");
	free(out_s);
	*out_json = dup_buf_str(&jb);
	hw_buf_free(&jb);
	return rc == 0 ? 0 : -1;
}

/* ---------- Text renderers ---------- */

int hw_backup_render_status_text(const char *status_json, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	out[0] = '\0';
	const char *p = status_json ? j_skip_ws(status_json) : NULL;
	if (!p || *p != '{') {
		snprintf(out, cap, "No backup status available.\n");
		return 0;
	}

	char host[128] = {0}, repo[256] = {0}, status[64] = {0}, snap_id[128] = {0};
	char finished[128] = {0};
	uint64_t snap_count = 0, total_proc = 0, added_packed = 0, dur_sec = 0;
	int has_proc = 0, has_added = 0, has_dur = 0;

	j_obj_get_str(p, "host", host, sizeof(host));
	j_obj_get_str(p, "repository", repo, sizeof(repo));
	j_obj_get_str(p, "status", status, sizeof(status));
	j_obj_get_str(p, "snapshotId", snap_id, sizeof(snap_id));
	j_obj_get_u64(p, "snapshotCount", &snap_count);
	j_obj_get_str(p, "finishedAt", finished, sizeof(finished));
	if (j_obj_get_u64(p, "durationSec", &dur_sec) == 0) has_dur = 1;
	if (j_obj_get_u64(p, "totalBytesProcessed", &total_proc) == 0) has_proc = 1;
	if (j_obj_get_u64(p, "dataAddedPackedBytes", &added_packed) == 0) has_added = 1;

	char short_snap[16] = "none";
	if (snap_id[0]) {
		size_t n = strlen(snap_id) < 8 ? strlen(snap_id) : 8;
		memcpy(short_snap, snap_id, n);
		short_snap[n] = '\0';
	}
	char proc_s[32] = "n/a", added_s[32] = "n/a", dur_s[32] = "n/a";
	if (has_proc) hw_backup_format_bytes(total_proc, proc_s, sizeof(proc_s));
	if (has_added) hw_backup_format_bytes(added_packed, added_s, sizeof(added_s));
	if (has_dur) snprintf(dur_s, sizeof(dur_s), "%llus", (unsigned long long)dur_sec);

	hw_buf b = {0};
	buf_append_fmt(&b,
	               "holyWisp Backup Status (%s)\n"
	               "  Repository : %s\n"
	               "  Status     : %s\n"
	               "  Snapshot   : %s (%llu total)\n"
	               "  Finished   : %s\n"
	               "  Duration   : %s\n"
	               "  Processed  : %s\n"
	               "  Added      : %s\n",
	               host[0] ? host : "divide", repo[0] ? repo : "gdrive:divide-backups",
	               status[0] ? status : "unknown", short_snap, (unsigned long long)snap_count,
	               finished[0] ? finished : "unknown", dur_s, proc_s, added_s);

	const char *rsize = j_obj_find(p, "remoteSize");
	if (rsize && *rsize == '{') {
		uint64_t rbytes = 0, rcnt = 0;
		if (j_obj_get_u64(rsize, "bytes", &rbytes) == 0) {
			int has_cnt = (j_obj_get_u64(rsize, "count", &rcnt) == 0);
			char rs[32];
			hw_backup_format_bytes(rbytes, rs, sizeof(rs));
			if (has_cnt)
				buf_append_fmt(&b, "  Drive Size : %s (%llu objects)\n", rs,
				               (unsigned long long)rcnt);
			else
				buf_append_fmt(&b, "  Drive Size : %s (? objects)\n", rs);
		}
	}

	const char *rc = j_obj_find(p, "resolvedConnection");
	if (rc && *rc == '{') {
		char rhost[128] = {0}, rkey[128] = {0};
		j_obj_get_str(rc, "host", rhost, sizeof(rhost));
		j_obj_get_str(rc, "identityFile", rkey, sizeof(rkey));
		const char *via_p = j_obj_find(rc, "viaWispBaby");
		int via = (via_p && strncmp(via_p, "true", 4) == 0);
		if (via) {
			buf_append_fmt(&b, "  Connection : %s -> %s (key: %s)\n", rhost,
			               HW_BACKUP_DEFAULT_HOST, rkey[0] ? rkey : "default/agent");
		} else {
			buf_append_fmt(&b, "  Connection : %s (key: %s)\n", rhost,
			               rkey[0] ? rkey : "default/agent");
		}
	}

	const char *timer = j_obj_find(p, "timer");
	if (timer && *timer == '{') {
		char ast[64] = {0}, nr[128] = {0};
		j_obj_get_str(timer, "activeState", ast, sizeof(ast));
		j_obj_get_str(timer, "nextRun", nr, sizeof(nr));
		if (ast[0]) {
			if (nr[0])
				buf_append_fmt(&b, "  Timer      : %s (next: %s)\n", ast, nr);
			else
				buf_append_fmt(&b, "  Timer      : %s\n", ast);
		}
	}

	const char *terpdb = j_obj_find(p, "terpdb");
	if (terpdb && *terpdb == '{') {
		char tst[64] = {0};
		uint64_t tbytes = 0;
		j_obj_get_str(terpdb, "status", tst, sizeof(tst));
		j_obj_get_u64(terpdb, "bytes", &tbytes);
		char ts[32];
		hw_backup_format_bytes(tbytes, ts, sizeof(ts));
		buf_append_fmt(&b, "  terp.db    : %s (%s)\n", tst, ts);
	}

	const char *cts = j_obj_find(p, "containerList");
	if (cts && *cts == '[') {
		const char *it = j_skip_ws(cts + 1);
		if (*it == '{') {
			buf_append_str(&b, "\n  Containers:\n");
			while (*it && *it != ']') {
				if (*it == '{') {
					uint64_t vmid = 0, staged = 0, cdur = 0;
					char cname[64] = {0}, cst[32] = {0};
					j_obj_get_u64(it, "vmid", &vmid);
					j_obj_get_str(it, "name", cname, sizeof(cname));
					j_obj_get_str(it, "status", cst, sizeof(cst));
					j_obj_get_u64(it, "stagedBytes", &staged);
					j_obj_get_u64(it, "durationSec", &cdur);
					char ssz[32];
					hw_backup_format_bytes(staged, ssz, sizeof(ssz));
					buf_append_fmt(&b, "    CT %-3llu %-10s %-7s %10s  %llus\n",
					               (unsigned long long)vmid, cname, cst, ssz,
					               (unsigned long long)cdur);
				}
				it = j_skip_value(it);
				if (!it) break;
				it = j_skip_ws(it);
				if (*it == ',') it++;
			}
		}
	}

	size_t n = b.len < cap - 1 ? b.len : cap - 1;
	if (n > 0) memcpy(out, b.data, n);
	out[n] = '\0';
	hw_buf_free(&b);
	return 0;
}

int hw_backup_render_snapshots_text(const char *snapshots_json, char *out, size_t cap) {
	if (!out || cap == 0) return -1;
	out[0] = '\0';
	const char *p = snapshots_json ? j_skip_ws(snapshots_json) : NULL;
	if (!p || *p != '[') {
		snprintf(out, cap, "No snapshots found.\n");
		return 0;
	}
	const char *it = j_skip_ws(p + 1);
	if (*it == ']') {
		snprintf(out, cap, "No snapshots found.\n");
		return 0;
	}
	hw_buf b = {0};
	buf_append_str(&b, "ID        TIME                  HOST    TAGS          SIZE\n");
	while (*it && *it != ']') {
		if (*it == '{') {
			char id[128] = {0}, short_id[32] = {0}, tstr[64] = {0}, host[64] = {0};
			char tags[128] = {0}, sz_s[32] = {0};
			j_obj_get_str(it, "id", id, sizeof(id));
			j_obj_get_str(it, "short_id", short_id, sizeof(short_id));
			if (!short_id[0]) j_obj_get_str(it, "shortId", short_id, sizeof(short_id));
			if (!short_id[0] && id[0]) {
				size_t sl = strlen(id) < 8 ? strlen(id) : 8;
				memcpy(short_id, id, sl);
				short_id[sl] = '\0';
			}
			j_obj_get_str(it, "time", tstr, sizeof(tstr));
			for (size_t i = 0; tstr[i]; i++) {
				if (tstr[i] == 'T') tstr[i] = ' ';
			}
			if (strlen(tstr) > 19) tstr[19] = '\0';
			j_obj_get_str(it, "hostname", host, sizeof(host));
			const char *ta = j_obj_find(it, "tags");
			if (ta && *ta == '[') {
				const char *q = j_skip_ws(ta + 1);
				size_t tpos = 0;
				while (*q && *q != ']') {
					char tv[64] = {0};
					const char *next = j_parse_str_raw(q, tv, sizeof(tv));
					if (!next) break;
					if (tpos > 0 && tpos + 1 < sizeof(tags)) tags[tpos++] = ',';
					size_t tl = strlen(tv);
					if (tpos + tl >= sizeof(tags)) tl = sizeof(tags) - 1 - tpos;
					memcpy(tags + tpos, tv, tl);
					tpos += tl;
					tags[tpos] = '\0';
					q = j_skip_ws(next);
					if (*q == ',') q++;
				}
			}
			const char *sum = j_obj_find(it, "summary");
			if (sum && *sum == '{') {
				uint64_t proc = 0;
				if (j_obj_get_u64(sum, "total_bytes_processed", &proc) == 0) {
					hw_backup_format_bytes(proc, sz_s, sizeof(sz_s));
				}
			}
			buf_append_fmt(&b, "%-8s  %-19s   %-7s %-13s %s\n", short_id, tstr, host, tags, sz_s);
		}
		it = j_skip_value(it);
		if (!it) break;
		it = j_skip_ws(it);
		if (*it == ',') it++;
	}
	size_t n = b.len < cap - 1 ? b.len : cap - 1;
	if (n > 0) memcpy(out, b.data, n);
	out[n] = '\0';
	hw_buf_free(&b);
	return 0;
}

/* ---------- Explorer HTML UI ---------- */

static const char k_explorer_html_part1[] =
    "<!doctype html>\n"
    "<html lang=\"en\">\n"
    "<head>\n"
    "<meta charset=\"utf-8\" />\n"
    "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\" />\n"
    "<title>holyWisp Backup Explorer</title>\n"
    "<style>\n"
    "  :root { --bg:#0f1117; --panel:#161922; --panel-2:#1d2230; --border:#2a3142; --fg:#e6ebf5;"
    " --muted:#8f9bb3; --accent:#7aa2f7; --ok:#3fb950; --err:#f85149;"
    " --mono:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace; }\n"
    "  * { box-sizing:border-box; }\n"
    "  html,body { margin:0; height:100%; background:var(--bg); color:var(--fg);"
    " font:13px/1.45 system-ui,-apple-system,sans-serif; }\n"
    "  .app { display:flex; flex-direction:column; height:100%; }\n"
    "  header { display:flex; align-items:center; gap:12px; padding:10px 14px;"
    " background:var(--panel); border-bottom:1px solid var(--border); flex-wrap:wrap; }\n"
    "  .brand { font-weight:700; font-size:14px; display:flex; align-items:center; gap:8px; }\n"
    "  .badge { display:inline-flex; padding:2px 8px; border-radius:999px; font-size:11px;"
    " font-weight:600; background:var(--panel-2); border:1px solid var(--border); color:var(--muted); }\n"
    "  .badge.ok { color:var(--ok); border-color:rgba(63,185,80,0.4); }\n"
    "  .badge.err { color:var(--err); border-color:rgba(248,81,73,0.4); }\n"
    "  .spacer { flex:1; }\n"
    "  select,input,button { background:var(--panel-2); color:var(--fg);"
    " border:1px solid var(--border); border-radius:6px; padding:6px 10px; font:inherit; }\n"
    "  button { cursor:pointer; }\n"
    "  button.primary { background:rgba(122,162,247,0.16); border-color:rgba(122,162,247,0.5);"
    " color:var(--accent); }\n"
    "  .chips { display:flex; gap:6px; padding:6px 14px; background:var(--panel);"
    " border-bottom:1px solid var(--border); flex-wrap:wrap; font-size:11px; }\n"
    "  .chip { padding:2px 8px; border-radius:4px; background:var(--panel-2);"
    " border:1px solid var(--border); color:var(--muted); }\n"
    "  .chip.ok { border-color:rgba(63,185,80,0.35); color:var(--fg); }\n"
    "  .main { display:grid; grid-template-columns:220px 1fr 42%; flex:1; min-height:0; }\n"
    "  aside { background:var(--panel); border-right:1px solid var(--border);"
    " overflow-y:auto; padding:10px; }\n"
    "  aside h3 { margin:8px 6px 4px; font-size:11px; text-transform:uppercase; color:var(--muted); }\n"
    "  .nav-btn { display:block; width:100%; text-align:left; border:0; background:transparent;"
    " padding:6px 8px; border-radius:6px; color:var(--fg); }\n";

static const char k_explorer_html_part2[] =
    "  .browser { display:flex; flex-direction:column; min-width:0; min-height:0;"
    " border-right:1px solid var(--border); }\n"
    "  .toolbar { display:flex; gap:8px; align-items:center; padding:8px 12px;"
    " border-bottom:1px solid var(--border); background:var(--panel); }\n"
    "  .crumbs { display:flex; align-items:center; gap:4px; flex:1; overflow-x:auto;"
    " font-family:var(--mono); font-size:12px; }\n"
    "  .crumb { border:0; background:transparent; padding:2px 4px; color:var(--accent); }\n"
    "  .table-wrap { flex:1; overflow:auto; }\n"
    "  table { width:100%; border-collapse:collapse; }\n"
    "  th,td { text-align:left; padding:7px 12px; border-bottom:1px solid rgba(42,49,66,0.55);"
    " white-space:nowrap; }\n"
    "  td.name { white-space:normal; word-break:break-all; width:100%; }\n"
    "  .link { color:var(--accent); cursor:pointer; text-decoration:none; }\n"
    "  .link.file { color:var(--fg); }\n"
    "  .mono { font-family:var(--mono); font-size:12px; }\n"
    "  .muted { color:var(--muted); }\n"
    "  .preview { display:flex; flex-direction:column; min-width:0; min-height:0; }\n"
    "  .preview-head { display:flex; align-items:center; gap:8px; padding:8px 12px;"
    " background:var(--panel); border-bottom:1px solid var(--border); }\n"
    "  .preview-path { flex:1; overflow:hidden; text-overflow:ellipsis; white-space:nowrap;"
    " font-family:var(--mono); font-size:12px; }\n"
    "  pre { margin:0; padding:12px; flex:1; overflow:auto; font-family:var(--mono);"
    " font-size:12px; line-height:1.5; white-space:pre-wrap; word-break:break-word; }\n"
    "  .empty { padding:24px; color:var(--muted); }\n"
    "</style>\n"
    "</head>\n"
    "<body>\n"
    "<div class=\"app\">\n"
    "  <header>\n"
    "    <div class=\"brand\">holyWisp Backup Explorer <span id=\"statusBadge\" class=\"badge\">loading</span></div>\n"
    "    <span id=\"metaText\" class=\"muted mono\"></span><span class=\"spacer\"></span>\n"
    "    <select id=\"snapSelect\" title=\"Select snapshot\"></select>\n"
    "    <button id=\"checkBtn\" class=\"primary\" type=\"button\">Verify Repo</button>\n"
    "    <button id=\"refreshBtn\" type=\"button\">Refresh</button>\n"
    "  </header>\n"
    "  <div id=\"chips\" class=\"chips\"></div>\n"
    "  <div class=\"main\">\n"
    "    <aside id=\"sidebar\"></aside>\n"
    "    <section class=\"browser\">\n"
    "      <div class=\"toolbar\">\n"
    "        <div id=\"crumbs\" class=\"crumbs\"></div>\n"
    "        <form id=\"searchForm\" style=\"display:flex;gap:6px;\">\n"
    "          <input id=\"searchInput\" type=\"search\" placeholder=\"Find files\" style=\"width:210px;\" />\n"
    "          <button type=\"submit\">Find</button>\n"
    "        </form>\n"
    "      </div>\n"
    "      <div class=\"table-wrap\"><table><thead><tr><th>Name</th><th>Size</th><th>Modified</th><th>Actions</th></tr></thead>"
    "      <tbody id=\"rows\"></tbody></table></div>\n"
    "    </section>\n"
    "    <section class=\"preview\">\n"
    "      <div class=\"preview-head\">\n"
    "        <div id=\"previewPath\" class=\"preview-path muted\">Select a file to decrypt and preview</div>\n"
    "        <button id=\"copyBtn\" type=\"button\" disabled>Copy</button>\n"
    "        <a id=\"downloadLink\" href=\"#\" style=\"display:none;\"><button class=\"primary\" type=\"button\">Download</button></a>\n"
    "      </div>\n"
    "      <pre id=\"previewBody\" class=\"empty\">Decrypted bytes stream directly from restic on demand.</pre>\n"
    "    </section>\n"
    "  </div>\n"
    "</div>\n"
    "</body>\n"
    "</html>\n";

/* ---------- Embedded HTTP Explorer Server ---------- */

struct hw_backup_server {
	int listen_fd;
	int port;
	char bind_addr[128];
	const hw_backup_backend *backend;
	hw_backup_client *owned_client;
	hw_backup_backend owned_backend;
};

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return 10 + c - 'a';
	if (c >= 'A' && c <= 'F') return 10 + c - 'A';
	return -1;
}

static void url_decode(const char *src, size_t len, char *out, size_t cap) {
	size_t pos = 0;
	for (size_t i = 0; i < len && pos + 1 < cap; i++) {
		if (src[i] == '+') {
			out[pos++] = ' ';
		} else if (src[i] == '%' && i + 2 < len) {
			int hi = hex_val(src[i + 1]);
			int lo = hex_val(src[i + 2]);
			if (hi >= 0 && lo >= 0) {
				out[pos++] = (char)((hi << 4) | lo);
				i += 2;
				continue;
			}
			out[pos++] = src[i];
		} else {
			out[pos++] = src[i];
		}
	}
	out[pos] = '\0';
}

static int query_get_param(const char *query, const char *key, char *out, size_t cap) {
	if (out && cap > 0) out[0] = '\0';
	if (!query || !key) return -1;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t plen = amp ? (size_t)(amp - p) : strlen(p);
		const char *eq = memchr(p, '=', plen);
		if (eq && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
			url_decode(eq + 1, plen - klen - 1, out, cap);
			return 0;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return -1;
}

static void write_all(int fd, const void *data, size_t len) {
	const char *p = (const char *)data;
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, p + off, len - off);
		if (w <= 0) {
			if (w < 0 && errno == EINTR) continue;
			break;
		}
		off += (size_t)w;
	}
}

static void send_http_response(int fd, int status, const char *reason, const char *ctype,
                               const void *body, size_t body_len, const char *extra_hdr) {
	char hdr[1024];
	int hlen = snprintf(hdr, sizeof(hdr),
	                    "HTTP/1.1 %d %s\r\n"
	                    "Content-Type: %s\r\n"
	                    "Cache-Control: no-store\r\n"
	                    "Connection: close\r\n"
	                    "%s"
	                    "Content-Length: %zu\r\n\r\n",
	                    status, reason, ctype, extra_hdr ? extra_hdr : "", body_len);
	if (hlen > 0) write_all(fd, hdr, (size_t)hlen);
	if (body && body_len > 0) write_all(fd, body, body_len);
}

static void send_http_json_err(int fd, int status, const char *reason, const char *msg) {
	hw_buf b = {0};
	buf_append_str(&b, "{\"error\":");
	buf_append_json_str(&b, msg ? msg : reason);
	buf_append_str(&b, "}");
	send_http_response(fd, status, reason, "application/json; charset=utf-8", b.data, b.len, NULL);
	hw_buf_free(&b);
}

static void sanitize_filename(const char *path, char *out, size_t cap) {
	const char *slash = strrchr(path, '/');
	const char *base = (slash && slash[1]) ? slash + 1 : "backup-root";
	size_t pos = 0;
	for (const char *p = base; *p && pos + 1 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c) || c == '.' || c == '_' || c == '-')
			out[pos++] = (char)c;
		else
			out[pos++] = '_';
	}
	if (pos == 0) {
		copy_str(out, cap, "backup-root");
		return;
	}
	out[pos] = '\0';
}

static void handle_http_client(hw_backup_server *srv, int cfd) {
	char req[8192];
	ssize_t n = read(cfd, req, sizeof(req) - 1);
	if (n <= 0) {
		close(cfd);
		return;
	}
	req[n] = '\0';

	char method[16] = {0}, target[2048] = {0};
	if (sscanf(req, "%15s %2047s", method, target) != 2) {
		send_http_json_err(cfd, 400, "Bad Request", "Malformed request line");
		close(cfd);
		return;
	}

	char path[1024] = {0}, query[1024] = {0};
	char *qmark = strchr(target, '?');
	if (qmark) {
		size_t plen = (size_t)(qmark - target);
		if (plen >= sizeof(path)) plen = sizeof(path) - 1;
		memcpy(path, target, plen);
		path[plen] = '\0';
		copy_str(query, sizeof(query), qmark + 1);
	} else {
		copy_str(path, sizeof(path), target);
	}

	const hw_backup_backend *be = srv->backend;
	char err[512] = {0};

	if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
		size_t len1 = sizeof(k_explorer_html_part1) - 1;
		size_t len2 = sizeof(k_explorer_html_part2) - 1;
		send_http_response(cfd, 200, "OK", "text/html; charset=utf-8", NULL, len1 + len2, NULL);
		write_all(cfd, k_explorer_html_part1, len1);
		write_all(cfd, k_explorer_html_part2, len2);
		close(cfd);
		return;
	}

	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/status") == 0) {
		char *json = NULL;
		if (be->get_status_json && be->get_status_json(be->ud, &json, err, sizeof(err)) == 0 &&
		    json) {
			send_http_response(cfd, 200, "OK", "application/json; charset=utf-8", json,
			                   strlen(json), NULL);
			free(json);
		} else {
			send_http_json_err(cfd, 400, "Bad Request", err[0] ? err : "status failed");
		}
		close(cfd);
		return;
	}

	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/snapshots") == 0) {
		char force_s[16] = {0};
		query_get_param(query, "force", force_s, sizeof(force_s));
		int force = (strcmp(force_s, "1") == 0);
		char *json = NULL;
		if (be->list_snapshots_json &&
		    be->list_snapshots_json(be->ud, force, &json, err, sizeof(err)) == 0 && json) {
			hw_buf jb = {0};
			buf_append_str(&jb, "{\"snapshots\":");
			buf_append_str(&jb, json);
			buf_append_str(&jb, "}");
			send_http_response(cfd, 200, "OK", "application/json; charset=utf-8", jb.data, jb.len,
			                   NULL);
			hw_buf_free(&jb);
			free(json);
		} else {
			send_http_json_err(cfd, 400, "Bad Request", err[0] ? err : "snapshots failed");
		}
		close(cfd);
		return;
	}

	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/ls") == 0) {
		char snap_raw[128] = "latest", p_raw[1024] = "/", force_s[16] = {0};
		query_get_param(query, "snapshot", snap_raw, sizeof(snap_raw));
		query_get_param(query, "path", p_raw, sizeof(p_raw));
		query_get_param(query, "force", force_s, sizeof(force_s));
		char snap[128], norm[1024];
		if (hw_backup_validate_snapshot_id(snap_raw, snap, sizeof(snap)) != 0) {
			send_http_json_err(cfd, 400, "Bad Request", "Invalid snapshot id");
			close(cfd);
			return;
		}
		if (hw_backup_normalize_path(p_raw, norm, sizeof(norm)) != 0) {
			send_http_json_err(cfd, 400, "Bad Request", "Invalid backup path");
			close(cfd);
			return;
		}
		char *json = NULL;
		if (be->list_dir_json &&
		    be->list_dir_json(be->ud, snap, norm, strcmp(force_s, "1") == 0, &json, err,
		                      sizeof(err)) == 0 &&
		    json) {
			send_http_response(cfd, 200, "OK", "application/json; charset=utf-8", json,
			                   strlen(json), NULL);
			free(json);
		} else {
			send_http_json_err(cfd, 400, "Bad Request", err[0] ? err : "ls failed");
		}
		close(cfd);
		return;
	}

	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/find") == 0) {
		char snap_raw[128] = "latest", q_raw[300] = {0};
		query_get_param(query, "snapshot", snap_raw, sizeof(snap_raw));
		query_get_param(query, "q", q_raw, sizeof(q_raw));
		char snap[128], pat[300];
		if (hw_backup_validate_snapshot_id(snap_raw, snap, sizeof(snap)) != 0) {
			send_http_json_err(cfd, 400, "Bad Request", "Invalid snapshot id");
			close(cfd);
			return;
		}
		if (hw_backup_validate_search_pattern(q_raw, pat, sizeof(pat)) != 0) {
			send_http_json_err(cfd, 400, "Bad Request", "Invalid search pattern");
			close(cfd);
			return;
		}
		char *json = NULL;
		if (be->find_files_json &&
		    be->find_files_json(be->ud, snap, pat, &json, err, sizeof(err)) == 0 && json) {
			send_http_response(cfd, 200, "OK", "application/json; charset=utf-8", json,
			                   strlen(json), NULL);
			free(json);
		} else {
			send_http_json_err(cfd, 400, "Bad Request", err[0] ? err : "find failed");
		}
		close(cfd);
		return;
	}

	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/preview") == 0) {
		char snap_raw[128] = "latest", p_raw[1024] = "/";
		query_get_param(query, "snapshot", snap_raw, sizeof(snap_raw));
		query_get_param(query, "path", p_raw, sizeof(p_raw));
		char snap[128], norm[1024];
		if (hw_backup_validate_snapshot_id(snap_raw, snap, sizeof(snap)) != 0 ||
		    hw_backup_normalize_path(p_raw, norm, sizeof(norm)) != 0) {
			send_http_json_err(cfd, 400, "Bad Request", "Invalid snapshot or path");
			close(cfd);
			return;
		}
		char *json = NULL;
		if (be->preview_file_json &&
		    be->preview_file_json(be->ud, snap, norm, HW_BACKUP_PREVIEW_BYTES, &json, err,
		                          sizeof(err)) == 0 &&
		    json) {
			send_http_response(cfd, 200, "OK", "application/json; charset=utf-8", json,
			                   strlen(json), NULL);
			free(json);
		} else {
			send_http_json_err(cfd, 400, "Bad Request", err[0] ? err : "preview failed");
		}
		close(cfd);
		return;
	}

	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/download") == 0) {
		char snap_raw[128] = "latest", p_raw[1024] = "/";
		query_get_param(query, "snapshot", snap_raw, sizeof(snap_raw));
		query_get_param(query, "path", p_raw, sizeof(p_raw));
		char snap[128], norm[1024];
		if (hw_backup_validate_snapshot_id(snap_raw, snap, sizeof(snap)) != 0 ||
		    hw_backup_normalize_path(p_raw, norm, sizeof(norm)) != 0) {
			send_http_json_err(cfd, 400, "Bad Request", "Invalid snapshot or path");
			close(cfd);
			return;
		}
		char safe_name[256];
		sanitize_filename(norm, safe_name, sizeof(safe_name));
		char hdr[512];
		int hlen = snprintf(hdr, sizeof(hdr),
		                    "HTTP/1.1 200 OK\r\n"
		                    "Content-Type: application/octet-stream\r\n"
		                    "Content-Disposition: attachment; filename=\"%s\"\r\n"
		                    "Cache-Control: no-store\r\n"
		                    "Connection: close\r\n\r\n",
		                    safe_name);
		if (hlen > 0) write_all(cfd, hdr, (size_t)hlen);
		if (be->stream_file) {
			be->stream_file(be->ud, snap, norm, cfd, err, sizeof(err));
		}
		close(cfd);
		return;
	}

	if (strcmp(method, "POST") == 0 && strcmp(path, "/api/check") == 0) {
		char subset[64] = {0};
		query_get_param(query, "subset", subset, sizeof(subset));
		char *json = NULL;
		if (be->check_repo_json &&
		    be->check_repo_json(be->ud, subset, &json, err, sizeof(err)) == 0 && json) {
			send_http_response(cfd, 200, "OK", "application/json; charset=utf-8", json,
			                   strlen(json), NULL);
			free(json);
		} else {
			send_http_json_err(cfd, 400, "Bad Request", err[0] ? err : "check failed");
		}
		close(cfd);
		return;
	}

	send_http_json_err(cfd, 404, "Not Found", "Not found");
	close(cfd);
}

int hw_backup_server_start(const char *bind_addr, int port, const hw_backup_backend *backend,
                           hw_backup_server **out_srv, int *out_port, char *err, size_t err_cap) {
	if (!out_srv || !backend) return -1;
	*out_srv = NULL;
	const char *addr_s = (bind_addr && bind_addr[0]) ? bind_addr : HW_BACKUP_DEFAULT_BIND;

	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) {
		set_err(err, err_cap, "socket failed: %s", strerror(errno));
		return -1;
	}
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	sin.sin_family = AF_INET;
	sin.sin_port = htons((uint16_t)(port > 0 ? port : 0));
	if (strcmp(addr_s, "0.0.0.0") == 0) {
		sin.sin_addr.s_addr = htonl(INADDR_ANY);
	} else if (strcmp(addr_s, "localhost") == 0) {
		sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	} else if (inet_pton(AF_INET, addr_s, &sin.sin_addr) != 1) {
		close(fd);
		set_err(err, err_cap, "invalid bind address: %s", addr_s);
		return -1;
	}

	if (bind(fd, (struct sockaddr *)&sin, sizeof(sin)) != 0) {
		set_err(err, err_cap, "bind %s:%d failed: %s", addr_s, port, strerror(errno));
		close(fd);
		return -1;
	}
	if (listen(fd, 16) != 0) {
		set_err(err, err_cap, "listen failed: %s", strerror(errno));
		close(fd);
		return -1;
	}
	socklen_t slen = sizeof(sin);
	if (getsockname(fd, (struct sockaddr *)&sin, &slen) != 0) {
		set_err(err, err_cap, "getsockname failed: %s", strerror(errno));
		close(fd);
		return -1;
	}
	hw_backup_server *srv = calloc(1, sizeof(*srv));
	if (!srv) {
		close(fd);
		return -1;
	}
	srv->listen_fd = fd;
	srv->port = ntohs(sin.sin_port);
	copy_str(srv->bind_addr, sizeof(srv->bind_addr), addr_s);
	srv->backend = backend;
	*out_srv = srv;
	if (out_port) *out_port = srv->port;
	return 0;
}

int hw_backup_server_handle_once(hw_backup_server *srv, int timeout_ms) {
	if (!srv || srv->listen_fd < 0) return -1;
	struct pollfd pfd;
	pfd.fd = srv->listen_fd;
	pfd.events = POLLIN;
	int pr = poll(&pfd, 1, timeout_ms);
	if (pr <= 0) return 0;
	int cfd = accept(srv->listen_fd, NULL, NULL);
	if (cfd < 0) return -1;
	handle_http_client(srv, cfd);
	return 1;
}

void hw_backup_server_stop(hw_backup_server *srv) {
	if (!srv) return;
	if (srv->listen_fd >= 0) close(srv->listen_fd);
	if (srv->owned_client) {
		free(srv->owned_client->snapshots_cache);
		free(srv->owned_client);
	}
	free(srv);
}

/* ---------- CLI entrypoint ---------- */

static volatile sig_atomic_t g_backup_stop = 0;

static void on_backup_sig(int sig) {
	(void)sig;
	g_backup_stop = 1;
}

static int ensure_parent_dir(const char *file_path) {
	char dir[PATH_MAX];
	copy_str(dir, sizeof(dir), file_path);
	char *slash = strrchr(dir, '/');
	if (!slash || slash == dir) return 0;
	*slash = '\0';
	for (char *p = dir + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			if (mkdir(dir, 0755) != 0 && errno != EEXIST) return -1;
			*p = '/';
		}
	}
	if (mkdir(dir, 0755) != 0 && errno != EEXIST) return -1;
	return 0;
}

static void print_backup_usage(FILE *out) {
	fprintf(out,
	        "Usage: holywisp backup [explore|status|snapshots|ls|find|cat|pull|check] [ARGS] "
	        "[options]\n\n"
	        "Subcommands:\n"
	        "  explore, ui                 Start local HTTP backup explorer UI (default)\n"
	        "  status                      Show divide backup status, timer, and Drive size\n"
	        "  snapshots                   List restic snapshots\n"
	        "  ls [snapshot] [path]        List entries inside a snapshot path\n"
	        "  find <pattern>              Search files in snapshot (--snapshot S)\n"
	        "  cat [snapshot] <path>       Stream decrypted file contents to stdout\n"
	        "  pull <snap> <path> <dest>   Download decrypted file from snapshot to dest\n"
	        "  check                       Run restic check (--read-data-subset S)\n\n"
	        "Options:\n"
	        "  --host H                    SSH host override (default: " HW_BACKUP_DEFAULT_HOST ")\n"
	        "  -i KEY                      SSH identity file override\n"
	        "  --port N                    Explorer HTTP port (default: 8765)\n"
	        "  --bind ADDR                 Explorer bind address (default: 127.0.0.1)\n"
	        "  --local                     Use local restic environment instead of SSH\n"
	        "  --snapshot S                Snapshot id for find (default: latest)\n"
	        "  --read-data-subset S        Subset for check (e.g. 5%% or 1/20)\n"
	        "  --json                      Emit JSON output\n"
	        "  -h, --help                  Show this help\n");
}

int hw_backup_main(int argc, char **argv) {
	const char *op = "explore";
	int op_idx = -1;
	const char *host = NULL;
	const char *ssh_key = NULL;
	const char *bind_addr = HW_BACKUP_DEFAULT_BIND;
	const char *snapshot_opt = "latest";
	const char *subset_opt = "";
	int port = HW_BACKUP_DEFAULT_PORT;
	int local = 0;
	int as_json = 0;

	const char *pos[8];
	int pos_cnt = 0;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
			print_backup_usage(stdout);
			return 0;
		}
		if (strcmp(a, "--host") == 0 && i + 1 < argc) {
			host = argv[++i];
		} else if (strcmp(a, "-i") == 0 && i + 1 < argc) {
			ssh_key = argv[++i];
		} else if (strcmp(a, "--port") == 0 && i + 1 < argc) {
			port = atoi(argv[++i]);
		} else if (strcmp(a, "--bind") == 0 && i + 1 < argc) {
			bind_addr = argv[++i];
		} else if (strcmp(a, "--snapshot") == 0 && i + 1 < argc) {
			snapshot_opt = argv[++i];
		} else if (strcmp(a, "--read-data-subset") == 0 && i + 1 < argc) {
			subset_opt = argv[++i];
		} else if (strcmp(a, "--local") == 0) {
			local = 1;
		} else if (strcmp(a, "--json") == 0) {
			as_json = 1;
		} else if (a[0] == '-') {
			continue;
		} else if (op_idx < 0) {
			op = a;
			op_idx = i;
		} else if (pos_cnt < 8) {
			pos[pos_cnt++] = a;
		}
	}

	hw_backup_client client;
	memset(&client, 0, sizeof(client));
	if (host) copy_str(client.host, sizeof(client.host), host);
	if (ssh_key) copy_str(client.ssh_key, sizeof(client.ssh_key), ssh_key);
	client.local = local;

	hw_backup_backend backend;
	memset(&backend, 0, sizeof(backend));
	backend.get_status_json = client_get_status;
	backend.list_snapshots_json = client_list_snapshots;
	backend.list_dir_json = client_list_dir_json;
	backend.find_files_json = client_find_files_json;
	backend.preview_file_json = client_preview_file_json;
	backend.stream_file = client_stream_file_cb;
	backend.check_repo_json = client_check_repo_json;
	backend.ud = &client;

	char err[512] = {0};
	int rc = 0;

	if (strcmp(op, "explore") == 0 || strcmp(op, "ui") == 0) {
		hw_backup_server *srv = NULL;
		int actual_port = 0;
		if (hw_backup_server_start(bind_addr, port, &backend, &srv, &actual_port, err,
		                           sizeof(err)) != 0) {
			fprintf(stderr, "holywisp backup: %s\n", err[0] ? err : "failed to start server");
			free(client.snapshots_cache);
			return 1;
		}
		const char *disp = (strcmp(bind_addr, "0.0.0.0") == 0) ? "127.0.0.1" : bind_addr;
		printf("holyWisp Backup Explorer running at http://%s:%d\n", disp, actual_port);
		printf("  Backend : %s\n",
		       local ? "local restic" : (host ? host : "auto SSH (divide / wisp.baby)"));
		if (strcmp(bind_addr, "127.0.0.1") == 0 || strcmp(bind_addr, "localhost") == 0) {
			printf("  Tunnel  : ssh -L %d:127.0.0.1:%d wisp.baby\n", actual_port, actual_port);
		}
		fflush(stdout);
		g_backup_stop = 0;
		signal(SIGINT, on_backup_sig);
		signal(SIGTERM, on_backup_sig);
		while (!g_backup_stop) {
			hw_backup_server_handle_once(srv, 500);
		}
		hw_backup_server_stop(srv);
		free(client.snapshots_cache);
		return 0;
	}

	if (strcmp(op, "status") == 0) {
		char *json = NULL;
		if (client_get_status(&client, &json, err, sizeof(err)) != 0) {
			fprintf(stderr, "holywisp backup: %s\n", err[0] ? err : "status failed");
			rc = 1;
		} else if (as_json) {
			printf("%s\n", json);
		} else {
			char txt[8192];
			hw_backup_render_status_text(json, txt, sizeof(txt));
			fputs(txt, stdout);
		}
		free(json);
	} else if (strcmp(op, "snapshots") == 0) {
		char *json = NULL;
		if (client_list_snapshots(&client, 1, &json, err, sizeof(err)) != 0) {
			fprintf(stderr, "holywisp backup: %s\n", err[0] ? err : "snapshots failed");
			rc = 1;
		} else if (as_json) {
			printf("%s\n", json);
		} else {
			char txt[16384];
			hw_backup_render_snapshots_text(json, txt, sizeof(txt));
			fputs(txt, stdout);
		}
		free(json);
	} else if (strcmp(op, "ls") == 0) {
		const char *snap = pos_cnt >= 1 ? pos[0] : "latest";
		const char *dir = pos_cnt >= 2 ? pos[1] : "/";
		if (as_json) {
			char *json = NULL;
			if (client_list_dir_json(&client, snap, dir, 1, &json, err, sizeof(err)) != 0) {
				fprintf(stderr, "holywisp backup: %s\n", err[0] ? err : "ls failed");
				rc = 1;
			} else {
				printf("%s\n", json);
			}
			free(json);
		} else {
			hw_backup_entry *entries = NULL;
			size_t cnt = 0;
			char sid[128] = {0};
			if (client_list_dir_entries(&client, snap, dir, &entries, &cnt, sid, sizeof(sid), err,
			                            sizeof(err)) != 0) {
				fprintf(stderr, "holywisp backup: %s\n", err[0] ? err : "ls failed");
				rc = 1;
			} else {
				for (size_t i = 0; i < cnt; i++) {
					const char *kind = (strcmp(entries[i].type, "dir") == 0) ? "d" : "-";
					char sz[32];
					if (strcmp(entries[i].type, "dir") == 0)
						copy_str(sz, sizeof(sz), "-");
					else
						hw_backup_format_bytes(entries[i].size, sz, sizeof(sz));
					printf("%s  %9s  %s\n", kind, sz, entries[i].path);
				}
			}
			free(entries);
		}
	} else if (strcmp(op, "find") == 0) {
		if (pos_cnt < 1) {
			fprintf(stderr, "holywisp backup: Usage: holywisp backup find <pattern>\n");
			rc = 1;
		} else {
			char *json = NULL;
			if (client_find_files_json(&client, snapshot_opt, pos[0], &json, err, sizeof(err)) !=
			    0) {
				fprintf(stderr, "holywisp backup: %s\n", err[0] ? err : "find failed");
				rc = 1;
			} else if (as_json) {
				printf("%s\n", json);
			} else {
				const char *ma = j_obj_find(json, "matches");
				if (ma && *ma == '[') {
					const char *it = j_skip_ws(ma + 1);
					while (*it && *it != ']') {
						if (*it == '{') {
							char mp[1024] = {0};
							uint64_t msz = 0;
							char sbuf[32];
							j_obj_get_str(it, "path", mp, sizeof(mp));
							j_obj_get_u64(it, "size", &msz);
							hw_backup_format_bytes(msz, sbuf, sizeof(sbuf));
							printf("%9s  %s\n", sbuf, mp);
						}
						it = j_skip_value(it);
						if (!it) break;
						it = j_skip_ws(it);
						if (*it == ',') it++;
					}
				}
			}
			free(json);
		}
	} else if (strcmp(op, "cat") == 0) {
		const char *snap = pos_cnt >= 2 ? pos[0] : "latest";
		const char *fpath = pos_cnt >= 2 ? pos[1] : (pos_cnt == 1 ? pos[0] : NULL);
		if (!fpath) {
			fprintf(stderr, "holywisp backup: Usage: holywisp backup cat [snapshot] <path>\n");
			rc = 1;
		} else if (client_stream_dump(&client, snap, fpath, STDOUT_FILENO, NULL, err,
		                              sizeof(err)) != 0) {
			fprintf(stderr, "holywisp backup: %s\n", err[0] ? err : "cat failed");
			rc = 1;
		}
	} else if (strcmp(op, "pull") == 0) {
		if (pos_cnt < 3) {
			fprintf(stderr,
			        "holywisp backup: Usage: holywisp backup pull <snapshot> <path> <dest>\n");
			rc = 1;
		} else {
			char resolved[PATH_MAX];
			if (pos[2][0] == '/') {
				copy_str(resolved, sizeof(resolved), pos[2]);
			} else {
				char cwd[PATH_MAX];
				if (getcwd(cwd, sizeof(cwd))) {
					int rn = snprintf(resolved, sizeof(resolved), "%s/%s", cwd, pos[2]);
					if (rn < 0 || (size_t)rn >= sizeof(resolved)) {
						fprintf(stderr, "holywisp backup: destination path too long\n");
						free(client.snapshots_cache);
						return 1;
					}
				} else {
					copy_str(resolved, sizeof(resolved), pos[2]);
				}
			}
			if (ensure_parent_dir(resolved) != 0) {
				fprintf(stderr, "holywisp backup: cannot create parent dir for %s: %s\n", resolved,
				        strerror(errno));
				rc = 1;
			} else {
				int fd = open(resolved, O_WRONLY | O_CREAT | O_TRUNC, 0644);
				if (fd < 0) {
					fprintf(stderr, "holywisp backup: cannot open %s: %s\n", resolved,
					        strerror(errno));
					rc = 1;
				} else {
					uint64_t bytes = 0;
					int drc = client_stream_dump(&client, pos[0], pos[1], fd, &bytes, err,
					                             sizeof(err));
					close(fd);
					if (drc != 0) {
						fprintf(stderr, "holywisp backup: %s\n", err[0] ? err : "pull failed");
						rc = 1;
					} else if (as_json) {
						hw_buf jb = {0};
						buf_append_str(&jb, "{\"snapshot\":");
						buf_append_json_str(&jb, pos[0]);
						buf_append_str(&jb, ",\"path\":");
						buf_append_json_str(&jb, pos[1]);
						buf_append_str(&jb, ",\"dest\":");
						buf_append_json_str(&jb, resolved);
						buf_append_fmt(&jb, ",\"bytes\":%llu}\n", (unsigned long long)bytes);
						fwrite(jb.data, 1, jb.len, stdout);
						hw_buf_free(&jb);
					} else {
						char sbuf[32];
						hw_backup_format_bytes(bytes, sbuf, sizeof(sbuf));
						printf("Pulled %s (%s) -> %s\n", pos[1], sbuf, resolved);
					}
				}
			}
		}
	} else if (strcmp(op, "check") == 0) {
		char *json = NULL;
		int crc = client_check_repo_json(&client, subset_opt, &json, err, sizeof(err));
		if (crc != 0 && !json) {
			fprintf(stderr, "holywisp backup: %s\n", err[0] ? err : "check failed");
			rc = 1;
		} else if (as_json) {
			printf("%s\n", json ? json : "{}");
			rc = (crc == 0) ? 0 : 1;
		} else {
			char out_txt[8192] = {0};
			if (json) j_obj_get_str(json, "output", out_txt, sizeof(out_txt));
			printf("%s\n", out_txt);
			rc = (crc == 0) ? 0 : 1;
		}
		free(json);
	} else {
		fprintf(stderr, "holywisp backup: unknown subcommand '%s'\n", op);
		rc = 1;
	}

	free(client.snapshots_cache);
	return rc;
}
