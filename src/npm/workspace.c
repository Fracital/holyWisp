// src/npm/workspace.c - Pure C11 monorepo workspace discovery and symlink linker.
//
// Supports:
//   - package.json "workspaces": ["packages/*", ...] or { "packages": [...] }
//   - pnpm-workspace.yaml "packages:" list (single/double/unquoted items, '!' negations)
//   - Multi-segment '*' globs (e.g. "apps/*", "packages/*", "packages/games/*")
//   - Symlinking workspace:* / workspace:^ / workspace:~ dependencies into both
//     <root>/node_modules/<name> and <pkg>/node_modules/<dep>.
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "workspace.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static char *ws_strdup(const char *s) {
	if (!s) return NULL;
	size_t n = strlen(s);
	char *p = malloc(n + 1);
	if (!p) return NULL;
	memcpy(p, s, n + 1);
	return p;
}

static char *ws_read_file(const char *path, size_t *out_len) {
	if (out_len) *out_len = 0;
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	long sz = ftell(f);
	if (sz < 0 || sz > 16 * 1024 * 1024) {
		fclose(f);
		return NULL;
	}
	if (fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return NULL;
	}
	char *buf = malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	size_t n = fread(buf, 1, (size_t)sz, f);
	fclose(f);
	buf[n] = '\0';
	if (out_len) *out_len = n;
	return buf;
}

