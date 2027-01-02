/*
 * server/site.h implementation: declarative site manifests, vhost and route matching, security
 * header formatting, and native static / Astro / Vite SPA file resolution with precompressed
 * .zst / .br / .gz sidecars.
 */
#include "site.h"

#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sha256.h"
#include "holywisp/sys.h"

#include "app_pools.h"
#include "asset_cache.h"
#include "dev_hmr.h"
#include "git_sync.h"
#include "js_host.h"
#include "nextjs.h"
#include "stomp_edge.h"
#include "worktree_watch.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <sys/stat.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef NAME_MAX
#define NAME_MAX 255
#endif

static char *trim_ws(char *s) {
	while (*s == ' ' || *s == '\t') s++;
	size_t n = strlen(s);
	while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = '\0';
	return s;
}

// Bumped whenever a site table is freed or a site manifest is reloaded so thread-local exact-route
// caches never retain stale entries for a reused hw_site address.
static _Atomic uint64_t g_site_epoch = 1;

static int parse_bool_str(const char *v, int *out) {
	if (!strcmp(v, "1") || !strcmp(v, "true") || !strcmp(v, "yes") || !strcmp(v, "on")) {
		*out = 1;
		return 0;
	}
	if (!strcmp(v, "0") || !strcmp(v, "false") || !strcmp(v, "no") || !strcmp(v, "off")) {
		*out = 0;
		return 0;
	}
	return -1;
}

// Reject CR, LF or NUL in header values to prevent HTTP response splitting.
static int header_val_safe(const char *v) {
	for (const char *p = v; *p; p++) {
		unsigned char ch = (unsigned char)*p;
		if (ch == '\r' || ch == '\n' || ch < 0x20 || ch == 0x7f) return 0;
	}
	return 1;
}

static int header_name_safe(const char *name) {
	if (!*name) return 0;
	for (const char *p = name; *p; p++) {
		unsigned char ch = (unsigned char)*p;
		if (ch <= ' ' || ch >= 0x7f || ch == ':' || ch == '\r' || ch == '\n') return 0;
	}
	return 1;
}

static int set_safe_str(char *dst, size_t cap, const char *v) {
	size_t n = strlen(v);
	if (n >= cap || !header_val_safe(v)) return -1;
	memcpy(dst, v, n + 1);
	return 0;
}

static int dir_exists(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int file_exists(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

// Detect Next.js vs Astro vs Vite/SPA vs plain static from the mounted root directory.
enum hw_site_mode hw_site_detect_mode(const char *root) {
	if (hw_nextjs_detect_dir(root, NULL, 0)) return HW_SITE_NEXTJS;

	char probe[PATH_MAX];
	int n = snprintf(probe, sizeof(probe), "%s/_astro", root);
	if (n > 0 && (size_t)n < sizeof(probe) && dir_exists(probe)) return HW_SITE_ASTRO;

	n = snprintf(probe, sizeof(probe), "%s/assets", root);
	int has_assets = n > 0 && (size_t)n < sizeof(probe) && dir_exists(probe);
	n = snprintf(probe, sizeof(probe), "%s/index.html", root);
	int has_index = n > 0 && (size_t)n < sizeof(probe) && file_exists(probe);
	if (has_assets && has_index) return HW_SITE_SPA;

	return HW_SITE_STATIC;
}

// Parse a route value: "<pattern> <action> [target]"
// Pattern prefixes: "=/exact" -> EXACT, contains '*' or '?' -> GLOB, otherwise PREFIX.
static int parse_route_line(hw_site *site, const char *val, char *err, size_t err_cap) {
	if (site->route_count >= HW_SITE_MAX_ROUTES) {
		snprintf(err, err_cap, "too many routes (max %d)", HW_SITE_MAX_ROUTES);
		return -1;
	}
	hw_site_route *rt = &site->routes[site->route_count];
	memset(rt, 0, sizeof(*rt));

	const char *p = val;
	while (*p == ' ' || *p == '\t') p++;
	const char *sp1 = strpbrk(p, " \t");
	if (!sp1 || sp1 == p) {
		snprintf(err, err_cap, "route expects '<pattern> <action> [target]'");
		return -1;
	}
	size_t plen = (size_t)(sp1 - p);
	if (p[0] == '=') {
		rt->match = HW_ROUTE_EXACT;
		p++;
		plen--;
	} else if (memchr(p, '*', plen) || memchr(p, '?', plen)) {
		rt->match = HW_ROUTE_GLOB;
	} else {
		rt->match = HW_ROUTE_PREFIX;
	}
	if (plen == 0 || plen >= sizeof(rt->pattern) || p[0] != '/') {
		snprintf(err, err_cap, "route pattern must start with '/' and fit in %zu bytes", sizeof(rt->pattern) - 1);
		return -1;
	}
	memcpy(rt->pattern, p, plen);
	rt->pattern[plen] = '\0';
	rt->pattern_len = plen;

	const char *act = sp1 + strspn(sp1, " \t");
	if (!*act) {
		snprintf(err, err_cap, "route missing action");
		return -1;
	}
	const char *sp2 = strpbrk(act, " \t");
	size_t alen = sp2 ? (size_t)(sp2 - act) : strlen(act);
	const char *rest = sp2 ? sp2 + strspn(sp2, " \t") : "";

	if (alen == 6 && !strncmp(act, "static", 6)) {
		rt->action = HW_ACTION_STATIC;
	} else if (alen == 4 && !strncmp(act, "wisp", 4)) {
		rt->action = HW_ACTION_WISP;
	} else if (alen == 5 && !strncmp(act, "proxy", 5)) {
		rt->action = HW_ACTION_PROXY;
		if (!*rest) {
			snprintf(err, err_cap, "proxy route requires an upstream name");
			return -1;
		}
	} else if (alen == 11 && !strncmp(act, "redirect301", 11)) {
		rt->action = HW_ACTION_REDIRECT;
		rt->status_code = 301;
		if (!*rest) {
			snprintf(err, err_cap, "redirect route requires a target URL");
			return -1;
		}
	} else if (alen == 11 && !strncmp(act, "redirect302", 11)) {
		rt->action = HW_ACTION_REDIRECT;
		rt->status_code = 302;
		if (!*rest) {
			snprintf(err, err_cap, "redirect route requires a target URL");
			return -1;
		}
	} else if (alen == 11 && !strncmp(act, "redirect307", 11)) {
		rt->action = HW_ACTION_REDIRECT;
		rt->status_code = 307;
		if (!*rest) {
			snprintf(err, err_cap, "redirect route requires a target URL");
			return -1;
		}
	} else if (alen == 11 && !strncmp(act, "redirect308", 11)) {
		rt->action = HW_ACTION_REDIRECT;
		rt->status_code = 308;
		if (!*rest) {
			snprintf(err, err_cap, "redirect route requires a target URL");
			return -1;
		}
	} else if (alen == 6 && !strncmp(act, "status", 6)) {
		rt->action = HW_ACTION_STATUS;
		char *end = NULL;
		long code = strtol(rest, &end, 10);
		if (end == rest || code < 200 || code > 599) {
			snprintf(err, err_cap, "status route expects HTTP status 200-599");
			return -1;
		}
		rt->status_code = (int)code;
		rest = end + strspn(end, " \t");
	} else {
		snprintf(err, err_cap, "unknown route action '%.*s'", (int)alen, act);
		return -1;
	}

	if (*rest && set_safe_str(rt->target, sizeof(rt->target), rest) != 0) {
		snprintf(err, err_cap, "route target too long or contains invalid characters");
		return -1;
	}
	site->route_count++;
	return 0;
}

static int parse_site_kv(hw_site *site, const char *key, const char *val, char *err, size_t err_cap) {
	if (!strcmp(key, "name")) {
		if (!*val || strlen(val) >= sizeof(site->name)) {
			snprintf(err, err_cap, "invalid site name");
			return -1;
		}
		snprintf(site->name, sizeof(site->name), "%s", val);
		return 0;
	}
	if (!strcmp(key, "host")) {
		if (!strcmp(val, "*")) {
			site->catch_all = 1;
			return 0;
		}
		if (hw_hostlist_add(&site->hosts, val) != 0) {
			snprintf(err, err_cap, "invalid or too many host entries: '%s'", val);
			return -1;
		}
		return 0;
	}
	if (!strcmp(key, "root")) {
		if (strlen(val) >= sizeof(site->root)) {
			snprintf(err, err_cap, "root path too long");
			return -1;
		}
		snprintf(site->root, sizeof(site->root), "%s", val);
		return 0;
	}
	if (!strcmp(key, "mode")) {
		if (!strcmp(val, "auto")) {
			site->mode_cfg = HW_SITE_AUTO;
		} else if (!strcmp(val, "astro")) {
			site->mode_cfg = HW_SITE_ASTRO;
		} else if (!strcmp(val, "spa") || !strcmp(val, "vite")) {
			site->mode_cfg = HW_SITE_SPA;
		} else if (!strcmp(val, "static")) {
			site->mode_cfg = HW_SITE_STATIC;
		} else if (!strcmp(val, "nextjs") || !strcmp(val, "next")) {
			site->mode_cfg = HW_SITE_NEXTJS;
		} else {
			snprintf(err, err_cap, "unknown mode '%s' (expected auto, nextjs, astro, spa or static)", val);
			return -1;
		}
		return 0;
	}
	if (!strcmp(key, "route")) return parse_route_line(site, val, err, err_cap);
	if (!strcmp(key, "coop")) return set_safe_str(site->coop, sizeof(site->coop), val);
	if (!strcmp(key, "coep")) return set_safe_str(site->coep, sizeof(site->coep), val);
	if (!strcmp(key, "corp")) return set_safe_str(site->corp, sizeof(site->corp), val);
	if (!strcmp(key, "cors-origin")) return set_safe_str(site->cors_origin, sizeof(site->cors_origin), val);
	if (!strcmp(key, "cors-methods")) return set_safe_str(site->cors_methods, sizeof(site->cors_methods), val);
	if (!strcmp(key, "cors-headers")) return set_safe_str(site->cors_headers, sizeof(site->cors_headers), val);
	if (!strcmp(key, "hsts")) return set_safe_str(site->hsts, sizeof(site->hsts), val);
	if (!strcmp(key, "csp")) return set_safe_str(site->csp, sizeof(site->csp), val);
	if (!strcmp(key, "referrer-policy")) return set_safe_str(site->referrer_policy, sizeof(site->referrer_policy), val);
	if (!strcmp(key, "x-frame-options")) return set_safe_str(site->x_frame_options, sizeof(site->x_frame_options), val);
	if (!strcmp(key, "x-content-type-options")) {
		return set_safe_str(site->x_content_type_options, sizeof(site->x_content_type_options), val);
	}
	if (!strcmp(key, "error-404")) {
		if (strlen(val) >= sizeof(site->error_404) || strstr(val, "..")) {
			snprintf(err, err_cap, "invalid error-404 path");
			return -1;
		}
		snprintf(site->error_404, sizeof(site->error_404), "%s", val);
		return 0;
	}
	if (!strcmp(key, "cloaks-dir")) {
		if (strlen(val) >= sizeof(site->cloaks_dir)) {
			snprintf(err, err_cap, "cloaks-dir path too long");
			return -1;
		}
		snprintf(site->cloaks_dir, sizeof(site->cloaks_dir), "%s", val);
		return 0;
	}
	if (!strcmp(key, "deny-glob")) {
		if (site->deny_glob_count >= HW_SITE_MAX_DENY || strlen(val) >= sizeof(site->deny_globs[0])) {
			snprintf(err, err_cap, "too many or too long deny-glob entries");
			return -1;
		}
		snprintf(site->deny_globs[site->deny_glob_count++], sizeof(site->deny_globs[0]), "%s", val);
		return 0;
	}
	if (!strcmp(key, "header")) {
		if (site->header_count >= HW_SITE_MAX_HEADERS) {
			snprintf(err, err_cap, "too many custom headers (max %d)", HW_SITE_MAX_HEADERS);
			return -1;
		}
		const char *colon = strchr(val, ':');
		if (!colon || colon == val) {
			snprintf(err, err_cap, "header expects 'Name: Value'");
			return -1;
		}
		hw_site_header *h = &site->headers[site->header_count];
		size_t nlen = (size_t)(colon - val);
		while (nlen > 0 && (val[nlen - 1] == ' ' || val[nlen - 1] == '\t')) nlen--;
		if (nlen == 0 || nlen >= sizeof(h->name)) {
			snprintf(err, err_cap, "header name invalid or too long");
			return -1;
		}
		memcpy(h->name, val, nlen);
		h->name[nlen] = '\0';
		const char *hv = colon + 1;
		while (*hv == ' ' || *hv == '\t') hv++;
		if (!header_name_safe(h->name) || set_safe_str(h->value, sizeof(h->value), hv) != 0) {
			snprintf(err, err_cap, "header contains invalid characters");
			return -1;
		}
		site->header_count++;
		return 0;
	}
	if (!strcmp(key, "transparent-domain")) {
		if (hw_hostlist_add(&site->transparent_domains, val) != 0) {
			snprintf(err, err_cap, "invalid transparent-domain '%s'", val);
			return -1;
		}
		return 0;
	}
	if (!strcmp(key, "prebake-src")) return set_safe_str(site->prebake_src, sizeof(site->prebake_src), val);
	if (!strcmp(key, "prebake-cmd")) return set_safe_str(site->prebake_cmd, sizeof(site->prebake_cmd), val);
	if (!strcmp(key, "prebake-out")) return set_safe_str(site->prebake_out, sizeof(site->prebake_out), val);
	if (!strcmp(key, "prebake-lightningcss")) return parse_bool_str(val, &site->prebake_lightningcss);
	if (!strcmp(key, "prebake-estrogen")) return parse_bool_str(val, &site->prebake_estrogen);
	if (!strcmp(key, "prebake-minify") || !strcmp(key, "minify")) return parse_bool_str(val, &site->prebake_minify);
	if (!strcmp(key, "prebake-compress")) return parse_bool_str(val, &site->prebake_compress);
	if (!strcmp(key, "js-runtime")) return set_safe_str(site->js_runtime, sizeof(site->js_runtime), val);
	if (!strcmp(key, "js-pg-role")) return set_safe_str(site->pg_role, sizeof(site->pg_role), val);
	if (!strcmp(key, "js-pg-dsn")) return set_safe_str(site->pg_dsn, sizeof(site->pg_dsn), val);
	if (!strcmp(key, "js-secrets-file")) return set_safe_str(site->secrets_file, sizeof(site->secrets_file), val);
	if (!strcmp(key, "js-exec-timeout-ms")) {
		char *end = NULL;
		unsigned long ms = strtoul(val, &end, 10);
		if (end == val || *end != '\0' || (ms != 0 && (ms < 500UL || ms > 300000UL))) {
			snprintf(err, err_cap, "invalid js-exec-timeout-ms (0 or 500..300000)");
			return -1;
		}
		site->js_exec_timeout_ms = (uint32_t)ms;
		return 0;
	}
	if (!strcmp(key, "js-ws-route")) {
		if (site->js_ws_route_count >= 8) {
			snprintf(err, err_cap, "too many js-ws-route entries (max 8)");
			return -1;
		}
		return set_safe_str(site->js_ws_routes[site->js_ws_route_count++], sizeof(site->js_ws_routes[0]), val);
	}
	if (!strcmp(key, "hmr")) return parse_bool_str(val, &site->hmr_enabled);
	if (!strcmp(key, "git-sync-url")) return set_safe_str(site->git_sync_url, sizeof(site->git_sync_url), val);
	if (!strcmp(key, "git-sync-branch")) return set_safe_str(site->git_sync_branch, sizeof(site->git_sync_branch), val);
	if (!strcmp(key, "git-sync-secret")) return set_safe_str(site->git_sync_secret, sizeof(site->git_sync_secret), val);
	if (!strcmp(key, "git-sync-poll")) {
		char *end = NULL;
		unsigned long sec = strtoul(val, &end, 10);
		if (end == val || *end != '\0' || sec > 86400UL) {
			snprintf(err, err_cap, "invalid git-sync-poll seconds");
			return -1;
		}
		site->git_sync_poll_s = (uint32_t)sec;
		return 0;
	}

	snprintf(err, err_cap, "unknown site key '%s'", key);
	return -1;
}

int hw_site_load_file_ex(const char *path, hw_site *out, int allow_missing_root, char *err, size_t err_cap) {
	atomic_fetch_add_explicit(&g_site_epoch, 1, memory_order_release);
	memset(out, 0, sizeof(*out));
	out->root_fd = -1;
	out->has_root_fd = 0;
	memcpy(out->x_content_type_options, "nosniff", sizeof("nosniff"));
	memcpy(out->cors_methods, "GET, HEAD, POST, PUT, PATCH, DELETE, OPTIONS",
	       sizeof("GET, HEAD, POST, PUT, PATCH, DELETE, OPTIONS"));
	memcpy(out->cors_headers, "Content-Type, Authorization", sizeof("Content-Type, Authorization"));
	memcpy(out->error_404, "404.html", sizeof("404.html"));
	out->prebake_lightningcss = 1;
	out->prebake_minify = 1;
	out->prebake_compress = 1;

	FILE *f = fopen(path, "r");
	if (!f) {
		snprintf(err, err_cap, "%s: %s", path, strerror(errno));
		return -1;
	}
	char line[1024];
	int lineno = 0;
	while (fgets(line, sizeof(line), f)) {
		lineno++;
		char *s = trim_ws(line);
		if (!*s || *s == '#') continue;
		// Allow TOML-style [section] headers as visual groupings in site manifests.
		if (s[0] == '[' && s[strlen(s) - 1] == ']') continue;
		char *eq = strchr(s, '=');
		if (!eq) {
			snprintf(err, err_cap, "%s:%d: expected key = value", path, lineno);
			fclose(f);
			return -1;
		}
		*eq = '\0';
		char *key = trim_ws(s);
		char *val = trim_ws(eq + 1);
		if (val[0] == '"') {
			char *close = strchr(val + 1, '"');
			if (close) {
				*close = '\0';
				val++;
			}
		} else {
			for (char *p = val; *p; p++) {
				if (*p == '#' && (p == val || p[-1] == ' ' || p[-1] == '\t')) {
					*p = '\0';
					break;
				}
			}
			val = trim_ws(val);
		}
		char inner[256];
		inner[0] = '\0';
		if (parse_site_kv(out, key, val, inner, sizeof(inner)) != 0) {
			snprintf(err, err_cap, "%s:%d: %s", path, lineno, inner[0] ? inner : "invalid value");
			fclose(f);
			return -1;
		}
	}
	int ferr = ferror(f);
	fclose(f);
	if (ferr) {
		snprintf(err, err_cap, "%s: read error", path);
		return -1;
	}
	if (!out->name[0]) {
		const char *base = strrchr(path, '/');
		snprintf(out->name, sizeof(out->name), "%s", base ? base + 1 : path);
	}
	if (out->hosts.count == 0 && !out->catch_all) {
		snprintf(err, err_cap, "%s: site must declare at least one 'host' (or 'host = *')", path);
		return -1;
	}
	if (out->root[0]) {
		// Strip trailing slashes (except "/") and canonicalize if the directory exists.
		size_t rlen = strlen(out->root);
		while (rlen > 1 && out->root[rlen - 1] == '/') out->root[--rlen] = '\0';
		char resolved[PATH_MAX];
		if (!hw_sys_realpath(out->root, resolved, sizeof(resolved)) || !dir_exists(resolved)) {
			if (!allow_missing_root) {
				snprintf(err, err_cap, "%s: root directory '%s' does not exist", path, out->root);
				return -1;
			}
			out->mode = out->mode_cfg == HW_SITE_AUTO ? HW_SITE_STATIC : out->mode_cfg;
			return 0;
		}
		size_t res_len = strlen(resolved);
		if (res_len >= sizeof(out->root)) {
			snprintf(err, err_cap, "%s: canonical root path too long", path);
			return -1;
		}
		memcpy(out->root, resolved, res_len + 1);
		out->mode = out->mode_cfg == HW_SITE_AUTO ? hw_site_detect_mode(out->root) : out->mode_cfg;
#if defined(O_DIRECTORY)
		int dir_flags = O_RDONLY | O_DIRECTORY;
#ifdef O_CLOEXEC
		dir_flags |= O_CLOEXEC;
#endif
		int rfd = open(out->root, dir_flags);
		if (rfd >= 0) {
			out->root_fd = rfd;
			out->has_root_fd = 1;
		}
#endif
	} else {
		out->mode = out->mode_cfg == HW_SITE_AUTO ? HW_SITE_STATIC : out->mode_cfg;
	}
	return 0;
}

int hw_site_load_file(const char *path, hw_site *out, char *err, size_t err_cap) {
	return hw_site_load_file_ex(path, out, 0, err, err_cap);
}

static int cmp_str_ptr(const void *a, const void *b) {
	const char *const *sa = a;
	const char *const *sb = b;
	return strcmp(*sa, *sb);
}

hw_site_table *hw_site_table_load(const hw_server_config *cfg, char *err, size_t err_cap) {
	char *paths[HW_MAX_SITES];
	int npaths = 0;

	for (int i = 0; i < cfg->site_config_count && npaths < HW_MAX_SITES; i++) {
		paths[npaths] = strdup(cfg->site_configs[i]);
		if (!paths[npaths]) goto oom;
		npaths++;
	}

	if (cfg->site_dir[0]) {
		DIR *d = opendir(cfg->site_dir);
		if (!d) {
			snprintf(err, err_cap, "site-dir '%s': %s", cfg->site_dir, strerror(errno));
			goto fail;
		}
		char *dir_files[HW_MAX_SITES];
		int ndir = 0;
		struct dirent *ent;
		while ((ent = readdir(d)) != NULL) {
			if (ent->d_name[0] == '.') continue;
			size_t n = strlen(ent->d_name);
			if (n < 6 || strcmp(ent->d_name + n - 5, ".conf") != 0) continue;
			if (npaths + ndir >= HW_MAX_SITES) {
				closedir(d);
				for (int j = 0; j < ndir; j++) free(dir_files[j]);
				snprintf(err, err_cap, "too many site manifests (max %d)", HW_MAX_SITES);
				goto fail;
			}
			char full[PATH_MAX];
			int fn = snprintf(full, sizeof(full), "%s/%s", cfg->site_dir, ent->d_name);
			if (fn <= 0 || (size_t)fn >= sizeof(full)) continue;
			dir_files[ndir] = strdup(full);
			if (!dir_files[ndir]) {
				closedir(d);
				for (int j = 0; j < ndir; j++) free(dir_files[j]);
				goto oom;
			}
			ndir++;
		}
		closedir(d);
		// Deterministic load order across filesystems.
		qsort(dir_files, (size_t)ndir, sizeof(dir_files[0]), cmp_str_ptr);
		for (int j = 0; j < ndir; j++) paths[npaths++] = dir_files[j];
	}

	hw_site_table *t = calloc(1, sizeof(*t));
	if (!t) goto oom;
	atomic_init(&t->refs, 1);
	if (npaths > 0) {
		t->sites = calloc((size_t)npaths, sizeof(*t->sites));
		if (!t->sites) {
			free(t);
			goto oom;
		}
		for (int i = 0; i < npaths; i++) {
			if (hw_site_load_file(paths[i], &t->sites[i], err, err_cap) != 0) {
				hw_site_table_unref(t);
				goto fail;
			}
			t->count++;
			if (t->sites[i].hmr_enabled) {
				t->sites[i].hmr = hw_dev_hmr_new();
			}
			if (t->sites[i].mode == HW_SITE_NEXTJS && t->sites[i].root[0]) {
				if (hw_site_init_nextjs(&t->sites[i], t, err, err_cap) != 0) {
					hw_site_table_unref(t);
					goto fail;
				}
				if (t->sites[i].hmr) {
					hw_nextjs_attach_hmr(t->sites[i].nextjs, t->sites[i].hmr, t->sites[i].name);
				}
			}
		}
	}
	for (int i = 0; i < npaths; i++) free(paths[i]);
	return t;

oom:
	snprintf(err, err_cap, "out of memory loading site manifests");
fail:
	for (int i = 0; i < npaths; i++) free(paths[i]);
	return NULL;
}

void hw_site_table_start_watchers(hw_site_table *t) {
	if (!t) return;
	for (int i = 0; i < t->count; i++) {
		if (t->sites[i].git_sync) (void)hw_git_sync_start(t->sites[i].git_sync);
	}
	if (t->watcher) (void)hw_worktree_watch_start(t->watcher);
}

void hw_site_table_stop_watchers(hw_site_table *t) {
	if (!t) return;
	if (t->watcher) hw_worktree_watch_stop(t->watcher);
	for (int i = 0; i < t->count; i++) {
		if (t->sites[i].git_sync) hw_git_sync_stop(t->sites[i].git_sync);
	}
}

int hw_site_init_nextjs(hw_site *site, hw_site_table *st, char *err, size_t err_cap) {
	if (!site || !site->root[0]) return -1;
	hw_js_host_ctx *jh = hw_js_host_new(st ? st->shared_redis : NULL, NULL, 0);
	if (!jh) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory allocating per-site js_host");
		return -1;
	}
	char slug[64];
	hw_js_host_sanitize_slug(site->name, slug, sizeof(slug));
	hw_js_host_set_redis_prefix(jh, slug);

	if (site->secrets_file[0]) {
		char serr[256] = "";
		if (hw_js_host_load_env_file(jh, site->secrets_file, 1, serr, sizeof(serr)) != 0) {
			hw_js_host_free(jh);
			if (err && err_cap) snprintf(err, err_cap, "%s", serr[0] ? serr : "failed to load secrets file");
			return -1;
		}
	} else {
		char def_sec[512];
		snprintf(def_sec, sizeof(def_sec), "/etc/holywisp/secrets/%s.env", slug);
		if (access(def_sec, F_OK) == 0) {
			char serr[256] = "";
			if (hw_js_host_load_env_file(jh, def_sec, 1, serr, sizeof(serr)) != 0) {
				hw_js_host_free(jh);
				if (err && err_cap) snprintf(err, err_cap, "%s", serr[0] ? serr : "failed to load default secrets file");
				return -1;
			}
		}
	}

	char pg_dsn_buf[512] = "";
	const char *dsn = NULL;
	if (site->pg_dsn[0]) {
		dsn = site->pg_dsn;
	} else if (hw_js_host_get_env(jh, "HOLYWISP_PG_DSN", pg_dsn_buf, sizeof(pg_dsn_buf)) == 0 && pg_dsn_buf[0]) {
		dsn = pg_dsn_buf;
	}
	char role_buf[64] = "";
	if (site->pg_role[0]) {
		snprintf(role_buf, sizeof(role_buf), "%s", site->pg_role);
	} else if (hw_js_host_get_env(jh, "HOLYWISP_PG_ROLE", role_buf, sizeof(role_buf)) != 0 || !role_buf[0]) {
		snprintf(role_buf, sizeof(role_buf), "%s", slug);
	}
	if (dsn && dsn[0]) {
		hw_app_pg_pool *pp = hw_app_pg_pool_new(dsn, 4);
		if (pp) {
			if (hw_js_host_add_owned_pg_pool(jh, role_buf, pp) == 0) {
				hw_js_host_set_allowed_pg_role(jh, role_buf);
			} else {
				hw_app_pg_pool_free(pp);
			}
		}
	} else if (site->pg_role[0] && st && st->shared_pg) {
		if (hw_js_host_add_pg_pool(jh, site->pg_role, st->shared_pg) == 0) {
			hw_js_host_set_allowed_pg_role(jh, site->pg_role);
		}
	}
	volatile unsigned char *vp = (volatile unsigned char *)pg_dsn_buf;
	for (size_t i = 0; i < sizeof(pg_dsn_buf); i++) vp[i] = 0;

	char *cfg_json = NULL;
	size_t cfg_len = 0;
	(void)hw_js_host_format_config_json(jh, slug, site->js_exec_timeout_ms, &cfg_json, &cfg_len);
	const char *rt_spec = site->js_runtime[0] ? site->js_runtime : NULL;
	hw_nextjs_app *nj = hw_nextjs_new_with_config(site->root, rt_spec, cfg_json, err, err_cap);
	if (cfg_json) {
		volatile unsigned char *cp = (volatile unsigned char *)cfg_json;
		for (size_t i = 0; i < cfg_len; i++) cp[i] = 0;
		free(cfg_json);
	}
	if (!nj) {
		hw_js_host_free(jh);
		return -1;
	}
	hw_nextjs_set_host(nj, hw_js_host_vtable(jh));
	site->js_host = jh;
	site->nextjs = nj;
	return 0;
}

static void clear_stomp_redis_if_cb(hw_app_redis *r, void *ud) {
	(void)ud;
	hw_stomp_edge_clear_redis_if(hw_stomp_edge_global(), r);
}

static void site_table_destroy_now(hw_site_table *t) {
	// Stop and destroy watchers/git_sync FIRST so no background thread touches nextjs/hmr during teardown.
	if (t->watcher) hw_worktree_watch_free(t->watcher);
	for (int i = 0; i < t->count; i++) {
		if (t->sites[i].git_sync) hw_git_sync_free(t->sites[i].git_sync);
	}
	for (int i = 0; i < t->count; i++) {
		if (t->sites[i].nextjs) hw_nextjs_free(t->sites[i].nextjs);
		if (t->sites[i].js_host) hw_js_host_free(t->sites[i].js_host);
		if (t->sites[i].hmr) hw_dev_hmr_free(t->sites[i].hmr);
		if (t->sites[i].apps) hw_app_registry_free(t->sites[i].apps);
		for (int j = 0; j < t->sites[i].route_count; j++) {
			free(t->sites[i].routes[j].headers);
			t->sites[i].routes[j].headers = NULL;
			t->sites[i].routes[j].header_count = 0;
		}
		if (t->sites[i].has_root_fd && t->sites[i].root_fd >= 0) {
			close(t->sites[i].root_fd);
			t->sites[i].root_fd = -1;
			t->sites[i].has_root_fd = 0;
		}
	}
	hw_asset_cache *ac = atomic_load_explicit(&t->asset_cache, memory_order_relaxed);
	if (ac) hw_asset_cache_free(ac);
	if (t->js_host) hw_js_host_free(t->js_host);
	if (t->shared_redis) {
		hw_app_redis_adapter_release_with_cb(t->shared_redis, clear_stomp_redis_if_cb, NULL);
	}
	if (t->shared_pg) hw_app_pg_pool_free(t->shared_pg);
	atomic_fetch_add_explicit(&g_site_epoch, 1, memory_order_release);
	free(t->sites);
	free(t);
}

static void *site_table_reap_thread(void *arg) {
	site_table_destroy_now((hw_site_table *)arg);
	return NULL;
}

void hw_site_table_unref(hw_site_table *t) {
	if (!t) return;
	if (atomic_fetch_sub(&t->refs, 1) == 1) {
		site_table_destroy_now(t);
	}
}

void hw_site_table_unref_async(hw_site_table *t) {
	if (!t) return;
	if (atomic_fetch_sub(&t->refs, 1) == 1) {
		pthread_t th;
		pthread_attr_t attr;
		pthread_attr_init(&attr);
		pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
		if (pthread_create(&th, &attr, site_table_reap_thread, t) != 0) {
			// Fallback to inline teardown only if thread creation fails.
			site_table_destroy_now(t);
		}
		pthread_attr_destroy(&attr);
	}
}

// Return 2 for an exact hostname match, 1 for a wildcard suffix match, 0 for no match.
// Mirrors Nginx server_name precedence so exact hosts beat earlier wildcard blocks like *.fracit.al.
int hw_site_parse_cidr(const char *s, hw_site_cidr *out) {
	if (!s || !*s || !out) return -1;
	memset(out, 0, sizeof(*out));
	char buf[128];
	const char *slash = strchr(s, '/');
	int has_prefix = (slash != NULL);
	size_t alen = has_prefix ? (size_t)(slash - s) : strlen(s);
	if (alen == 0 || alen >= sizeof(buf)) return -1;
	memcpy(buf, s, alen);
	buf[alen] = '\0';

	long max_bits = 32;
	if (inet_pton(AF_INET, buf, out->addr) == 1) {
		out->family = AF_INET;
		max_bits = 32;
	} else if (inet_pton(AF_INET6, buf, out->addr) == 1) {
		out->family = AF_INET6;
		max_bits = 128;
	} else {
		return -1;
	}

	if (!has_prefix) {
		out->prefix = (uint8_t)max_bits;
		return 0;
	}
	const char *p = slash + 1;
	if (!*p) return -1;
	char *end = NULL;
	errno = 0;
	long bits = strtol(p, &end, 10);
	if (errno != 0 || !end || *end != '\0' || bits < 0 || bits > max_bits) return -1;
	out->prefix = (uint8_t)bits;
	return 0;
}

static int cidr_match_bytes(const hw_site_cidr *c, int family, const uint8_t *addr) {
	if (c->family != family) return 0;
	uint8_t full_bytes = (uint8_t)(c->prefix / 8);
	uint8_t rem_bits = (uint8_t)(c->prefix % 8);
	if (full_bytes > 0 && memcmp(c->addr, addr, full_bytes) != 0) return 0;
	if (rem_bits > 0) {
		uint8_t mask = (uint8_t)(0xffu << (8u - rem_bits));
		if ((c->addr[full_bytes] & mask) != (addr[full_bytes] & mask)) return 0;
	}
	return 1;
}

int hw_site_ip_allowed(const hw_site *site, const struct sockaddr *peer) {
	if (!site || (!site->ip_deny_all && site->ip_allow_count == 0)) return 1;
	if (!peer) return 0;

	int family = 0;
	uint8_t bytes[16];
	memset(bytes, 0, sizeof(bytes));
	if (peer->sa_family == AF_INET) {
		const struct sockaddr_in *sin = (const struct sockaddr_in *)peer;
		family = AF_INET;
		memcpy(bytes, &sin->sin_addr, 4);
	} else if (peer->sa_family == AF_INET6) {
		const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)peer;
		static const uint8_t v4mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
		if (memcmp(sin6->sin6_addr.s6_addr, v4mapped, 12) == 0) {
			// Unwrap ::ffff:a.b.c.d so IPv4 ACLs match dual-stack sockets.
			family = AF_INET;
			memcpy(bytes, sin6->sin6_addr.s6_addr + 12, 4);
		} else {
			family = AF_INET6;
			memcpy(bytes, sin6->sin6_addr.s6_addr, 16);
		}
	} else {
		return 0;
	}

	for (int i = 0; i < site->ip_allow_count; i++) {
		if (cidr_match_bytes(&site->ip_allows[i], family, bytes)) return 1;
	}
	return site->ip_deny_all ? 0 : 1;
}