static int ws_is_dir(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int ws_is_file(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int ws_mkdir_p(const char *path) {
	if (!path || !path[0]) return -1;
	char tmp[PATH_MAX];
	size_t n = strlen(path);
	if (n >= sizeof(tmp)) return -1;
	memcpy(tmp, path, n + 1);
	while (n > 1 && tmp[n - 1] == '/') tmp[--n] = '\0';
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

static void ws_trim_trailing_slashes(char *p) {
	size_t n = strlen(p);
	while (n > 1 && p[n - 1] == '/') p[--n] = '\0';
}

static int ws_push_pattern(hw_ws_graph *g, const char *pat) {
	if (!pat || !pat[0]) return 0;
	char buf[512];
	snprintf(buf, sizeof(buf), "%s", pat);
	/* Strip leading ./ and trailing / */
	const char *s = buf;
	while (s[0] == '.' && s[1] == '/') s += 2;
	size_t len = strlen(s);
	while (len > 0 && s[len - 1] == '/') len--;
	if (len == 0) return 0;
	char clean[512];
	if (len >= sizeof(clean)) return 0;
	memcpy(clean, s, len);
	clean[len] = '\0';
	for (size_t i = 0; i < g->pattern_count; i++) {
		if (strcmp(g->patterns[i], clean) == 0) return 0;
	}
	if (g->pattern_count == g->pattern_cap) {
		size_t ncap = g->pattern_cap ? g->pattern_cap * 2 : 8;
		char **np = realloc(g->patterns, ncap * sizeof(*np));
		if (!np) return -1;
		g->patterns = np;
		g->pattern_cap = ncap;
	}
	g->patterns[g->pattern_count] = ws_strdup(clean);
	if (!g->patterns[g->pattern_count]) return -1;
	g->pattern_count++;
	return 0;
}

static const char *ws_skip_ws(const char *p) {
	while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static int ws_valid_pkg_name(const char *name) {
	if (!name || !name[0]) return 0;
	size_t len = strlen(name);
	if (len > 214) return 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)name[i];
		if (c < 0x20 || c == 0x7f || c == '\\' || isspace(c)) return 0;
	}
	if (name[0] == '@') {
		const char *sl = strchr(name, '/');
		if (!sl || sl == name + 1 || sl[1] == '\0') return 0;
		if (strchr(sl + 1, '/') != NULL) return 0;
		const char *scope = name + 1;
		size_t scope_len = (size_t)(sl - scope);
		const char *pkg = sl + 1;
		if (scope[0] == '.' || (scope_len == 1 && scope[0] == '.') ||
		    (scope_len == 2 && scope[0] == '.' && scope[1] == '.'))
			return 0;
		if (pkg[0] == '.' || strcmp(pkg, ".") == 0 || strcmp(pkg, "..") == 0) return 0;
		return 1;
	}
	if (strchr(name, '/') != NULL) return 0;
	if (name[0] == '.' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 0;
	return 1;
}

static int ws_hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
	if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
	return -1;
}

static const char *ws_parse_json_str(const char *p, char *out, size_t cap) {
	p = ws_skip_ws(p);
	if (*p != '"') return NULL;
	p++;
	size_t o = 0;
	while (*p && *p != '"') {
		char c = *p++;
		if (c == '\\' && *p) {
			char e = *p++;
			if (e == '"' || e == '\\' || e == '/')
				c = e;
			else if (e == 'b')
				c = '\b';
			else if (e == 'f')
				c = '\f';
			else if (e == 'n')
				c = '\n';
			else if (e == 't')
				c = '\t';
			else if (e == 'r')
				c = '\r';
			else if (e == 'u') {
				int h0 = p[0] ? ws_hex_val(p[0]) : -1;
				int h1 = (h0 >= 0 && p[1]) ? ws_hex_val(p[1]) : -1;
				int h2 = (h1 >= 0 && p[2]) ? ws_hex_val(p[2]) : -1;
				int h3 = (h2 >= 0 && p[3]) ? ws_hex_val(p[3]) : -1;
				if (h3 < 0) return NULL;
				int cp = (h0 << 12) | (h1 << 8) | (h2 << 4) | h3;
				p += 4;
				c = (cp > 0 && cp <= 0x7f) ? (char)cp : '?';
			} else
				c = e;
		}
		if (out && o + 1 < cap) out[o++] = c;
	}
	if (out && cap > 0) out[o] = '\0';
	return *p == '"' ? p + 1 : NULL;
}

static const char *ws_skip_json_val(const char *p) {
	p = ws_skip_ws(p);
	if (*p == '"') {
		return ws_parse_json_str(p, NULL, 0);
	}
	if (*p == '{' || *p == '[') {
		char close_ch = (*p == '{') ? '}' : ']';
		int depth = 1;
		p++;
		while (*p && depth > 0) {
			if (*p == '"') {
				p = ws_parse_json_str(p, NULL, 0);
				if (!p) return NULL;
				continue;
			}
			if (*p == '{' || *p == '[')
				depth++;
			else if (*p == '}' || *p == ']') {
				if (depth == 1 && *p == close_ch) return p + 1;
				depth--;
			}
			p++;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
	return p;
}

/* Find a top-level key inside a JSON object starting at obj_start (pointing at '{'). */
static const char *ws_json_find_key(const char *obj_start, const char *key) {
	if (!obj_start) return NULL;
	const char *p = ws_skip_ws(obj_start);
	if (*p != '{') return NULL;
	p++;
	while (*p) {
		p = ws_skip_ws(p);
		if (*p == '}') return NULL;
		if (*p == ',') {
			p++;
			continue;
		}
		char kbuf[256];
		const char *after = ws_parse_json_str(p, kbuf, sizeof(kbuf));
		if (!after) return NULL;
		p = ws_skip_ws(after);
		if (*p != ':') return NULL;
		p = ws_skip_ws(p + 1);
		if (strcmp(kbuf, key) == 0) return p;
		p = ws_skip_json_val(p);
		if (!p) return NULL;
	}
	return NULL;
}

static void ws_parse_pkg_json_workspaces(const char *json, hw_ws_graph *g) {
	const char *wv = ws_json_find_key(json, "workspaces");
	if (!wv) return;
	if (*wv == '{') {
		wv = ws_json_find_key(wv, "packages");
		if (!wv) return;
	}
	if (*wv != '[') return;
	const char *p = wv + 1;
	while (*p) {
		p = ws_skip_ws(p);
		if (*p == ']') break;
		if (*p == ',') {
			p++;
			continue;
		}
		char pat[512];
		const char *after = ws_parse_json_str(p, pat, sizeof(pat));
		if (!after) break;
		(void)ws_push_pattern(g, pat);
		p = after;
	}
}

static void ws_parse_pnpm_workspace_yaml(const char *yaml, hw_ws_graph *g) {
	if (!yaml) return;
	int in_packages = 0;
	const char *p = yaml;
	while (*p) {
		const char *eol = strchr(p, '\n');
		size_t llen = eol ? (size_t)(eol - p) : strlen(p);
		char line[1024];
		if (llen >= sizeof(line)) llen = sizeof(line) - 1;
		memcpy(line, p, llen);
		line[llen] = '\0';
		if (llen > 0 && line[llen - 1] == '\r') line[--llen] = '\0';
		p = eol ? eol + 1 : p + llen;

		/* Strip leading whitespace to inspect indentation */
		char *s = line;
		while (*s == ' ' || *s == '\t') s++;
		if (*s == '\0' || *s == '#') continue;

		if (s == line) {
			/* Top-level key */
			if (strncmp(s, "packages:", 9) == 0) {
				in_packages = 1;
				continue;
			}
			in_packages = 0;
			continue;
		}

		if (!in_packages) continue;
		if (*s == '-' && (s[1] == ' ' || s[1] == '\t')) {
			char *val = s + 1;
			while (*val == ' ' || *val == '\t') val++;
			/* Strip inline comment outside quotes */
			char q = 0;
			if (*val == '"' || *val == '\'') {
				q = *val++;
				char *end = strchr(val, q);
				if (end) *end = '\0';
			} else {
				char *hash = strchr(val, '#');
				if (hash) *hash = '\0';
				size_t vl = strlen(val);
				while (vl > 0 && (val[vl - 1] == ' ' || val[vl - 1] == '\t')) val[--vl] = '\0';
			}
			if (val[0]) (void)ws_push_pattern(g, val);
		}
	}
}

static int ws_glob_match(const char *pat, const char *str) {
	while (*pat && *str) {
		if (*pat == '*') {
			pat++;
			if (*pat == '\0') return 1;
			while (*str) {
				if (ws_glob_match(pat, str)) return 1;
				str++;
			}
			return 0;
		}
		if (*pat != *str) return 0;
		pat++;
		str++;
	}
	while (*pat == '*') pat++;
	return *pat == '\0' && *str == '\0';
}

static int ws_push_dep(hw_ws_pkg *pkg, const char *name, const char *spec) {
	for (size_t i = 0; i < pkg->ws_dep_count; i++) {
		if (strcmp(pkg->ws_deps[i].name, name) == 0) return 0;
	}
	if (pkg->ws_dep_count == pkg->ws_dep_cap) {
		size_t ncap = pkg->ws_dep_cap ? pkg->ws_dep_cap * 2 : 8;
		hw_ws_dep *nd = realloc(pkg->ws_deps, ncap * sizeof(*nd));
		if (!nd) return -1;
		pkg->ws_deps = nd;
		pkg->ws_dep_cap = ncap;
	}
	pkg->ws_deps[pkg->ws_dep_count].name = ws_strdup(name);
	pkg->ws_deps[pkg->ws_dep_count].spec = ws_strdup(spec);
	if (!pkg->ws_deps[pkg->ws_dep_count].name || !pkg->ws_deps[pkg->ws_dep_count].spec) return -1;
	pkg->ws_dep_count++;
	return 0;
}

static void ws_collect_deps_from_section(const char *json, const char *section, hw_ws_pkg *pkg) {
	const char *obj = ws_json_find_key(json, section);
	if (!obj || *obj != '{') return;
	const char *p = obj + 1;
	while (*p) {
		p = ws_skip_ws(p);
		if (*p == '}') break;
		if (*p == ',') {
			p++;
			continue;
		}
		char dname[256];
		const char *after = ws_parse_json_str(p, dname, sizeof(dname));
		if (!after) break;
		p = ws_skip_ws(after);
		if (*p != ':') break;
		p = ws_skip_ws(p + 1);
		if (*p == '"') {
			char spec[256];
			const char *vend = ws_parse_json_str(p, spec, sizeof(spec));
			if (!vend) break;
			if (strncmp(spec, "workspace:", 10) == 0) {
				(void)ws_push_dep(pkg, dname, spec);
			}
			p = vend;
		} else {
			p = ws_skip_json_val(p);
			if (!p) break;
		}
	}
}

static int ws_add_pkg_dir(hw_ws_graph *g, const char *abs_dir, const char *rel_dir) {
	/* Reject if excluded by any '!pattern' */
	for (size_t i = 0; i < g->pattern_count; i++) {
		if (g->patterns[i][0] == '!' && ws_glob_match(g->patterns[i] + 1, rel_dir)) return 0;
	}
	/* Deduplicate by rel_dir */
	for (size_t i = 0; i < g->pkg_count; i++) {
		if (strcmp(g->pkgs[i].rel_dir, rel_dir) == 0) return 0;
	}
	char pkg_json[PATH_MAX];
	snprintf(pkg_json, sizeof(pkg_json), "%s/package.json", abs_dir);
	if (!ws_is_file(pkg_json)) return 0;

	char *json = ws_read_file(pkg_json, NULL);
	if (!json) return 0;

	char name[256] = "";
	char ver[64] = "";
	const char *nv = ws_json_find_key(json, "name");
	if (nv && *nv == '"') (void)ws_parse_json_str(nv, name, sizeof(name));
	const char *vv = ws_json_find_key(json, "version");
	if (vv && *vv == '"') (void)ws_parse_json_str(vv, ver, sizeof(ver));

	if (!name[0]) {
		/* Use directory basename if unnamed */
		const char *sl = strrchr(rel_dir, '/');
		snprintf(name, sizeof(name), "%s", sl ? sl + 1 : rel_dir);
	}

	if (g->pkg_count == g->pkg_cap) {
		size_t ncap = g->pkg_cap ? g->pkg_cap * 2 : 16;
		hw_ws_pkg *np = realloc(g->pkgs, ncap * sizeof(*np));
		if (!np) {
			free(json);
			return -1;
		}
		g->pkgs = np;
		g->pkg_cap = ncap;
	}
	hw_ws_pkg *pkg = &g->pkgs[g->pkg_count];
	memset(pkg, 0, sizeof(*pkg));
	pkg->name = ws_strdup(name);
	pkg->version = ws_strdup(ver[0] ? ver : "0.0.0");
	pkg->dir = ws_strdup(abs_dir);
	pkg->rel_dir = ws_strdup(rel_dir);

	ws_collect_deps_from_section(json, "dependencies", pkg);
	ws_collect_deps_from_section(json, "devDependencies", pkg);
	ws_collect_deps_from_section(json, "peerDependencies", pkg);
	ws_collect_deps_from_section(json, "optionalDependencies", pkg);

	g->pkg_count++;
	free(json);
	return 0;
}

static void ws_expand_segments(hw_ws_graph *g, const char *base_abs, const char *base_rel, const char *rest) {
	if (!rest || !rest[0]) {
		if (base_rel[0]) (void)ws_add_pkg_dir(g, base_abs, base_rel);
		return;
	}
	while (*rest == '/') rest++;
	if (!*rest) {
		if (base_rel[0]) (void)ws_add_pkg_dir(g, base_abs, base_rel);
		return;
	}
	const char *slash = strchr(rest, '/');
	char seg[256];
	size_t slen = slash ? (size_t)(slash - rest) : strlen(rest);
	if (slen == 0 || slen >= sizeof(seg)) return;
	memcpy(seg, rest, slen);
	seg[slen] = '\0';
	const char *next_rest = slash ? slash + 1 : "";

	if (strchr(seg, '*') == NULL) {
		char child_abs[PATH_MAX], child_rel[PATH_MAX];
		snprintf(child_abs, sizeof(child_abs), "%s/%s", base_abs, seg);
		if (base_rel[0])
			snprintf(child_rel, sizeof(child_rel), "%s/%s", base_rel, seg);
		else
			snprintf(child_rel, sizeof(child_rel), "%s", seg);
		if (ws_is_dir(child_abs)) ws_expand_segments(g, child_abs, child_rel, next_rest);
		return;
	}

	DIR *d = opendir(base_abs);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		const char *n = ent->d_name;
		if (n[0] == '.' || strcmp(n, "node_modules") == 0) continue;
		if (!ws_glob_match(seg, n)) continue;
		char child_abs[PATH_MAX], child_rel[PATH_MAX];
		snprintf(child_abs, sizeof(child_abs), "%s/%s", base_abs, n);
		if (!ws_is_dir(child_abs)) continue;
		if (base_rel[0])
			snprintf(child_rel, sizeof(child_rel), "%s/%s", base_rel, n);
		else
			snprintf(child_rel, sizeof(child_rel), "%s", n);
		ws_expand_segments(g, child_abs, child_rel, next_rest);
	}
	closedir(d);
}

static int ws_pkg_cmp(const void *a, const void *b) {
	const hw_ws_pkg *pa = (const hw_ws_pkg *)a;
	const hw_ws_pkg *pb = (const hw_ws_pkg *)b;
	return strcmp(pa->rel_dir ? pa->rel_dir : "", pb->rel_dir ? pb->rel_dir : "");
}

int hw_ws_discover(const char *root_dir, hw_ws_graph *out) {
	if (!out) return -1;
	memset(out, 0, sizeof(*out));
	char resolved[PATH_MAX];
	const char *r = (root_dir && root_dir[0]) ? root_dir : ".";
	if (realpath(r, resolved) != NULL) {
		ws_trim_trailing_slashes(resolved);
		out->root_dir = ws_strdup(resolved);
	} else {
		out->root_dir = ws_strdup(r);
	}
	if (!out->root_dir) return -1;

	char pkg_path[PATH_MAX], yaml_path[PATH_MAX];
	snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", out->root_dir);
	snprintf(yaml_path, sizeof(yaml_path), "%s/pnpm-workspace.yaml", out->root_dir);

	char *pkg_json = ws_read_file(pkg_path, NULL);
	if (pkg_json) {
		ws_parse_pkg_json_workspaces(pkg_json, out);
		free(pkg_json);
	}
	char *yaml = ws_read_file(yaml_path, NULL);
	if (yaml) {
		ws_parse_pnpm_workspace_yaml(yaml, out);
		free(yaml);
	}

	for (size_t i = 0; i < out->pattern_count; i++) {
		if (out->patterns[i][0] == '!') continue;
		ws_expand_segments(out, out->root_dir, "", out->patterns[i]);
	}

	if (out->pkg_count > 1) {
		qsort(out->pkgs, out->pkg_count, sizeof(*out->pkgs), ws_pkg_cmp);
	}
	return 0;
}

void hw_ws_free(hw_ws_graph *g) {
	if (!g) return;
	free(g->root_dir);
	for (size_t i = 0; i < g->pattern_count; i++) free(g->patterns[i]);
	free(g->patterns);
	for (size_t i = 0; i < g->pkg_count; i++) {
		free(g->pkgs[i].name);
		free(g->pkgs[i].version);
		free(g->pkgs[i].dir);
		free(g->pkgs[i].rel_dir);
		for (size_t j = 0; j < g->pkgs[i].ws_dep_count; j++) {
			free(g->pkgs[i].ws_deps[j].name);
			free(g->pkgs[i].ws_deps[j].spec);
		}
		free(g->pkgs[i].ws_deps);
	}
	free(g->pkgs);
	memset(g, 0, sizeof(*g));
}

int hw_ws_filter_match(const hw_ws_pkg *pkg, const char *filter) {
	if (!pkg || !filter || !filter[0]) return 0;
	const char *f = filter;
	if (f[0] == '.' && f[1] == '/') f += 2;
	if (pkg->name && ws_glob_match(f, pkg->name)) return 1;
	if (pkg->rel_dir && ws_glob_match(f, pkg->rel_dir)) return 1;
	if (pkg->name && pkg->name[0] == '@') {
		const char *sl = strchr(pkg->name, '/');
		if (sl && ws_glob_match(f, sl + 1)) return 1;
	}
	return 0;
}

static int ws_compute_relpath(const char *from_dir, const char *to_dir, char *out, size_t cap) {
	/* Split into path components after leading '/' */
	const char *fa = from_dir;
	const char *ta = to_dir;
	if (fa[0] != '/' || ta[0] != '/') {
		snprintf(out, cap, "%s", to_dir);
		return 0;
	}
	/* Find longest common directory prefix */
	size_t common = 0;
	size_t i = 0;
	while (fa[i] && ta[i] && fa[i] == ta[i]) {
		if (fa[i] == '/') common = i;
		i++;
	}
	if ((fa[i] == '\0' && (ta[i] == '/' || ta[i] == '\0')) || (ta[i] == '\0' && fa[i] == '/')) {
		common = i;
	}
	const char *frem = fa + common;
	const char *trem = ta + common;
	while (*frem == '/') frem++;
	while (*trem == '/') trem++;

	size_t o = 0;
	out[0] = '\0';
	if (*frem) {
		const char *p = frem;
		while (*p) {
			if (o + 3 >= cap) return -1;
			memcpy(out + o, "../", 3);
			o += 3;
			while (*p && *p != '/') p++;
			while (*p == '/') p++;
		}
	}
	if (*trem) {
		size_t tl = strlen(trem);
		if (o + tl + 1 >= cap) return -1;
		memcpy(out + o, trem, tl);
		o += tl;
	}
	if (o == 0) {
		out[0] = '.';
		out[1] = '\0';
	} else {
		if (out[o - 1] == '/') o--;
		out[o] = '\0';
	}
	return 0;
}

static int ws_ensure_symlink(const char *link_path, const char *target_dir) {
	/* Ensure parent directory (including @scope dir) exists */
	char parent[PATH_MAX];
	snprintf(parent, sizeof(parent), "%s", link_path);
	char *sl = strrchr(parent, '/');
	if (!sl) return -1;
	*sl = '\0';
	if (ws_mkdir_p(parent) != 0) return -1;

	char rel[PATH_MAX];
	if (ws_compute_relpath(parent, target_dir, rel, sizeof(rel)) != 0) return -1;

	struct stat lst;
	if (lstat(link_path, &lst) == 0) {
		if (S_ISLNK(lst.st_mode)) {
			char cur[PATH_MAX];
			ssize_t cl = readlink(link_path, cur, sizeof(cur) - 1);
			if (cl >= 0) {
				cur[cl] = '\0';
				if (strcmp(cur, rel) == 0) return 0; /* already linked */
			}
			if (unlink(link_path) != 0) return -1;
		} else {
			/* Never destroy a real directory */
			return 0;
		}
	}
	return symlink(rel, link_path) == 0 ? 1 : -1;
}

static const hw_ws_pkg *ws_find_by_name(const hw_ws_graph *g, const char *name) {
	for (size_t i = 0; i < g->pkg_count; i++) {
		if (g->pkgs[i].name && strcmp(g->pkgs[i].name, name) == 0) return &g->pkgs[i];
	}
	return NULL;
}

int hw_ws_link(const hw_ws_graph *g, int *out_linked) {
	if (out_linked) *out_linked = 0;
	if (!g || !g->root_dir) return -1;
	int linked = 0;

	/* 1. Link every workspace package under <root>/node_modules/<pkg.name> */
	for (size_t i = 0; i < g->pkg_count; i++) {
		const hw_ws_pkg *pkg = &g->pkgs[i];
		if (!pkg->name || !pkg->name[0]) continue;
		if (!ws_valid_pkg_name(pkg->name)) {
			fprintf(stderr, "holywisp workspace: skipping invalid package name '%s'\n", pkg->name);
			continue;
		}
		char lp[PATH_MAX];
		int n = snprintf(lp, sizeof(lp), "%s/node_modules/%s", g->root_dir, pkg->name);
		if (n < 0 || (size_t)n >= sizeof(lp)) continue;
		int r = ws_ensure_symlink(lp, pkg->dir);
		if (r > 0) linked += r;
	}

	/* 2. Link every package's workspace:* dependencies under <pkg>/node_modules/<dep> */
	for (size_t i = 0; i < g->pkg_count; i++) {
		const hw_ws_pkg *pkg = &g->pkgs[i];
		for (size_t j = 0; j < pkg->ws_dep_count; j++) {
			const hw_ws_pkg *dep = ws_find_by_name(g, pkg->ws_deps[j].name);
			if (!dep) continue;
			if (!ws_valid_pkg_name(dep->name)) continue;
			char lp[PATH_MAX];
			int n = snprintf(lp, sizeof(lp), "%s/node_modules/%s", pkg->dir, dep->name);
			if (n < 0 || (size_t)n >= sizeof(lp)) continue;
			int r = ws_ensure_symlink(lp, dep->dir);
			if (r > 0) linked += r;
		}
	}

	if (out_linked) *out_linked = linked;
	return 0;
}

int hw_ws_pkg_has_script(const hw_ws_pkg *pkg, const char *script_name) {
	if (!pkg || !pkg->dir || !script_name || !script_name[0]) return 0;
	char pkg_json[PATH_MAX];
	snprintf(pkg_json, sizeof(pkg_json), "%s/package.json", pkg->dir);
	char *json = ws_read_file(pkg_json, NULL);
	if (!json) return 0;
	const char *sc = ws_json_find_key(json, "scripts");
	int found = (sc && *sc == '{' && ws_json_find_key(sc, script_name) != NULL);
	free(json);
	return found;
}

void hw_ws_print_table(const hw_ws_graph *g, FILE *out) {
	if (!g || !out) return;
	for (size_t i = 0; i < g->pkg_count; i++) {
		const hw_ws_pkg *p = &g->pkgs[i];
		fprintf(out, "%-32s %-12s %s (%zu ws deps)\n", p->name ? p->name : "", p->version ? p->version : "",
		        p->rel_dir ? p->rel_dir : "", p->ws_dep_count);
	}
}

static void ws_fprint_json_str(FILE *out, const char *s) {
	fputc('"', out);
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			unsigned char c = *p;
			if (c == '"')
				fputs("\\\"", out);
			else if (c == '\\')
				fputs("\\\\", out);
			else if (c == '\b')
				fputs("\\b", out);
			else if (c == '\f')
				fputs("\\f", out);
			else if (c == '\n')
				fputs("\\n", out);
			else if (c == '\r')
				fputs("\\r", out);
			else if (c == '\t')
				fputs("\\t", out);
			else if (c < 0x20)
				fprintf(out, "\\u%04x", (unsigned)c);
			else
				fputc((int)c, out);
		}
	}
	fputc('"', out);
}

void hw_ws_print_json(const hw_ws_graph *g, FILE *out) {
	if (!g || !out) return;
	fputs("{\"root\":", out);
	ws_fprint_json_str(out, g->root_dir ? g->root_dir : "");
	fputs(",\"packages\":[", out);
	for (size_t i = 0; i < g->pkg_count; i++) {
		const hw_ws_pkg *p = &g->pkgs[i];
		if (i > 0) fputc(',', out);
		fputs("{\"name\":", out);
		ws_fprint_json_str(out, p->name ? p->name : "");
		fputs(",\"version\":", out);
		ws_fprint_json_str(out, p->version ? p->version : "");
		fputs(",\"dir\":", out);
		ws_fprint_json_str(out, p->rel_dir ? p->rel_dir : "");
		fputs(",\"workspaceDeps\":[", out);
		for (size_t j = 0; j < p->ws_dep_count; j++) {
			if (j > 0) fputc(',', out);
			ws_fprint_json_str(out, p->ws_deps[j].name);
		}
		fputs("]}", out);
	}
	fputs("]}\n", out);
}