static inline unsigned char ascii_lower(unsigned char c) {
	return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static int ascii_ieq(const char *a, const char *b) {
	while (*a && *b) {
		if (ascii_lower((unsigned char)*a) != ascii_lower((unsigned char)*b)) return 0;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

static int ascii_ieq_n(const char *a, size_t len, const char *b) {
	for (size_t i = 0; i < len; i++) {
		if (ascii_lower((unsigned char)a[i]) != ascii_lower((unsigned char)b[i])) return 0;
	}
	return 1;
}

static size_t u64_to_hex(uint64_t v, char *out) {
	static const char hex[] = "0123456789abcdef";
	char tmp[16];
	size_t n = 0;
	do {
		tmp[n++] = hex[v & 0x0fu];
		v >>= 4;
	} while (v != 0);
	for (size_t i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
	return n;
}

static uint32_t fnv1a_32(const char *s, size_t len);

#define HW_HOST_HASH_CAP    512u // power of 2
#define HW_WILD_HASH_CAP    256u // power of 2
#define HW_HOST_CACHE_SLOTS 4u

typedef struct host_exact_slot {
	uint32_t hash;
	int16_t site_idx;          // -1 = empty
	int16_t explicit_site_idx; // first non-catch-all exact match, -1 if none
	uint16_t host_idx;
} host_exact_slot;

typedef struct host_wild_slot {
	uint32_t hash;
	int16_t site_idx; // -1 = empty (stores minimum site_idx for suffix)
	uint16_t host_idx;
} host_wild_slot;

typedef struct host_match_cache {
	const hw_site_table *table;
	const hw_site *sites_ptr;
	uint64_t epoch;
	int count;
	int overflow;
	int has_wild;
	int16_t fallback_idx;
	host_exact_slot exact[HW_HOST_HASH_CAP];
	host_wild_slot wild[HW_WILD_HASH_CAP];
} host_match_cache;

static _Thread_local host_match_cache g_host_cache[HW_HOST_CACHE_SLOTS];

static const host_match_cache *host_cache_get(const hw_site_table *t) {
	uint64_t epoch = atomic_load_explicit(&g_site_epoch, memory_order_acquire);
	size_t slot = (((uintptr_t)t) >> 6) & (HW_HOST_CACHE_SLOTS - 1u);
	host_match_cache *c = &g_host_cache[slot];
	if (c->table == t && c->sites_ptr == t->sites && c->epoch == epoch && c->count == t->count) return c;

	c->table = t;
	c->sites_ptr = t->sites;
	c->epoch = epoch;
	c->count = t->count;
	c->overflow = 0;
	c->has_wild = 0;
	c->fallback_idx = -1;
	for (size_t i = 0; i < HW_HOST_HASH_CAP; i++) c->exact[i].site_idx = -1;
	for (size_t i = 0; i < HW_WILD_HASH_CAP; i++) c->wild[i].site_idx = -1;

	size_t exact_used = 0;
	size_t wild_used = 0;
	for (int i = 0; i < t->count; i++) {
		const hw_site *s = &t->sites[i];
		if (c->fallback_idx < 0 && s->catch_all) c->fallback_idx = (int16_t)i;
		for (int j = 0; j < s->hosts.count; j++) {
			const char *e = s->hosts.pool + s->hosts.off[j];
			size_t el = s->hosts.len[j];
			if (el == 0) continue;
			uint32_t h = fnv1a_32(e, el);
			if (e[0] == '.') {
				c->has_wild = 1;
				size_t pos = h & (HW_WILD_HASH_CAP - 1u);
				for (;;) {
					host_wild_slot *ws = &c->wild[pos];
					if (ws->site_idx < 0) {
						if ((wild_used + 1u) * 10u > HW_WILD_HASH_CAP * 7u) {
							c->overflow = 1;
							return c;
						}
						ws->hash = h;
						ws->site_idx = (int16_t)i;
						ws->host_idx = (uint16_t)j;
						wild_used++;
						break;
					}
					if (ws->hash == h) {
						const hw_site *ps = &t->sites[ws->site_idx];
						const char *pe = ps->hosts.pool + ps->hosts.off[ws->host_idx];
						if (ps->hosts.len[ws->host_idx] == el && memcmp(pe, e, el) == 0) break; // keep smallest site_idx
					}
					pos = (pos + 1u) & (HW_WILD_HASH_CAP - 1u);
				}
			} else {
				size_t pos = h & (HW_HOST_HASH_CAP - 1u);
				for (;;) {
					host_exact_slot *es = &c->exact[pos];
					if (es->site_idx < 0) {
						if ((exact_used + 1u) * 10u > HW_HOST_HASH_CAP * 7u) {
							c->overflow = 1;
							return c;
						}
						es->hash = h;
						es->site_idx = (int16_t)i;
						es->explicit_site_idx = s->catch_all ? -1 : (int16_t)i;
						es->host_idx = (uint16_t)j;
						exact_used++;
						break;
					}
					if (es->hash == h) {
						const hw_site *ps = &t->sites[es->site_idx];
						const char *pe = ps->hosts.pool + ps->hosts.off[es->host_idx];
						if (ps->hosts.len[es->host_idx] == el && memcmp(pe, e, el) == 0) {
							if (es->explicit_site_idx < 0 && !s->catch_all) es->explicit_site_idx = (int16_t)i;
							break;
						}
					}
					pos = (pos + 1u) & (HW_HOST_HASH_CAP - 1u);
				}
			}
		}
	}
	return c;
}

static size_t normalize_host_hdr_fast(const char *host_hdr, char *host, size_t cap) {
	if (!host_hdr || !*host_hdr) {
		host[0] = '\0';
		return 0;
	}
	size_t len = 0;
	size_t max_len = cap - 1;
	if (host_hdr[0] == '[') {
		// IPv6 literal: [::1]:8080 -> [::1]
		host[len++] = '[';
		for (size_t i = 1;; i++) {
			unsigned char ch = (unsigned char)host_hdr[i];
			if (ch == '\0') break;
			if (len < max_len) host[len++] = (char)ascii_lower(ch);
			if (ch == ']') break;
		}
	} else {
		for (size_t i = 0;; i++) {
			unsigned char ch = (unsigned char)host_hdr[i];
			if (ch == '\0' || ch == ':') break;
			if (len < max_len) host[len++] = (char)ascii_lower(ch);
		}
		while (len > 0 && host[len - 1] == '.') len--;
	}
	host[len] = '\0';
	return len;
}

static int site_host_match_rank(const hw_hostlist *l, const char *host, size_t len) {
	if (!l || l->count == 0 || len == 0) return 0;
	int best = 0;
	for (int i = 0; i < l->count; i++) {
		const char *e = l->pool + l->off[i];
		size_t el = l->len[i];
		if (e[0] == '.') {
			if (len > el && memcmp(host + len - el, e, el) == 0 && best < 1) best = 1;
		} else if (len == el && memcmp(host, e, el) == 0) {
			return 2;
		}
	}
	return best;
}

const hw_site *hw_site_match_host(const hw_site_table *t, const char *host_hdr) {
	if (!t || t->count == 0) return NULL;
	char host[256];
	size_t len = normalize_host_hdr_fast(host_hdr, host, sizeof(host));

	if (t->count >= 2 && len > 0) {
		const host_match_cache *hc = host_cache_get(t);
		if (!hc->overflow) {
			uint32_t h = fnv1a_32(host, len);
			size_t pos = h & (HW_HOST_HASH_CAP - 1u);
			for (;;) {
				const host_exact_slot *es = &hc->exact[pos];
				if (es->site_idx < 0) break;
				if (es->hash == h) {
					const hw_site *s = &t->sites[es->site_idx];
					const char *e = s->hosts.pool + s->hosts.off[es->host_idx];
					if (s->hosts.len[es->host_idx] == len && memcmp(e, host, len) == 0) return s;
				}
				pos = (pos + 1u) & (HW_HOST_HASH_CAP - 1u);
			}
			if (hc->has_wild) {
				int best_site = -1;
				for (size_t i = 1; i < len; i++) {
					if (host[i] != '.') continue;
					const char *suf = host + i;
					size_t slen = len - i;
					uint32_t wh = fnv1a_32(suf, slen);
					size_t wpos = wh & (HW_WILD_HASH_CAP - 1u);
					for (;;) {
						const host_wild_slot *ws = &hc->wild[wpos];
						if (ws->site_idx < 0) break;
						if (ws->hash == wh) {
							const hw_site *s = &t->sites[ws->site_idx];
							const char *e = s->hosts.pool + s->hosts.off[ws->host_idx];
							if (s->hosts.len[ws->host_idx] == slen && memcmp(e, suf, slen) == 0) {
								if (best_site < 0 || ws->site_idx < best_site) best_site = ws->site_idx;
								break;
							}
						}
						wpos = (wpos + 1u) & (HW_WILD_HASH_CAP - 1u);
					}
				}
				if (best_site >= 0) return &t->sites[best_site];
			}
			return hc->fallback_idx >= 0 ? &t->sites[hc->fallback_idx] : NULL;
		}
	}

	const hw_site *wild_match = NULL;
	const hw_site *fallback = NULL;
	for (int i = 0; i < t->count; i++) {
		const hw_site *s = &t->sites[i];
		int rank = site_host_match_rank(&s->hosts, host, len);
		if (rank == 2) return s;
		if (rank == 1 && !wild_match) wild_match = s;
		if (!fallback && s->catch_all) fallback = s;
	}
	return wild_match ? wild_match : fallback;
}

const hw_site *hw_site_match_explicit_host(const hw_site_table *t, const char *host, size_t host_len) {
	if (!t || t->count == 0 || !host || host_len == 0) return NULL;
	char norm[256];
	if (hw_hostname_normalize(norm, sizeof(norm), host, host_len) != 0) return NULL;
	size_t nlen = strlen(norm);
	// Match exact hostnames only (rank == 2); never hijack arbitrary wildcard subdomains
	// (*.fracit.al, *.wisp.baby) that may be hosted externally (e.g. Cloudflare Pages).
	if (t->count >= 2 && nlen > 0) {
		const host_match_cache *hc = host_cache_get(t);
		if (!hc->overflow) {
			uint32_t h = fnv1a_32(norm, nlen);
			size_t pos = h & (HW_HOST_HASH_CAP - 1u);
			for (;;) {
				const host_exact_slot *es = &hc->exact[pos];
				if (es->site_idx < 0) return NULL;
				if (es->hash == h) {
					const hw_site *s = &t->sites[es->site_idx];
					const char *e = s->hosts.pool + s->hosts.off[es->host_idx];
					if (s->hosts.len[es->host_idx] == nlen && memcmp(e, norm, nlen) == 0) {
						return es->explicit_site_idx >= 0 ? &t->sites[es->explicit_site_idx] : NULL;
					}
				}
				pos = (pos + 1u) & (HW_HOST_HASH_CAP - 1u);
			}
		}
	}
	for (int i = 0; i < t->count; i++) {
		const hw_site *s = &t->sites[i];
		if (s->catch_all) continue;
		if (site_host_match_rank(&s->hosts, norm, nlen) == 2) return s;
	}
	return NULL;
}

int hw_site_glob_match(const char *pattern, const char *str) {
	const char *p = pattern, *s = str;
	const char *star = NULL, *ss = NULL;
	while (*s) {
		if (*p == '?' || *p == *s) {
			p++;
			s++;
		} else if (*p == '*') {
			star = p++;
			ss = s;
		} else if (star) {
			p = star + 1;
			s = ++ss;
		} else {
			return 0;
		}
	}
	while (*p == '*') p++;
	return *p == '\0';
}

#define HW_EXACT_HASH_CAP    128u // power of 2, >= 2 * HW_SITE_MAX_ROUTES
#define HW_EXACT_CACHE_SLOTS 8u

typedef struct exact_route_cache {
	const hw_site *site;
	uint64_t epoch;
	int route_count;
	int exact_prefix;
	uint32_t hashes[HW_EXACT_HASH_CAP];
	int8_t idx[HW_EXACT_HASH_CAP];
} exact_route_cache;

static _Thread_local exact_route_cache g_exact_cache[HW_EXACT_CACHE_SLOTS];

static uint32_t fnv1a_32(const char *s, size_t len) {
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < len; i++) {
		h ^= (uint8_t)s[i];
		h *= 16777619u;
	}
	return h;
}

static const exact_route_cache *exact_cache_get(const hw_site *site) {
	uint64_t epoch = atomic_load_explicit(&g_site_epoch, memory_order_acquire);
	size_t slot = (((uintptr_t)site) >> 6) & (HW_EXACT_CACHE_SLOTS - 1u);
	exact_route_cache *c = &g_exact_cache[slot];
	if (c->site == site && c->epoch == epoch && c->route_count == site->route_count) return c;

	c->site = site;
	c->epoch = epoch;
	c->route_count = site->route_count;
	int exact_prefix = 0;
	while (exact_prefix < site->route_count && site->routes[exact_prefix].match == HW_ROUTE_EXACT) exact_prefix++;
	c->exact_prefix = exact_prefix;
	if (exact_prefix < 2) return c;

	memset(c->idx, -1, sizeof(c->idx));
	for (int i = 0; i < exact_prefix; i++) {
		const hw_site_route *rt = &site->routes[i];
		size_t plen = rt->pattern_len ? rt->pattern_len : strlen(rt->pattern);
		uint32_t h = fnv1a_32(rt->pattern, plen);
		size_t pos = h & (HW_EXACT_HASH_CAP - 1u);
		for (;;) {
			int8_t cur = c->idx[pos];
			if (cur < 0) {
				c->idx[pos] = (int8_t)i;
				c->hashes[pos] = h;
				break;
			}
			// Preserve first-match precedence when duplicate exact patterns appear.
			if (c->hashes[pos] == h) {
				const hw_site_route *prev = &site->routes[cur];
				size_t prev_len = prev->pattern_len ? prev->pattern_len : strlen(prev->pattern);
				if (prev_len == plen && memcmp(prev->pattern, rt->pattern, plen) == 0) break;
			}
			pos = (pos + 1u) & (HW_EXACT_HASH_CAP - 1u);
		}
	}
	return c;
}

static const char *clean_path_fast(const char *target, size_t *len_out) {
	if (!target || target[0] != '/') return NULL;
	char prev = '/';
	const char *p = target + 1;
	while (*p) {
		unsigned char ch = (unsigned char)*p;
		if (ch == '?') break;
		if (ch == '%' || ch == '\\' || ch < 0x20 || ch == 0x7f) return NULL;
		if (ch == '/' && prev == '/') return NULL;
		if (ch == '.' && prev == '/') return NULL;
		prev = (char)ch;
		p++;
	}
	size_t len = (size_t)(p - target);
	if (len >= 4096) return NULL;
	*len_out = len;
	return target;
}

static int decode_clean_path(const char *target, char *out, size_t cap, size_t *len_out);

const hw_site_route *hw_site_match_route(const hw_site *site, const char *req_target) {
	if (!site || !req_target || site->route_count <= 0) return NULL;
	size_t path_len = 0;
	const char *path = clean_path_fast(req_target, &path_len);
	char path_buf[4096];
	int path_nul = 0;
	if (!path) {
		// Match routes against the percent-decoded, slash-collapsed path so "//admin" or "/%61dmin"
		// cannot bypass a route rule and fall through to static file serving.
		if (decode_clean_path(req_target, path_buf, sizeof(path_buf), &path_len) != 0) return NULL;
		path = path_buf;
		path_nul = 1;
	} else {
		path_nul = (path[path_len] == '\0');
	}

	int start = 0;
	const exact_route_cache *ec = exact_cache_get(site);
	if (ec->exact_prefix >= 2) {
		uint32_t h = fnv1a_32(path, path_len);
		size_t pos = h & (HW_EXACT_HASH_CAP - 1u);
		for (;;) {
			int8_t ri = ec->idx[pos];
			if (ri < 0) break;
			if (ec->hashes[pos] == h) {
				const hw_site_route *rt = &site->routes[ri];
				size_t rlen = rt->pattern_len ? rt->pattern_len : strlen(rt->pattern);
				if (rlen == path_len && memcmp(path, rt->pattern, path_len) == 0) return rt;
			}
			pos = (pos + 1u) & (HW_EXACT_HASH_CAP - 1u);
		}
		start = ec->exact_prefix;
	}

	for (int i = start; i < site->route_count; i++) {
		const hw_site_route *rt = &site->routes[i];
		if (rt->match == HW_ROUTE_PREFIX) {
			size_t n = rt->pattern_len ? rt->pattern_len : strlen(rt->pattern);
			if (path_len >= n && memcmp(path, rt->pattern, n) == 0) {
				// "/api" matches "/api" and "/api/foo", not "/apiv2"; "/" matches everything.
				if (n == 1 || rt->pattern[n - 1] == '/' || path_len == n || path[n] == '/') return rt;
			}
		} else if (rt->match == HW_ROUTE_EXACT) {
			size_t rlen = rt->pattern_len ? rt->pattern_len : strlen(rt->pattern);
			if (rlen == path_len && memcmp(path, rt->pattern, path_len) == 0) return rt;
		} else if (rt->match == HW_ROUTE_GLOB) {
			if (!path_nul) {
				memcpy(path_buf, path, path_len);
				path_buf[path_len] = '\0';
				path = path_buf;
				path_nul = 1;
			}
			if (hw_site_glob_match(rt->pattern, path)) return rt;
		}
	}
	return NULL;
}

const char *hw_mime_type(const char *path) {
	const char *dot = strrchr(path, '.');
	if (!dot || strchr(dot, '/')) return "application/octet-stream";
	const char *ext = dot + 1;
	// Sorted strictly in ascending ASCII order for O(log N) binary search.
	static const struct {
		const char *ext;
		const char *mime;
	} table[] = {
	    {"7z", "application/x-7z-compressed"},
	    {"aac", "audio/aac"},
	    {"apk", "application/vnd.android.package-archive"},
	    {"atom", "application/atom+xml; charset=utf-8"},
	    {"avif", "image/avif"},
	    {"bin", "application/octet-stream"},
	    {"bmp", "image/bmp"},
	    {"br", "application/octet-stream"},
	    {"cjs", "application/javascript; charset=utf-8"},
	    {"css", "text/css; charset=utf-8"},
	    {"csv", "text/csv; charset=utf-8"},
	    {"deb", "application/vnd.debian.binary-package"},
	    {"dmg", "application/x-apple-diskimage"},
	    {"eot", "application/vnd.ms-fontobject"},
	    {"exe", "application/octet-stream"},
	    {"exr", "image/x-exr"},
	    {"flac", "audio/flac"},
	    {"gif", "image/gif"},
	    {"glb", "model/gltf-binary"},
	    {"gltf", "model/gltf+json"},
	    {"gz", "application/gzip"},
	    {"hdr", "image/vnd.radiance"},
	    {"htm", "text/html; charset=utf-8"},
	    {"html", "text/html; charset=utf-8"},
	    {"ico", "image/x-icon"},
	    {"img", "application/octet-stream"},
	    {"iso", "application/x-iso9660-image"},
	    {"jar", "application/java-archive"},
	    {"jpeg", "image/jpeg"},
	    {"jpg", "image/jpeg"},
	    {"js", "application/javascript; charset=utf-8"},
	    {"json", "application/json; charset=utf-8"},
	    {"jxl", "image/jxl"},
	    {"m3u8", "application/vnd.apple.mpegurl"},
	    {"m4a", "audio/mp4"},
	    {"m4v", "video/x-m4v"},
	    {"map", "application/json; charset=utf-8"},
	    {"md", "text/markdown; charset=utf-8"},
	    {"mjs", "application/javascript; charset=utf-8"},
	    {"mov", "video/quicktime"},
	    {"mp3", "audio/mpeg"},
	    {"mp4", "video/mp4"},
	    {"mpd", "application/dash+xml"},
	    {"obj", "model/obj"},
	    {"oga", "audio/ogg"},
	    {"ogg", "audio/ogg"},
	    {"ogv", "video/ogg"},
	    {"opus", "audio/opus"},
	    {"otf", "font/otf"},
	    {"pdf", "application/pdf"},
	    {"png", "image/png"},
	    {"rpm", "application/x-rpm"},
	    {"rss", "application/rss+xml; charset=utf-8"},
	    {"svg", "image/svg+xml"},
	    {"tar", "application/x-tar"},
	    {"ts", "video/mp2t"},
	    {"ttf", "font/ttf"},
	    {"txt", "text/plain; charset=utf-8"},
	    {"vds", "application/octet-stream"},
	    {"vext", "application/octet-stream"},
	    {"vpack", "application/octet-stream"},
	    {"wasm", "application/wasm"},
	    {"wav", "audio/wav"},
	    {"webm", "video/webm"},
	    {"webmanifest", "application/manifest+json; charset=utf-8"},
	    {"webp", "image/webp"},
	    {"woff", "font/woff"},
	    {"woff2", "font/woff2"},
	    {"xml", "application/xml; charset=utf-8"},
	    {"zip", "application/zip"},
	    {"zst", "application/zstd"},
	};
	char lower[24];
	size_t n = 0;
	while (ext[n] && n < sizeof(lower) - 1) {
		lower[n] = (char)ascii_lower((unsigned char)ext[n]);
		n++;
	}
	if (ext[n] != '\0' || n == 0) return "application/octet-stream";
	lower[n] = '\0';

	// Fast dispatch for high-frequency web asset extensions before binary searching the full table.
	switch (n) {
	case 2:
		if (lower[0] == 'j' && lower[1] == 's') return "application/javascript; charset=utf-8";
		break;
	case 3:
		if (memcmp(lower, "css", 3) == 0) return "text/css; charset=utf-8";
		if (memcmp(lower, "png", 3) == 0) return "image/png";
		if (memcmp(lower, "svg", 3) == 0) return "image/svg+xml";
		if (memcmp(lower, "jpg", 3) == 0) return "image/jpeg";
		if (memcmp(lower, "mjs", 3) == 0) return "application/javascript; charset=utf-8";
		if (memcmp(lower, "ico", 3) == 0) return "image/x-icon";
		if (memcmp(lower, "mp4", 3) == 0) return "video/mp4";
		if (memcmp(lower, "txt", 3) == 0) return "text/plain; charset=utf-8";
		break;
	case 4:
		if (memcmp(lower, "html", 4) == 0) return "text/html; charset=utf-8";
		if (memcmp(lower, "json", 4) == 0) return "application/json; charset=utf-8";
		if (memcmp(lower, "wasm", 4) == 0) return "application/wasm";
		if (memcmp(lower, "webp", 4) == 0) return "image/webp";
		break;
	case 5:
		if (memcmp(lower, "woff2", 5) == 0) return "font/woff2";
		break;
	default:
		break;
	}

	size_t lo = 0, hi = HW_ARRAY_LEN(table);
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		int cmp = strcmp(lower, table[mid].ext);
		if (cmp == 0) return table[mid].mime;
		if (cmp < 0) {
			hi = mid;
		} else {
			lo = mid + 1;
		}
	}
	return "application/octet-stream";
}

static int hex_val(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

// Decode percent-encoded URL path (stopping at '?') and reject traversal, NUL or backslashes.
static int decode_clean_path(const char *target, char *out, size_t cap, size_t *len_out) {
	if (!target || target[0] != '/') return -1;
	size_t o = 0;
	for (const char *p = target; *p && *p != '?'; p++) {
		char ch = *p;
		if (ch == '%') {
			int hi = p[1] ? hex_val(p[1]) : -1;
			int lo = hi >= 0 && p[2] ? hex_val(p[2]) : -1;
			if (hi < 0 || lo < 0) return -1;
			ch = (char)((hi << 4) | lo);
			p += 2;
		}
		if (ch == '\0' || ch == '\\' || (unsigned char)ch < 0x20 || (unsigned char)ch == 0x7f) return -1;
		// Collapse consecutive slashes.
		if (ch == '/' && o > 0 && out[o - 1] == '/') continue;
		if (o + 1 >= cap) return -1;
		out[o++] = ch;
	}
	out[o] = '\0';
	// Reject any "." or ".." path component (prevents both traversal and /./route bypasses).
	const char *seg = out;
	while (*seg) {
		if (*seg == '/') seg++;
		const char *next = strchr(seg, '/');
		size_t slen = next ? (size_t)(next - seg) : strlen(seg);
		if ((slen == 1 && seg[0] == '.') || (slen == 2 && seg[0] == '.' && seg[1] == '.')) return -1;
		if (!next) break;
		seg = next + 1;
	}
	if (len_out) *len_out = o;
	return 0;
}

// Reject any path segment starting with '.' (such as /.git/HEAD, /.env, /dir/.secret),
// except a top-level "/.well-known/" directory (ACME HTTP-01 and security.txt).
static int path_has_hidden_segment(const char *clean) {
	const char *seg = clean;
	int depth = 0;
	while (*seg) {
		if (*seg == '/') seg++;
		if (!*seg) break;
		const char *next = strchr(seg, '/');
		size_t slen = next ? (size_t)(next - seg) : strlen(seg);
		if (seg[0] == '.') {
			if (!(depth == 0 && next != NULL && slen == 11 && memcmp(seg, ".well-known", 11) == 0)) return 1;
		}
		if (!next) break;
		seg = next + 1;
		depth++;
	}
	return 0;
}

static unsigned parse_accept_enc_mask(const char *ae) {
	if (!ae || !*ae) return 0;
	unsigned mask = 0;
	const char *p = ae;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',' && *p != ';') p++;
		const char *end = p;
		while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
		int qzero = 0;
		while (*p == ';') {
			p++;
			while (*p == ' ' || *p == '\t') p++;
			if (*p == 'q' || *p == 'Q') {
				const char *q = p + 1;
				while (*q == ' ' || *q == '\t') q++;
				if (*q == '=') {
					q++;
					while (*q == ' ' || *q == '\t') q++;
					// Fast path for q=0, q=0.0*, q=1 without calling strtod().
					if (*q == '0') {
						const char *r = q + 1;
						if (*r == '.') {
							r++;
							while (*r == '0') r++;
						}
						if (*r == '\0' || *r == ',' || *r == ';' || *r == ' ' || *r == '\t') {
							qzero = 1;
						} else {
							char *qend = NULL;
							double qv = strtod(q, &qend);
							if (qend > q && qv <= 0.0) qzero = 1;
						}
					} else if (*q != '1') {
						char *qend = NULL;
						double qv = strtod(q, &qend);
						if (qend > q && qv <= 0.0) qzero = 1;
					}
				}
			}
			while (*p && *p != ';' && *p != ',') p++;
		}
		if (!qzero) {
			size_t len = (size_t)(end - start);
			if (len == 4) {
				if (ascii_ieq_n(start, 4, "gzip")) mask |= 1u;
				else if (ascii_ieq_n(start, 4, "zstd")) mask |= 4u;
			} else if (len == 2 && ascii_ieq_n(start, 2, "br")) {
				mask |= 2u;
			}
		}
	}
	return mask;
}

const char *hw_site_enc_pref(const char *accept_encoding) {
	static const char *const TAGS[8] = {"raw", "g", "b", "bg", "z", "zg", "zb", "zbg"};
	return TAGS[parse_accept_enc_mask(accept_encoding)];
}

hw_asset_cache *hw_site_table_asset_cache(hw_site_table *t) {
	if (!t) return NULL;
	hw_asset_cache *c = atomic_load_explicit(&t->asset_cache, memory_order_acquire);
	if (c) return c;
	hw_asset_cache *fresh = hw_asset_cache_new(0, 0);
	if (!fresh) return NULL;
	hw_asset_cache *expected = NULL;
	if (!atomic_compare_exchange_strong_explicit(&t->asset_cache, &expected, fresh, memory_order_acq_rel,
	                                             memory_order_acquire)) {
		hw_asset_cache_free(fresh);
		return expected;
	}
	return fresh;
}

static int glob_match_ci(const char *pattern, const char *str) {
	const char *p = pattern, *s = str;
	const char *star = NULL, *ss = NULL;
	while (*s) {
		if (*p == '?' || tolower((unsigned char)*p) == tolower((unsigned char)*s)) {
			p++;
			s++;
		} else if (*p == '*') {
			star = p++;
			ss = s;
		} else if (star) {
			p = star + 1;
			s = ++ss;
		} else {
			return 0;
		}
	}
	while (*p == '*') p++;
	return *p == '\0';
}

static int path_is_denied(const hw_site *site, const char *rel_path) {
	if (!site || site->deny_glob_count <= 0 || !rel_path || !*rel_path) return 0;
	char norm[PATH_MAX];
	size_t rlen = strlen(rel_path);
	size_t n = (rel_path[0] == '/') ? rlen : rlen + 1u;
	if (n == 0 || n >= sizeof(norm)) return 1;
	if (rel_path[0] == '/') {
		memcpy(norm, rel_path, rlen + 1u);
	} else {
		norm[0] = '/';
		memcpy(norm + 1, rel_path, rlen + 1u);
	}
	char base[PATH_MAX];
	memcpy(base, norm, n + 1u);
	size_t blen = n;
	unsigned char last = blen ? ((unsigned char)base[blen - 1] | 0x20u) : 0u;
	if (blen > 4 && last == 't' && strcasecmp(base + blen - 4, ".zst") == 0) {
		base[blen - 4] = '\0';
	} else if (blen > 3 && ((last == 'r' && strcasecmp(base + blen - 3, ".br") == 0) ||
	                        (last == 'z' && strcasecmp(base + blen - 3, ".gz") == 0))) {
		base[blen - 3] = '\0';
	}
	for (int i = 0; i < site->deny_glob_count; i++) {
		if (glob_match_ci(site->deny_globs[i], norm) || glob_match_ci(site->deny_globs[i], base)) return 1;
	}
	return 0;
}

// Skip precompressed sidecar lookups for formats that are already compressed (including raw
// JS-decoded .vds.br / .vpack.br / .vext.br / .wasm.br assets that end in .br).
static int path_is_already_compressed(const char *path) {
	const char *dot = strrchr(path, '.');
	if (!dot || strchr(dot, '/')) return 0;
	const char *ext = dot + 1;
	static const char *const exts[] = {
	    "7z",  "aac", "avif", "br",  "flac", "gif", "gz",   "jpeg", "jpg",  "jxl",   "m4a", "m4v",
	    "mp3", "mp4", "oga",  "ogg", "opus", "png", "webm", "webp", "woff", "woff2", "zip", "zst",
	};
	char lower[16];
	size_t n = 0;
	while (ext[n] && n < sizeof(lower) - 1) {
		lower[n] = (char)tolower((unsigned char)ext[n]);
		n++;
	}
	if (ext[n] != '\0' || n == 0) return 0;
	lower[n] = '\0';

	size_t lo = 0, hi = HW_ARRAY_LEN(exts);
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		int cmp = strcmp(lower, exts[mid]);
		if (cmp == 0) return 1;
		if (cmp < 0) {
			hi = mid;
		} else {
			lo = mid + 1;
		}
	}
	return 0;
}

#if defined(O_NOFOLLOW) && defined(O_DIRECTORY)
// Walk parent directory components of `rel_path` strictly inside `root` once, returning the
// pinned parent dirfd (with *own_dirfd = 1 if it must be closed by caller) and the leaf filename.
static int open_contained_parent(int root_fd, const char *root, const char *rel_path, int *own_dirfd,
                                 const char **base_out) {
	const char *p = rel_path;
	while (*p == '/') p++;
	if (!*p) return -1;

	int dir_flags = O_RDONLY | O_DIRECTORY;
#ifdef O_CLOEXEC
	dir_flags |= O_CLOEXEC;
#endif
	int own = 0;
	int dirfd = root_fd;
	if (dirfd < 0) {
		dirfd = open(root, dir_flags);
		if (dirfd < 0) return -1;
		own = 1;
	}

	char comp[NAME_MAX + 1];
	for (;;) {
		const char *slash = strchr(p, '/');
		if (!slash) {
			size_t blen = strlen(p);
			if (blen == 0 || blen >= sizeof(comp) || (blen == 1 && p[0] == '.') ||
			    (blen == 2 && p[0] == '.' && p[1] == '.')) {
				if (own) close(dirfd);
				return -1;
			}
			*own_dirfd = own;
			*base_out = p;
			return dirfd;
		}
		size_t clen = (size_t)(slash - p);
		if (clen == 0 || clen >= sizeof(comp) || (clen == 1 && p[0] == '.') ||
		    (clen == 2 && p[0] == '.' && p[1] == '.')) {
			if (own) close(dirfd);
			return -1;
		}
		memcpy(comp, p, clen);
		comp[clen] = '\0';
		int next = openat(dirfd, comp, dir_flags | O_NOFOLLOW);
		if (own) close(dirfd);
		if (next < 0) return -1;
		dirfd = next;
		own = 1;
		p = slash + 1;
		if (!*p) {
			close(dirfd);
			return -1;
		}
	}
}

static int open_leaf_regular(int dirfd, const char *name, struct stat *st_out) {
	int file_flags = O_RDONLY | O_NOFOLLOW;
#ifdef O_NONBLOCK
	file_flags |= O_NONBLOCK;
#endif
#ifdef O_CLOEXEC
	file_flags |= O_CLOEXEC;
#endif
	int fd = openat(dirfd, name, file_flags);
	if (fd < 0) return -1;
	if (fstat(fd, st_out) != 0 || !S_ISREG(st_out->st_mode) || st_out->st_size < 0) {
		close(fd);
		return -1;
	}
	return fd;
}
#else
// Open `rel_path` strictly inside `root` without a symlink escape.
static int open_contained_file(int root_fd, const char *root, const char *rel_path, struct stat *st_out) {
	const char *p = rel_path;
	while (*p == '/') p++;
	if (!*p) return -1;
	(void)root_fd;
	char candidate[PATH_MAX];
	int cn = snprintf(candidate, sizeof(candidate), "%s/%s", strcmp(root, "/") == 0 ? "" : root, p);
	if (cn <= 0 || (size_t)cn >= sizeof(candidate)) return -1;
	char real_file[PATH_MAX];
	if (!hw_sys_realpath(candidate, real_file, sizeof(real_file))) return -1;
	size_t rlen = strlen(root);
	if (strncmp(real_file, root, rlen) != 0) return -1;
	if (rlen > 1 && real_file[rlen] != '/' && real_file[rlen] != '\0') return -1;
	int flags = O_RDONLY;
#ifdef O_NONBLOCK
	flags |= O_NONBLOCK;
#endif
#ifdef O_CLOEXEC
	flags |= O_CLOEXEC;
#endif
	int fd = open(real_file, flags);
	if (fd < 0) return -1;
	if (fstat(fd, st_out) != 0 || !S_ISREG(st_out->st_mode) || st_out->st_size < 0) {
		close(fd);
		return -1;
	}
	return fd;
}
#endif

static int path_is_immutable(const hw_site *site, const char *clean_path) {
	if (site->mode == HW_SITE_NEXTJS && strncmp(clean_path, "/_next/static/", 14) == 0) return 1;
	if (site->mode == HW_SITE_ASTRO && strncmp(clean_path, "/_astro/", 8) == 0) return 1;
	if (site->mode == HW_SITE_SPA && strncmp(clean_path, "/assets/", 8) == 0) return 1;
	return 0;
}

static int path_has_extension(const char *clean_path) {
	const char *slash = strrchr(clean_path, '/');
	const char *base = slash ? slash + 1 : clean_path;
	const char *dot = strrchr(base, '.');
	return dot != NULL && dot != base;
}

// Unity WebGL builds ship precompressed .js.br/.wasm.br/.data.br/.symbols.json.br (and .gz)
// assets that the browser expects decompressed via Content-Encoding with the inner MIME type.
// Keep raw JS-decoded vibeOS .vds.br/.vpack.br/.vext.br/.aot.br/.dll.br/.json.br assets untouched.
static int unity_precompressed_type(const char *path, const char **mime_out, const char **enc_out) {
#define UTYPE(suf, mime, enc) {suf, sizeof(suf) - 1, mime, enc}
	static const struct {
		const char *suffix;
		size_t suffix_len;
		const char *mime;
		const char *enc;
	} table[] = {
	    UTYPE(".js.br", "application/javascript; charset=utf-8", "br"),
	    UTYPE(".wasm.br", "application/wasm", "br"),
	    UTYPE(".data.br", "application/octet-stream", "br"),
	    UTYPE(".symbols.json.br", "application/octet-stream", "br"),
	    UTYPE(".js.gz", "application/javascript; charset=utf-8", "gzip"),
	    UTYPE(".wasm.gz", "application/wasm", "gzip"),
	    UTYPE(".data.gz", "application/octet-stream", "gzip"),
	    UTYPE(".symbols.json.gz", "application/octet-stream", "gzip"),
	};
#undef UTYPE
	size_t len = strlen(path);
	if (len <= 6) return 0;
	unsigned char last = (unsigned char)path[len - 1];
	if (last >= 'A' && last <= 'Z') last = (unsigned char)(last + 32);
	if (last != 'r' && last != 'z') return 0;
	for (size_t i = 0; i < HW_ARRAY_LEN(table); i++) {
		size_t slen = table[i].suffix_len;
		if (len > slen && (unsigned char)table[i].suffix[slen - 1] == last &&
		    strcasecmp(path + len - slen, table[i].suffix) == 0) {
			*mime_out = table[i].mime;
			*enc_out = table[i].enc;
			return 1;
		}
	}
	return 0;
}

static int open_with_precompress(const hw_site *site, int root_fd, const char *root, const char *rel_path,
                                 unsigned parsed_enc_mask, const char *mime_path, const char *cache_ctrl, int status,
                                 hw_static_target *out) {
	// Enforce deny-globs on the resolved path so clean-URL expansion (/secret -> /secret.html or
	// /admin -> /admin/index.html) cannot bypass deny rules.
	if (site && site->deny_glob_count > 0 && path_is_denied(site, rel_path)) return -1;

	static const struct {
		const char *ext;
		size_t ext_len;
		const char *enc;
		unsigned bit;
	} encs[] = {
	    {".zst", 4, "zstd", 4u},
	    {".br", 3, "br", 2u},
	    {".gz", 3, "gzip", 1u},
	};
	struct stat st;
	int fd = -1;
	const char *chosen_enc = NULL;
	int already_compressed = path_is_already_compressed(mime_path);
	unsigned enc_mask = (!already_compressed) ? parsed_enc_mask : 0u;

#if defined(O_NOFOLLOW) && defined(O_DIRECTORY)
	int own_dirfd = 0;
	const char *leaf = NULL;
	int dirfd = open_contained_parent(root_fd, root, rel_path, &own_dirfd, &leaf);
	if (dirfd < 0) return -1;
	if (enc_mask != 0) {
		size_t leaf_len = strlen(leaf);
		char sidecar[NAME_MAX + 1];
		for (size_t i = 0; i < HW_ARRAY_LEN(encs); i++) {
			if ((enc_mask & encs[i].bit) == 0) continue;
			if (leaf_len + encs[i].ext_len >= sizeof(sidecar)) continue;
			memcpy(sidecar, leaf, leaf_len);
			memcpy(sidecar + leaf_len, encs[i].ext, encs[i].ext_len + 1);
			fd = open_leaf_regular(dirfd, sidecar, &st);
			if (fd >= 0) {
				chosen_enc = encs[i].enc;
				break;
			}
		}
	}
	if (fd < 0) fd = open_leaf_regular(dirfd, leaf, &st);
	if (own_dirfd) close(dirfd);
#else
	if (enc_mask != 0) {
		size_t rlen = strlen(rel_path);
		char sidecar[PATH_MAX];
		for (size_t i = 0; i < HW_ARRAY_LEN(encs); i++) {
			if ((enc_mask & encs[i].bit) == 0) continue;
			if (rlen + encs[i].ext_len >= sizeof(sidecar)) continue;
			memcpy(sidecar, rel_path, rlen);
			memcpy(sidecar + rlen, encs[i].ext, encs[i].ext_len + 1);
			fd = open_contained_file(root_fd, root, sidecar, &st);
			if (fd >= 0) {
				chosen_enc = encs[i].enc;
				break;
			}
		}
	}
	if (fd < 0) fd = open_contained_file(root_fd, root, rel_path, &st);
#endif
	if (fd < 0) return -1;

	out->status = status;
	out->fd = fd;
	out->size = (uint64_t)st.st_size;
	out->mtime = (int64_t)st.st_mtime;
	{
		char *ep = out->etag;
		*ep++ = 'W';
		*ep++ = '/';
		*ep++ = '"';
		ep += u64_to_hex(out->size, ep);
		*ep++ = '-';
		ep += u64_to_hex((uint64_t)out->mtime, ep);
		*ep++ = '"';
		*ep = '\0';
	}
	const char *unity_mime = NULL;
	const char *unity_enc = NULL;
	if (!chosen_enc && already_compressed && unity_precompressed_type(mime_path, &unity_mime, &unity_enc)) {
		out->content_type = unity_mime;
		out->content_encoding = unity_enc;
	} else {
		out->content_type = hw_mime_type(mime_path);
		out->content_encoding = chosen_enc;
	}
	out->cache_control = cache_ctrl;
	out->vary_encoding = !already_compressed;
	if (chosen_enc && root && *root && rel_path && *rel_path) {
		size_t rlen = strlen(root);
		size_t plen = strlen(rel_path);
		int need_slash = (rel_path[0] != '/');
		if (rlen + (size_t)need_slash + plen < sizeof(out->plain_path)) {
			memcpy(out->plain_path, root, rlen);
			if (need_slash) out->plain_path[rlen++] = '/';
			memcpy(out->plain_path + rlen, rel_path, plen + 1);
		}
	}
	return 0;
}

int hw_site_resolve_file(const hw_site *site, const char *subroot, const char *req_target, const char *accept_encoding,
                         const char *cache_override, hw_static_target *out) {
	memset(out, 0, sizeof(*out));
	out->fd = -1;
	out->status = 404;

	char clean[4096];
	size_t clean_len = 0;
	if (decode_clean_path(req_target, clean, sizeof(clean), &clean_len) != 0) return -1;

	if (path_has_hidden_segment(clean)) {
		out->status = 404;
		out->fd = -1;
		return 0;
	}

	// Enforce deny-glob backstop (e.g. *.map, *.d.ts, *.env*) before touching the filesystem.
	if (site->deny_glob_count > 0 && path_is_denied(site, clean)) {
		out->status = 404;
		out->fd = -1;
		return 0;
	}

	char sub_real[PATH_MAX];
	const char *root = site->root;
	int root_fd = (site->has_root_fd && site->root_fd >= 0) ? site->root_fd : -1;
	if (subroot && *subroot) {
		if (!hw_sys_realpath(subroot, sub_real, sizeof(sub_real))) return 0;
		root = sub_real;
		root_fd = -1;
	}
	if (!root || !*root) return 0;

	unsigned enc_mask = (accept_encoding && *accept_encoding) ? parse_accept_enc_mask(accept_encoding) : 0u;
	char rel[PATH_MAX];
	int is_dir_req = (clean_len > 0 && clean[clean_len - 1] == '/');
	const char *cache_ctrl = cache_override && *cache_override ? cache_override
	                         : path_is_immutable(site, clean)  ? "public, max-age=31536000, immutable"
	                                                           : NULL;

	// 1. Direct file match (or /index.html when path ends in '/').
	if (is_dir_req) {
		if (clean_len + 10 < sizeof(rel)) {
			memcpy(rel, clean, clean_len);
			memcpy(rel + clean_len, "index.html", 11);
			const char *cc = cache_ctrl ? cache_ctrl : "public, max-age=0, must-revalidate";
			if (open_with_precompress(site, root_fd, root, rel, enc_mask, rel, cc, 200, out) == 0) return 0;
		}
	} else {
		const char *mime = hw_mime_type(clean);
		const char *cc = cache_ctrl                           ? cache_ctrl
		                 : strncmp(mime, "text/html", 9) == 0 ? "public, max-age=0, must-revalidate"
		                                                      : "public, max-age=3600";
		if (open_with_precompress(site, root_fd, root, clean, enc_mask, clean, cc, 200, out) == 0) return 0;

		// 2. Clean URL resolution: /foo -> /foo/index.html (all modes), then /foo.html (Astro).
		if (clean_len + 11 < sizeof(rel)) {
			memcpy(rel, clean, clean_len);
			memcpy(rel + clean_len, "/index.html", 12);
			const char *dir_cc = cache_ctrl ? cache_ctrl : "public, max-age=0, must-revalidate";
			if (open_with_precompress(site, root_fd, root, rel, enc_mask, rel, dir_cc, 200, out) == 0) return 0;
		}
		if (site->mode == HW_SITE_ASTRO && !path_has_extension(clean)) {
			if (clean_len + 5 < sizeof(rel)) {
				memcpy(rel, clean, clean_len);
				memcpy(rel + clean_len, ".html", 6);
				const char *html_cc = cache_ctrl ? cache_ctrl : "public, max-age=0, must-revalidate";
				if (open_with_precompress(site, root_fd, root, rel, enc_mask, rel, html_cc, 200, out) == 0) {
					return 0;
				}
			}
		}
	}

	// 3. SPA fallback: non-asset routes fall back to /index.html with 200 OK.
	if (site->mode == HW_SITE_SPA && !path_has_extension(clean) && strncmp(clean, "/assets/", 8) != 0) {
		const char *cc = cache_ctrl ? cache_ctrl : "public, max-age=0, must-revalidate";
		if (open_with_precompress(site, root_fd, root, "/index.html", enc_mask, "/index.html", cc, 200, out) == 0) {
			return 0;
		}
	}

	// 4. Custom 404 page (e.g. Astro's 404.html) if present under root.
	if (site->error_404[0]) {
		if (open_with_precompress(site, root_fd, root, site->error_404, enc_mask, site->error_404, "no-store", 404,
		                          out) == 0) {
			return 0;
		}
	}

	return 0;
}

#define HW_SHA256_ETAG_CACHE_SLOTS 256

typedef struct {
	dev_t dev;
	ino_t ino;
	uint64_t size;
	int64_t mtime;
	char etag[80]; // strong quoted lowercase hex: "\"<64-hex>\""
	int valid;
} hw_sha256_etag_slot;

static pthread_mutex_t g_sha256_etag_mu = PTHREAD_MUTEX_INITIALIZER;
static hw_sha256_etag_slot g_sha256_etag_cache[HW_SHA256_ETAG_CACHE_SLOTS];

void hw_static_apply_sha256_etag(hw_static_target *target) {
	if (!target || target->fd < 0) return;
	// Hash the uncompressed plain file when serving a precompressed sidecar so identity/gzip/zstd
	// share one content-addressable strong ETag (with Vary: Accept-Encoding).
	int hash_fd = target->fd;
	int close_hash_fd = 0;
	if (target->content_encoding && target->plain_path[0]) {
		int flags = O_RDONLY;
#ifdef O_CLOEXEC
		flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
		flags |= O_NOFOLLOW;
#endif
		int pfd = open(target->plain_path, flags);
		if (pfd >= 0) {
			hash_fd = pfd;
			close_hash_fd = 1;
		}
	}
	struct stat st;
	if (fstat(hash_fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		if (close_hash_fd) close(hash_fd);
		return;
	}

	uint64_t h = ((uint64_t)st.st_dev * 11400714819323198485ULL) ^ ((uint64_t)st.st_ino * 14029467366897019727ULL);
	size_t idx = (size_t)(h % HW_SHA256_ETAG_CACHE_SLOTS);

	pthread_mutex_lock(&g_sha256_etag_mu);
	hw_sha256_etag_slot *slot = &g_sha256_etag_cache[idx];
	if (slot->valid && slot->dev == st.st_dev && slot->ino == st.st_ino && slot->size == (uint64_t)st.st_size &&
	    slot->mtime == (int64_t)st.st_mtime) {
		memcpy(target->etag, slot->etag, sizeof(target->etag));
		pthread_mutex_unlock(&g_sha256_etag_mu);
		if (close_hash_fd) close(hash_fd);
		return;
	}
	pthread_mutex_unlock(&g_sha256_etag_mu);

	hw_sha256_ctx ctx;
	hw_sha256_init(&ctx);
	uint8_t buf[65536];
	off_t off = 0;
	for (;;) {
		ssize_t n = pread(hash_fd, buf, sizeof(buf), off);
		if (n < 0) {
			if (errno == EINTR) continue;
			if (close_hash_fd) close(hash_fd);
			return;
		}
		if (n == 0) break;
		hw_sha256_update(&ctx, buf, (size_t)n);
		off += n;
	}
	if (close_hash_fd) close(hash_fd);
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256_final(&ctx, digest);

	static const char hex[] = "0123456789abcdef";
	char etag[80];
	etag[0] = '"';
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		etag[1 + 2 * i] = hex[digest[i] >> 4];
		etag[2 + 2 * i] = hex[digest[i] & 0x0f];
	}
	etag[1 + 2 * HW_SHA256_LEN] = '"';
	etag[2 + 2 * HW_SHA256_LEN] = '\0';

	pthread_mutex_lock(&g_sha256_etag_mu);
	slot = &g_sha256_etag_cache[idx];
	slot->dev = st.st_dev;
	slot->ino = st.st_ino;
	slot->size = (uint64_t)st.st_size;
	slot->mtime = (int64_t)st.st_mtime;
	memcpy(slot->etag, etag, 2 + 2 * HW_SHA256_LEN + 1);
	slot->valid = 1;
	pthread_mutex_unlock(&g_sha256_etag_mu);

	memcpy(target->etag, etag, 2 + 2 * HW_SHA256_LEN + 1);
}

int hw_etag_matches(const char *if_none_match, const char *etag) {
	if (!if_none_match || !*if_none_match || !etag || !*etag) return 0;
	const char *e = etag;
	if (e[0] == 'W' && e[1] == '/') e += 2;
	size_t elen = strlen(e);
	const char *p = if_none_match;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		if (*p == '*') return 1;
		const char *start = p;
		while (*p && *p != ',') p++;
		const char *end = p;
		while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
		if (end - start >= 2 && start[0] == 'W' && start[1] == '/') start += 2;
		if ((size_t)(end - start) == elen && memcmp(start, e, elen) == 0) return 1;
	}
	return 0;
}

static int only_ws(const char *s) {
	while (*s == ' ' || *s == '\t') s++;
	return *s == '\0';
}

int hw_parse_byte_range(const char *range_hdr, uint64_t total, uint64_t *start, uint64_t *end) {
	if (!range_hdr || !*range_hdr) return 0;
	while (*range_hdr == ' ' || *range_hdr == '\t') range_hdr++;
	if (strncasecmp(range_hdr, "bytes=", 6) != 0) return 0;
	const char *p = range_hdr + 6;
	// Multi-range requests fall back to full 200 (RFC 9110 section 14.1.2).
	if (strchr(p, ',') != NULL) return 0;
	if (total == 0) return -1;
	if (*p == '-') {
		// Suffix range: bytes=-N (last N bytes).
		p++;
		if (!isdigit((unsigned char)*p)) return 0;
		char *eptr = NULL;
		errno = 0;
		unsigned long long suffix = strtoull(p, &eptr, 10);
		if (errno || eptr == p || !only_ws(eptr) || suffix == 0) return -1;
		*start = suffix >= total ? 0 : total - (uint64_t)suffix;
		*end = total - 1;
		return 1;
	}
	if (!isdigit((unsigned char)*p)) return 0;
	char *dash = NULL;
	errno = 0;
	unsigned long long s = strtoull(p, &dash, 10);
	if (errno || dash == p || *dash != '-') return 0;
	if (s >= total) return -1;
	*start = (uint64_t)s;
	const char *q = dash + 1;
	if (only_ws(q)) {
		*end = total - 1;
		return 1;
	}
	if (!isdigit((unsigned char)*q)) return 0;
	char *eptr = NULL;
	errno = 0;
	unsigned long long e = strtoull(q, &eptr, 10);
	if (errno || eptr == q || !only_ws(eptr)) return 0;
	if (e < s) return -1;
	*end = e >= total ? total - 1 : (uint64_t)e;
	return 1;
}

static inline void append_hdr_kv(char *buf, size_t cap, size_t *off, const char *name, size_t nlen, const char *val,
                                 size_t vlen) {
	if (vlen == 0) return;
	size_t need = nlen + 2 + vlen + 2;
	if (*off + need >= cap) return;
	char *p = buf + *off;
	memcpy(p, name, nlen);
	p += nlen;
	*p++ = ':';
	*p++ = ' ';
	memcpy(p, val, vlen);
	p += vlen;
	*p++ = '\r';
	*p++ = '\n';
	*p = '\0';
	*off += need;
}

static inline void append_hdr_lit(char *buf, size_t cap, size_t *off, const char *name, size_t nlen, const char *val) {
	if (!val || !val[0]) return;
	append_hdr_kv(buf, cap, off, name, nlen, val, strlen(val));
}

#define APPEND_HDR_LIT(buf, cap, off, lit, val) append_hdr_lit((buf), (cap), (off), (lit), sizeof(lit) - 1, (val))

int hw_site_cors_varies(const hw_site *site) {
	if (!site || !site->cors_origin[0]) return 0;
	return strcmp(site->cors_origin, "reflect") == 0 || strchr(site->cors_origin, ' ') != NULL;
}

const char *hw_site_resolve_cors_origin(const hw_site *site, const char *req_origin, int *need_vary) {
	if (need_vary) *need_vary = 0;
	if (!site || !site->cors_origin[0]) return NULL;
	if (strcmp(site->cors_origin, "reflect") == 0) {
		if (need_vary) *need_vary = 1;
		if (req_origin && *req_origin && header_val_safe(req_origin)) return req_origin;
		return NULL;
	}
	if (strchr(site->cors_origin, ' ') != NULL) {
		if (need_vary) *need_vary = 1;
		if (!req_origin || !*req_origin || !header_val_safe(req_origin)) return NULL;
		size_t rlen = strlen(req_origin);
		const char *p = site->cors_origin;
		while (*p) {
			while (*p == ' ') p++;
			if (!*p) break;
			const char *end = p;
			while (*end && *end != ' ') end++;
			if ((size_t)(end - p) == rlen && memcmp(p, req_origin, rlen) == 0) return req_origin;
			p = end;
		}
		return NULL;
	}
	return site->cors_origin;
}

static int singleton_sec_hdr_idx(const char *name) {
	unsigned char c0 = ascii_lower((unsigned char)name[0]);
	size_t len = strlen(name);
	switch (c0) {
	case 'a':
		if (len == 27 && ascii_ieq_n(name, 27, "Access-Control-Allow-Origin")) return 6;
		break;
	case 'c':
		if (len == 26 && ascii_ieq_n(name, 26, "Cross-Origin-Opener-Policy")) return 0;
		if (len == 28 && ascii_ieq_n(name, 28, "Cross-Origin-Embedder-Policy")) return 1;
		if (len == 28 && ascii_ieq_n(name, 28, "Cross-Origin-Resource-Policy")) return 2;
		break;
	case 'r':
		if (len == 15 && ascii_ieq_n(name, 15, "Referrer-Policy")) return 4;
		break;
	case 's':
		if (len == 25 && ascii_ieq_n(name, 25, "Strict-Transport-Security")) return 3;
		break;
	case 'x':
		if (len == 22 && ascii_ieq_n(name, 22, "X-Content-Type-Options")) return 5;
		break;
	default:
		break;
	}
	return -1;
}

int hw_site_route_has_header(const hw_site_route *route, const char *name) {
	if (!route || !route->headers || route->header_count <= 0 || !name || !name[0]) return 0;
	for (int i = 0; i < route->header_count; i++) {
		if (route->headers[i].value[0] && ascii_ieq(route->headers[i].name, name)) return 1;
	}
	return 0;
}

static uint32_t fnv1a_32_ci(const char *s, size_t len) {
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < len; i++) {
		h ^= ascii_lower((unsigned char)s[i]);
		h *= 16777619u;
	}
	return h;
}

static inline uint64_t bloom_bit(const char *s, size_t len) {
	uint32_t h = fnv1a_32_ci(s, len);
	return (1ULL << (h & 63u)) | (1ULL << ((h >> 6) & 63u));
}

size_t hw_site_format_headers_for_route(const hw_site *site, const hw_site_route *route, const char *req_origin,
                                        int is_preflight, char *buf, size_t cap) {
	size_t off = 0;
	if (!site || cap == 0) return 0;
	buf[0] = '\0';

	const int scount = site->header_count;
	const int rcount = (route && route->headers) ? route->header_count : 0;

	// Fast path when neither site nor route adds custom headers.
	if (scount == 0 && rcount == 0) {
		APPEND_HDR_LIT(buf, cap, &off, "Cross-Origin-Opener-Policy", site->coop);
		APPEND_HDR_LIT(buf, cap, &off, "Cross-Origin-Embedder-Policy", site->coep);
		APPEND_HDR_LIT(buf, cap, &off, "Cross-Origin-Resource-Policy", site->corp);
		APPEND_HDR_LIT(buf, cap, &off, "Strict-Transport-Security", site->hsts);
		APPEND_HDR_LIT(buf, cap, &off, "Content-Security-Policy", site->csp);
		APPEND_HDR_LIT(buf, cap, &off, "Referrer-Policy", site->referrer_policy);
		APPEND_HDR_LIT(buf, cap, &off, "X-Frame-Options", site->x_frame_options);
		APPEND_HDR_LIT(buf, cap, &off, "X-Content-Type-Options", site->x_content_type_options);
		if (site->cors_origin[0]) {
			int need_vary = 0;
			const char *acao = hw_site_resolve_cors_origin(site, req_origin, &need_vary);
			if (acao) APPEND_HDR_LIT(buf, cap, &off, "Access-Control-Allow-Origin", acao);
			if (need_vary) APPEND_HDR_LIT(buf, cap, &off, "Vary", "Origin");
			if (is_preflight) {
				APPEND_HDR_LIT(buf, cap, &off, "Access-Control-Allow-Methods", site->cors_methods);
				APPEND_HDR_LIT(buf, cap, &off, "Access-Control-Allow-Headers", site->cors_headers);
				APPEND_HDR_LIT(buf, cap, &off, "Access-Control-Max-Age", "86400");
			}
		}
		return off;
	}

	// Deduplicate single-value security/CORS headers (last-wins, case-insensitive) across
	// site->headers[] followed by route->headers[] so location-level add_header overrides
	// server-level directives and structured site fields cleanly.
	int last_idx[7] = {-1, -1, -1, -1, -1, -1, -1};
	int8_t site_si[HW_SITE_MAX_HEADERS];
	int8_t route_si_buf[32];
	uint16_t site_nlen[HW_SITE_MAX_HEADERS];
	uint16_t route_nlen_buf[32];
	uint8_t route_has_std = 0;
	uint64_t route_bloom = 0;
	enum {
		RH_CSP = 1u << 0,
		RH_XFO = 1u << 1,
		RH_ACAM = 1u << 2,
		RH_ACAH = 1u << 3,
		RH_ACMA = 1u << 4,
	};
	for (int i = 0; i < scount; i++) {
		if (!site->headers[i].value[0]) {
			site_si[i] = -2;
			continue;
		}
		size_t nl = strlen(site->headers[i].name);
		site_nlen[i] = (uint16_t)nl;
		int si = singleton_sec_hdr_idx(site->headers[i].name);
		site_si[i] = (int8_t)si;
		if (si >= 0) last_idx[si] = i;
	}
	for (int j = 0; j < rcount; j++) {
		if (!route->headers[j].value[0]) {
			if (j < 32) route_si_buf[j] = -2;
			continue;
		}
		const char *rn = route->headers[j].name;
		size_t nl = strlen(rn);
		if (j < 32) route_nlen_buf[j] = (uint16_t)nl;
		int si = singleton_sec_hdr_idx(rn);
		if (j < 32) route_si_buf[j] = (int8_t)si;
		if (si >= 0) last_idx[si] = scount + j;
		route_bloom |= bloom_bit(rn, nl);
		unsigned char c0 = ascii_lower((unsigned char)rn[0]);
		if (c0 == 'c' && nl == 23 && ascii_ieq_n(rn, 23, "Content-Security-Policy")) {
			route_has_std |= RH_CSP;
		} else if (c0 == 'x' && nl == 15 && ascii_ieq_n(rn, 15, "X-Frame-Options")) {
			route_has_std |= RH_XFO;
		} else if (c0 == 'a') {
			if (nl == 28 && ascii_ieq_n(rn, 28, "Access-Control-Allow-Methods")) route_has_std |= RH_ACAM;
			else if (nl == 28 && ascii_ieq_n(rn, 28, "Access-Control-Allow-Headers")) route_has_std |= RH_ACAH;
			else if (nl == 22 && ascii_ieq_n(rn, 22, "Access-Control-Max-Age")) route_has_std |= RH_ACMA;
		}
	}

	if (last_idx[0] < 0) APPEND_HDR_LIT(buf, cap, &off, "Cross-Origin-Opener-Policy", site->coop);
	if (last_idx[1] < 0) APPEND_HDR_LIT(buf, cap, &off, "Cross-Origin-Embedder-Policy", site->coep);
	if (last_idx[2] < 0) APPEND_HDR_LIT(buf, cap, &off, "Cross-Origin-Resource-Policy", site->corp);
	if (last_idx[3] < 0) APPEND_HDR_LIT(buf, cap, &off, "Strict-Transport-Security", site->hsts);
	if (!(route_has_std & RH_CSP)) APPEND_HDR_LIT(buf, cap, &off, "Content-Security-Policy", site->csp);
	if (last_idx[4] < 0) APPEND_HDR_LIT(buf, cap, &off, "Referrer-Policy", site->referrer_policy);
	if (!(route_has_std & RH_XFO)) APPEND_HDR_LIT(buf, cap, &off, "X-Frame-Options", site->x_frame_options);
	if (last_idx[5] < 0) APPEND_HDR_LIT(buf, cap, &off, "X-Content-Type-Options", site->x_content_type_options);

	if (site->cors_origin[0]) {
		if (last_idx[6] < 0) {
			int need_vary = 0;
			const char *acao = hw_site_resolve_cors_origin(site, req_origin, &need_vary);
			if (acao) APPEND_HDR_LIT(buf, cap, &off, "Access-Control-Allow-Origin", acao);
			if (need_vary) APPEND_HDR_LIT(buf, cap, &off, "Vary", "Origin");
		}
		if (is_preflight) {
			if (!(route_has_std & RH_ACAM)) {
				APPEND_HDR_LIT(buf, cap, &off, "Access-Control-Allow-Methods", site->cors_methods);
			}
			if (!(route_has_std & RH_ACAH)) {
				APPEND_HDR_LIT(buf, cap, &off, "Access-Control-Allow-Headers", site->cors_headers);
			}
			if (!(route_has_std & RH_ACMA)) {
				APPEND_HDR_LIT(buf, cap, &off, "Access-Control-Max-Age", "86400");
			}
		}
	}

	for (int i = 0; i < scount; i++) {
		int si = site_si[i];
		if (si == -2) continue;
		if (si >= 0 && last_idx[si] != i) continue;
		const char *sn = site->headers[i].name;
		size_t nl = site_nlen[i];
		if (rcount > 0) {
			uint64_t b = bloom_bit(sn, nl);
			if ((route_bloom & b) == b) {
				int overridden = 0;
				for (int j = 0; j < rcount; j++) {
					if ((j < 32 && route_si_buf[j] == -2) || !route->headers[j].value[0]) continue;
					size_t rnl = (j < 32) ? route_nlen_buf[j] : strlen(route->headers[j].name);
					if (rnl == nl && ascii_ieq_n(route->headers[j].name, nl, sn)) {
						overridden = 1;
						break;
					}
				}
				if (overridden) continue;
			}
		}
		append_hdr_kv(buf, cap, &off, sn, nl, site->headers[i].value, strlen(site->headers[i].value));
	}
	for (int j = 0; j < rcount; j++) {
		int si = (j < 32) ? route_si_buf[j] : (route->headers[j].value[0] ? singleton_sec_hdr_idx(route->headers[j].name) : -2);
		if (si == -2) continue;
		if (si >= 0 && last_idx[si] != scount + j) continue;
		const char *rn = route->headers[j].name;
		size_t nl = (j < 32) ? route_nlen_buf[j] : strlen(rn);
		append_hdr_kv(buf, cap, &off, rn, nl, route->headers[j].value, strlen(route->headers[j].value));
	}
	return off;
}

size_t hw_site_format_headers(const hw_site *site, const char *req_origin, int is_preflight, char *buf, size_t cap) {
	return hw_site_format_headers_for_route(site, NULL, req_origin, is_preflight, buf, cap);
}

static int append_clean(char *out, size_t cap, size_t *off, const char *src, size_t len, int lower) {
	if (*off + len >= cap) return -1;
	char *dst = out + *off;
	if (lower) {
		for (size_t i = 0; i < len; i++) {
			unsigned char ch = (unsigned char)src[i];
			if (ch < 0x20 || ch == 0x7f) return -1;
			dst[i] = (char)ascii_lower(ch);
		}
	} else {
		for (size_t i = 0; i < len; i++) {
			unsigned char ch = (unsigned char)src[i];
			if (ch < 0x20 || ch == 0x7f) return -1;
			dst[i] = (char)ch;
		}
	}
	*off += len;
	out[*off] = '\0';
	return 0;
}

int hw_site_expand_redirect(const char *tmpl, const char *host, const char *request_uri, const char *scheme, char *out,
                            size_t out_cap) {
	if (!tmpl || !out || out_cap == 0) return -1;
	out[0] = '\0';

	const char *h = host ? host : "";
	size_t h_raw_len = strlen(h);
	for (size_t i = 0; i < h_raw_len; i++) {
		unsigned char ch = (unsigned char)h[i];
		if (ch <= 0x20 || ch == 0x7f || ch == '@' || ch == '/' || ch == '\\') return -1;
	}
	size_t h_bare_len = h_raw_len;
	if (h_raw_len > 0 && h[0] == '[') {
		const char *rb = strchr(h, ']');
		if (rb) h_bare_len = (size_t)(rb - h + 1);
	} else {
		const char *colon = strchr(h, ':');
		if (colon) h_bare_len = (size_t)(colon - h);
		while (h_bare_len > 0 && h[h_bare_len - 1] == '.') h_bare_len--;
	}

	const char *ruri = (request_uri && *request_uri) ? request_uri : "/";
	const char *q = strchr(ruri, '?');
	size_t ruri_len = strlen(ruri);
	size_t uri_len = q ? (size_t)(q - ruri) : ruri_len;
	const char *args = q ? (q + 1) : "";
	size_t args_len = q ? (ruri_len - uri_len - 1) : 0;
	const char *is_args = args_len > 0 ? "?" : "";
	size_t is_args_len = args_len > 0 ? 1 : 0;
	const char *sch = (scheme && *scheme) ? scheme : "https";
	size_t sch_len = strlen(sch);
	if (strcasecmp(sch, "http") != 0 && strcasecmp(sch, "https") != 0) return -1;

	size_t off = 0;
	for (const char *p = tmpl; *p;) {
		const char *run = p;
		while (*p && *p != '$' && *p != '\r' && *p != '\n') p++;
		if (p > run) {
			size_t rlen = (size_t)(p - run);
			if (off + rlen >= out_cap) return -1;
			memcpy(out + off, run, rlen);
			off += rlen;
		}
		if (!*p) break;
		if (*p == '\r' || *p == '\n') return -1;
		if (strncmp(p, "$http_host", 10) == 0 && !isalnum((unsigned char)p[10]) && p[10] != '_') {
			if (append_clean(out, out_cap, &off, h, h_raw_len, 1) != 0) return -1;
			p += 10;
		} else if (strncmp(p, "$host", 5) == 0 && !isalnum((unsigned char)p[5]) && p[5] != '_') {
			if (append_clean(out, out_cap, &off, h, h_bare_len, 1) != 0) return -1;
			p += 5;
		} else if (strncmp(p, "$request_uri", 12) == 0 && !isalnum((unsigned char)p[12]) && p[12] != '_') {
			if (append_clean(out, out_cap, &off, ruri, ruri_len, 0) != 0) return -1;
			p += 12;
		} else if (strncmp(p, "$uri", 4) == 0 && !isalnum((unsigned char)p[4]) && p[4] != '_') {
			if (append_clean(out, out_cap, &off, ruri, uri_len, 0) != 0) return -1;
			p += 4;
		} else if (strncmp(p, "$args", 5) == 0 && !isalnum((unsigned char)p[5]) && p[5] != '_') {
			if (append_clean(out, out_cap, &off, args, args_len, 0) != 0) return -1;
			p += 5;
		} else if (strncmp(p, "$is_args", 8) == 0 && !isalnum((unsigned char)p[8]) && p[8] != '_') {
			if (append_clean(out, out_cap, &off, is_args, is_args_len, 0) != 0) return -1;
			p += 8;
		} else if (strncmp(p, "$scheme", 7) == 0 && !isalnum((unsigned char)p[7]) && p[7] != '_') {
			if (append_clean(out, out_cap, &off, sch, sch_len, 1) != 0) return -1;
			p += 7;
		} else {
			if (off + 1 >= out_cap) return -1;
			out[off++] = *p++;
		}
	}
	if (off >= out_cap) return -1;
	out[off] = '\0';
	return 0;
}
