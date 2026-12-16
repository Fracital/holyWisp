/*
 * server/nextjs.c - Native Next.js `.next/` build-output loader, router, atomic hot-reloader,
 * and pluggable `hw_js_runtime_v1` ABI implementation (built-in C11 evaluator + dlopen hook).
 */
#include "nextjs.h"

#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"

#include "dev_hmr.h"
#include "site.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#define HW_HAVE_DLOPEN 1
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#ifndef NAME_MAX
#define NAME_MAX 255
#endif

#define HW_NEXTJS_MAX_ROUTES     512
#define HW_NEXTJS_MAX_RUNTIMES   16
#define HW_NEXTJS_MANIFEST_LIMIT (2 * 1024 * 1024)

// ==============================================================================================
// Part 1: hw_js_runtime_v1 helpers, registry, dlopen plugin loader, and built-in C11 evaluator
// ==============================================================================================

void hw_js_response_init(hw_js_response *resp) {
	if (!resp) return;
	memset(resp, 0, sizeof(*resp));
	resp->status = 200;
	resp->body = resp->inline_body;
	resp->body_cap = HW_JS_INLINE_BODY_CAP;
}

void hw_js_response_free(hw_js_response *resp) {
	if (!resp) return;
	if (resp->body && resp->body != resp->inline_body) {
		free(resp->body);
	}
	resp->body = NULL;
	resp->body_len = 0;
	resp->body_cap = 0;
}

int hw_js_response_set_body(hw_js_response *resp, const void *data, size_t len) {
	if (!resp) return -1;
	if (!data && len > 0) return -1;
	if (len <= HW_JS_INLINE_BODY_CAP && resp->body == resp->inline_body) {
		if (len > 0) memcpy(resp->inline_body, data, len);
		resp->body_len = len;
		return 0;
	}
	if (len <= resp->body_cap && resp->body) {
		if (len > 0) memcpy(resp->body, data, len);
		resp->body_len = len;
		return 0;
	}
	uint8_t *buf = malloc(len > 0 ? len : 1);
	if (!buf) return -1;
	if (len > 0) memcpy(buf, data, len);
	if (resp->body && resp->body != resp->inline_body) free(resp->body);
	resp->body = buf;
	resp->body_len = len;
	resp->body_cap = len > 0 ? len : 1;
	return 0;
}

int hw_js_response_add_header(hw_js_response *resp, const char *name, const char *value) {
	if (!resp || !name || !*name || !value) return -1;
	if (resp->extra_header_count >= HW_JS_MAX_HEADERS) return -1;
	for (const char *p = name; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c <= ' ' || c >= 0x7f || c == ':' || c == '\r' || c == '\n') return -1;
	}
	for (const char *p = value; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '\r' || c == '\n' || c < 0x20 || c == 0x7f) return -1;
	}
	hw_js_hdr *h = &resp->extra_headers[resp->extra_header_count++];
	snprintf(h->name, sizeof(h->name), "%s", name);
	snprintf(h->value, sizeof(h->value), "%s", value);
	return 0;
}

// ---- Built-in zero-Node C11 SSR/API evaluator ------------------------------------------------

typedef struct builtin_js_ctx {
	char site_root[PATH_MAX];
	_Atomic uint64_t invalidations;
	_Atomic uint64_t generation;
} builtin_js_ctx;

static size_t json_esc_str(const char *src, char *dst, size_t cap) {
	if (!dst || cap == 0) return 0;
	size_t o = 0;
	if (!src) {
		dst[0] = '\0';
		return 0;
	}
	for (const char *p = src; *p && o + 2 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '"' || c == '\\') {
			dst[o++] = '\\';
			dst[o++] = (char)c;
		} else if (c == '\n') {
			dst[o++] = '\\';
			dst[o++] = 'n';
		} else if (c == '\r') {
			dst[o++] = '\\';
			dst[o++] = 'r';
		} else if (c == '\t') {
			dst[o++] = '\\';
			dst[o++] = 't';
		} else if (c >= 0x20 && c < 0x7f) {
			dst[o++] = (char)c;
		}
	}
	dst[o] = '\0';
	return o;
}

static size_t html_esc_str(const char *src, char *dst, size_t cap) {
	if (!dst || cap == 0) return 0;
	size_t o = 0;
	if (!src) {
		dst[0] = '\0';
		return 0;
	}
	for (const char *p = src; *p && o + 6 < cap; p++) {
		const char *rep = NULL;
		switch (*p) {
		case '&':
			rep = "&amp;";
			break;
		case '<':
			rep = "&lt;";
			break;
		case '>':
			rep = "&gt;";
			break;
		case '"':
			rep = "&quot;";
			break;
		default:
			break;
		}
		if (rep) {
			size_t rl = strlen(rep);
			memcpy(dst + o, rep, rl);
			o += rl;
		} else {
			dst[o++] = *p;
		}
	}
	dst[o] = '\0';
	return o;
}

static char *read_file_alloc(const char *path, size_t max_bytes, size_t *len_out) {
	if (len_out) *len_out = 0;
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	long sz = ftell(f);
	if (sz < 0 || (size_t)sz > max_bytes) {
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
	size_t rd = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
	fclose(f);
	buf[rd] = '\0';
	if (len_out) *len_out = rd;
	return buf;
}

// Substitute `{{key}}` template placeholders in `tmpl` using `req->params`.
static int render_template_with_params(const char *tmpl, size_t tmpl_len, const hw_js_request *req,
                                       hw_js_response *resp) {
	size_t cap = tmpl_len + 1024;
	char *out = malloc(cap);
	if (!out) return -1;
	size_t o = 0;
	for (size_t i = 0; i < tmpl_len;) {
		if (i + 4 < tmpl_len && tmpl[i] == '{' && tmpl[i + 1] == '{') {
			size_t j = i + 2;
			while (j + 1 < tmpl_len && !(tmpl[j] == '}' && tmpl[j + 1] == '}')) j++;
			if (j + 1 < tmpl_len) {
				size_t klen = j - (i + 2);
				const char *val = NULL;
				if (klen == 7 && memcmp(tmpl + i + 2, "buildId", 7) == 0) {
					val = req->build_id ? req->build_id : "";
				} else if (klen == 4 && memcmp(tmpl + i + 2, "path", 4) == 0) {
					val = req->path ? req->path : "/";
				} else {
					for (size_t p = 0; p < req->param_count; p++) {
						if (strlen(req->params[p].key) == klen && memcmp(req->params[p].key, tmpl + i + 2, klen) == 0) {
							val = req->params[p].value;
							break;
						}
					}
				}
				if (val) {
					char esc[512];
					size_t elen = html_esc_str(val, esc, sizeof(esc));
					if (o + elen + 1 > cap) {
						cap = (o + elen + 1) * 2;
						char *nb = realloc(out, cap);
						if (!nb) {
							free(out);
							return -1;
						}
						out = nb;
					}
					memcpy(out + o, esc, elen);
					o += elen;
					i = j + 2;
					continue;
				}
			}
		}
		if (o + 2 > cap) {
			cap *= 2;
			char *nb = realloc(out, cap);
			if (!nb) {
				free(out);
				return -1;
			}
			out = nb;
		}
		out[o++] = tmpl[i++];
	}
	int rc = hw_js_response_set_body(resp, out, o);
	free(out);
	return rc;
}

static void *builtin_create(const char *site_root, const char *config_json, char *err, size_t err_cap) {
	(void)config_json;
	builtin_js_ctx *ctx = calloc(1, sizeof(*ctx));
	if (!ctx) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	if (site_root) snprintf(ctx->site_root, sizeof(ctx->site_root), "%s", site_root);
	return ctx;
}

static void builtin_destroy(void *vctx) {
	free(vctx);
}

static int builtin_invalidate(void *vctx, const char *module_path, uint64_t generation) {
	(void)module_path;
	builtin_js_ctx *ctx = vctx;
	if (!ctx) return -1;
	atomic_fetch_add(&ctx->invalidations, 1);
	atomic_store(&ctx->generation, generation);
	return 0;
}

static void format_params_json(const hw_js_request *req, char *buf, size_t cap) {
	size_t off = 0;
	if (cap < 3) return;
	buf[off++] = '{';
	for (size_t i = 0; i < req->param_count; i++) {
		char ek[128], ev[512];
		json_esc_str(req->params[i].key, ek, sizeof(ek));
		json_esc_str(req->params[i].value, ev, sizeof(ev));
		int n = snprintf(buf + off, cap - off, "%s\"%s\":\"%s\"", i > 0 ? "," : "", ek, ev);
		if (n <= 0 || (size_t)n >= cap - off) break;
		off += (size_t)n;
	}
	if (off + 2 <= cap) {
		buf[off++] = '}';
		buf[off] = '\0';
	} else {
		buf[cap - 2] = '}';
		buf[cap - 1] = '\0';
	}
}

static int builtin_render_ssr(void *vctx, const hw_js_request *req, hw_js_response *resp, char *err, size_t err_cap) {
	(void)vctx;
	(void)err;
	(void)err_cap;
	if (!req || !resp) return -1;

	// If a matching .html (or .rsc) template file exists on disk at module_path, render it directly.
	if (req->module_path && req->module_path[0]) {
		size_t mlen = strlen(req->module_path);
		int is_html = (mlen > 5 && strcmp(req->module_path + mlen - 5, ".html") == 0);
		int is_rsc = (mlen > 4 && strcmp(req->module_path + mlen - 4, ".rsc") == 0);
		if (is_html || is_rsc) {
			size_t flen = 0;
			char *data = read_file_alloc(req->module_path, HW_NEXTJS_MANIFEST_LIMIT, &flen);
			if (data) {
				resp->status = 200;
				snprintf(resp->content_type, sizeof(resp->content_type), "%s",
				         is_rsc ? "text/x-component; charset=utf-8" : "text/html; charset=utf-8");
				snprintf(resp->cache_control, sizeof(resp->cache_control), "public, max-age=0, must-revalidate");
				int rc = render_template_with_params(data, flen, req, resp);
				free(data);
				if (rc != 0) return -1;
				hw_js_response_add_header(resp, "X-HolyWisp-Runtime", "builtin-c11");
				if (req->build_id && req->build_id[0]) {
					hw_js_response_add_header(resp, "X-Next-Build-Id", req->build_id);
				}
				return 1;
			}
		}
	}

	char params_json[1024];
	format_params_json(req, params_json, sizeof(params_json));

	char epath[512], eroute[512], ebid[128];
	if (req->is_rsc) {
		json_esc_str(req->path ? req->path : "/", epath, sizeof(epath));
		json_esc_str(req->route_pattern ? req->route_pattern : "/", eroute, sizeof(eroute));
		json_esc_str(req->build_id ? req->build_id : "", ebid, sizeof(ebid));
		char rsc[2048];
		int n = snprintf(rsc, sizeof(rsc), "0:{\"buildId\":\"%s\",\"route\":\"%s\",\"path\":\"%s\",\"params\":%s}\n",
		                 ebid, eroute, epath, params_json);
		if (n <= 0 || (size_t)n >= sizeof(rsc)) return -1;
		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "text/x-component; charset=utf-8");
		snprintf(resp->cache_control, sizeof(resp->cache_control), "no-store");
		if (hw_js_response_set_body(resp, rsc, (size_t)n) != 0) return -1;
	} else {
		html_esc_str(req->path ? req->path : "/", epath, sizeof(epath));
		html_esc_str(req->route_pattern ? req->route_pattern : "/", eroute, sizeof(eroute));
		html_esc_str(req->build_id ? req->build_id : "", ebid, sizeof(ebid));
		char html[4096];
		int n = snprintf(html, sizeof(html),
		                 "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>%s</title></head>"
		                 "<body><div id=\"__next\" data-route=\"%s\" data-build=\"%s\">%s</div>"
		                 "<script id=\"__NEXT_DATA__\" type=\"application/json\">"
		                 "{\"page\":\"%s\",\"buildId\":\"%s\",\"query\":%s}</script></body></html>",
		                 epath, eroute, ebid, epath, eroute, ebid, params_json);
		if (n <= 0 || (size_t)n >= sizeof(html)) return -1;
		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "text/html; charset=utf-8");
		snprintf(resp->cache_control, sizeof(resp->cache_control), "no-store");
		if (hw_js_response_set_body(resp, html, (size_t)n) != 0) return -1;
	}
	hw_js_response_add_header(resp, "X-HolyWisp-Runtime", "builtin-c11");
	if (req->build_id && req->build_id[0]) {
		hw_js_response_add_header(resp, "X-Next-Build-Id", req->build_id);
	}
	return 1;
}

static int builtin_exec_api(void *vctx, const hw_js_request *req, hw_js_response *resp, char *err, size_t err_cap) {
	(void)vctx;
	(void)err;
	(void)err_cap;
	if (!req || !resp) return -1;

	// Support optional declarative response directive in route.js: `// @holywisp-json: {...}`
	if (req->module_path && req->module_path[0]) {
		size_t flen = 0;
		char *src = read_file_alloc(req->module_path, 256 * 1024, &flen);
		if (src) {
			const char *tag = "// @holywisp-json:";
			const char *hit = strstr(src, tag);
			if (hit) {
				hit += strlen(tag);
				while (*hit == ' ' || *hit == '\t') hit++;
				const char *eol = strpbrk(hit, "\r\n");
				size_t jlen = eol ? (size_t)(eol - hit) : strlen(hit);
				resp->status = 200;
				snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
				snprintf(resp->cache_control, sizeof(resp->cache_control), "no-store");
				int rc = hw_js_response_set_body(resp, hit, jlen);
				free(src);
				if (rc != 0) return -1;
				hw_js_response_add_header(resp, "X-HolyWisp-Runtime", "builtin-c11");
				return 1;
			}
			free(src);
		}
	}

	char params_json[1024];
	format_params_json(req, params_json, sizeof(params_json));
	char emethod[32], epath[512], eroute[512], ebid[128];
	json_esc_str(req->method ? req->method : "GET", emethod, sizeof(emethod));
	json_esc_str(req->path ? req->path : "/", epath, sizeof(epath));
	json_esc_str(req->route_pattern ? req->route_pattern : "/", eroute, sizeof(eroute));
	json_esc_str(req->build_id ? req->build_id : "", ebid, sizeof(ebid));

	char body[2048];
	int n = snprintf(body, sizeof(body),
	                 "{\"ok\":true,\"runtime\":\"builtin-c11\",\"method\":\"%s\",\"path\":\"%s\","
	                 "\"route\":\"%s\",\"buildId\":\"%s\",\"params\":%s}",
	                 emethod, epath, eroute, ebid, params_json);
	if (n <= 0 || (size_t)n >= sizeof(body)) return -1;

	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
	snprintf(resp->cache_control, sizeof(resp->cache_control), "no-store");
	if (hw_js_response_set_body(resp, body, (size_t)n) != 0) return -1;
	hw_js_response_add_header(resp, "X-HolyWisp-Runtime", "builtin-c11");
	if (req->build_id && req->build_id[0]) {
		hw_js_response_add_header(resp, "X-Next-Build-Id", req->build_id);
	}
	return 1;
}

static const hw_js_runtime_v1 BUILTIN_JS_RUNTIME = {
    .abi_version = HW_JS_RUNTIME_ABI_VERSION,
    .name = "builtin-c11",
    .create = builtin_create,
    .destroy = builtin_destroy,
    .render_ssr = builtin_render_ssr,
    .exec_api = builtin_exec_api,
    .invalidate_module = builtin_invalidate,
};

const hw_js_runtime_v1 *hw_js_runtime_builtin(void) {
	return &BUILTIN_JS_RUNTIME;
}

// ---- Runtime Registry & dlopen Plugin Loader -------------------------------------------------

static pthread_mutex_t g_rt_mu = PTHREAD_MUTEX_INITIALIZER;
static const hw_js_runtime_v1 *g_runtimes[HW_NEXTJS_MAX_RUNTIMES];
static int g_runtime_count = 0;

static int validate_runtime_vtable(const hw_js_runtime_v1 *rt) {
	if (!rt) return 0;
	if (rt->abi_version != HW_JS_RUNTIME_ABI_VERSION) return 0;
	if (!rt->name || !rt->name[0]) return 0;
	if (!rt->create || !rt->destroy || !rt->render_ssr || !rt->exec_api) return 0;
	return 1;
}

int hw_js_runtime_register(const hw_js_runtime_v1 *rt) {
	if (!validate_runtime_vtable(rt)) return -1;
	pthread_mutex_lock(&g_rt_mu);
	for (int i = 0; i < g_runtime_count; i++) {
		if (strcmp(g_runtimes[i]->name, rt->name) == 0) {
			pthread_mutex_unlock(&g_rt_mu);
			return -1;
		}
	}
	if (g_runtime_count >= HW_NEXTJS_MAX_RUNTIMES) {
		pthread_mutex_unlock(&g_rt_mu);
		return -1;
	}
	g_runtimes[g_runtime_count++] = rt;
	pthread_mutex_unlock(&g_rt_mu);
	return 0;
}

void hw_js_runtime_unregister(const char *name) {
	if (!name || !*name) return;
	pthread_mutex_lock(&g_rt_mu);
	for (int i = 0; i < g_runtime_count; i++) {
		if (strcmp(g_runtimes[i]->name, name) == 0) {
			for (int j = i + 1; j < g_runtime_count; j++) {
				g_runtimes[j - 1] = g_runtimes[j];
			}
			g_runtime_count--;
			break;
		}
	}
	pthread_mutex_unlock(&g_rt_mu);
}

const hw_js_runtime_v1 *hw_js_runtime_find(const char *name) {
	if (!name || !*name || strcmp(name, "builtin") == 0 || strcmp(name, "builtin-c11") == 0) {
		return &BUILTIN_JS_RUNTIME;
	}
	pthread_mutex_lock(&g_rt_mu);
	const hw_js_runtime_v1 *found = NULL;
	for (int i = 0; i < g_runtime_count; i++) {
		if (strcmp(g_runtimes[i]->name, name) == 0) {
			found = g_runtimes[i];
			break;
		}
	}
	pthread_mutex_unlock(&g_rt_mu);
	return found;
}

struct hw_js_plugin {
	void *dl_handle;
	const hw_js_runtime_v1 *vtable;
};

hw_js_plugin *hw_js_plugin_load(const char *so_path, char *err, size_t err_cap) {
#ifdef HW_HAVE_DLOPEN
	if (!so_path || !*so_path) {
		if (err && err_cap) snprintf(err, err_cap, "empty js runtime plugin path");
		return NULL;
	}
	void *handle = dlopen(so_path, RTLD_NOW | RTLD_LOCAL);
	if (!handle) {
		if (err && err_cap) snprintf(err, err_cap, "dlopen(%s): %s", so_path, dlerror());
		return NULL;
	}
	void *sym = dlsym(handle, HW_JS_RUNTIME_ENTRY_SYMBOL);
	if (!sym) {
		if (err && err_cap) snprintf(err, err_cap, "missing symbol %s in %s", HW_JS_RUNTIME_ENTRY_SYMBOL, so_path);
		dlclose(handle);
		return NULL;
	}
	hw_js_runtime_entry_fn entry = NULL;
	memcpy(&entry, &sym, sizeof(entry));
	const hw_js_runtime_v1 *vt = entry();
	if (!validate_runtime_vtable(vt)) {
		if (err && err_cap) snprintf(err, err_cap, "invalid hw_js_runtime_v1 ABI in %s", so_path);
		dlclose(handle);
		return NULL;
	}
	hw_js_plugin *p = calloc(1, sizeof(*p));
	if (!p) {
		dlclose(handle);
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	p->dl_handle = handle;
	p->vtable = vt;
	return p;
#else
	(void)so_path;
	if (err && err_cap) snprintf(err, err_cap, "dynamic js runtime plugins not supported on this platform");
	return NULL;
#endif
}

const hw_js_runtime_v1 *hw_js_plugin_vtable(const hw_js_plugin *p) {
	return p ? p->vtable : NULL;
}

void hw_js_plugin_unload(hw_js_plugin *p) {
	if (!p) return;
#ifdef HW_HAVE_DLOPEN
	if (p->dl_handle) dlclose(p->dl_handle);
#endif
	free(p);
}

// ==============================================================================================
// Part 2: Next.js `.next/` detection, dynamic route matching, and manifest loading
// ==============================================================================================

static int nj_dir_exists(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int nj_file_exists(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int hw_nextjs_detect_dir(const char *root, char *next_dir_out, size_t out_cap) {
	if (!root || !*root) return 0;
	char probe[PATH_MAX];

	// Standard layout: <root>/.next
	int n = snprintf(probe, sizeof(probe), "%s/.next", root);
	if (n > 0 && (size_t)n < sizeof(probe) && nj_dir_exists(probe)) {
		char sub[PATH_MAX];
		int has_marker = 0;
		if (snprintf(sub, sizeof(sub), "%s/BUILD_ID", probe) > 0 && nj_file_exists(sub)) has_marker = 1;
		if (!has_marker && snprintf(sub, sizeof(sub), "%s/routes-manifest.json", probe) > 0 && nj_file_exists(sub)) {
			has_marker = 1;
		}
		if (!has_marker && snprintf(sub, sizeof(sub), "%s/static", probe) > 0 && nj_dir_exists(sub)) has_marker = 1;
		if (!has_marker && snprintf(sub, sizeof(sub), "%s/server", probe) > 0 && nj_dir_exists(sub)) has_marker = 1;
		if (has_marker) {
			if (next_dir_out && out_cap > 0) snprintf(next_dir_out, out_cap, "%s", probe);
			return 1;
		}
	}

	// Direct `.next` mount layout: <root>/BUILD_ID + (routes-manifest.json | static | server)
	n = snprintf(probe, sizeof(probe), "%s/BUILD_ID", root);
	if (n > 0 && (size_t)n < sizeof(probe) && nj_file_exists(probe)) {
		char sub[PATH_MAX];
		if ((snprintf(sub, sizeof(sub), "%s/routes-manifest.json", root) > 0 && nj_file_exists(sub)) ||
		    (snprintf(sub, sizeof(sub), "%s/static", root) > 0 && nj_dir_exists(sub)) ||
		    (snprintf(sub, sizeof(sub), "%s/server", root) > 0 && nj_dir_exists(sub))) {
			if (next_dir_out && out_cap > 0) snprintf(next_dir_out, out_cap, "%s", root);
			return 1;
		}
	}
	return 0;
}

// Split a leading-'/' path into segment slices (no heap allocation).
typedef struct seg_slice {
	const char *ptr;
	size_t len;
} seg_slice;

static size_t split_segments(const char *path, seg_slice *segs, size_t max_segs) {
	size_t count = 0;
	const char *p = path;
	while (*p == '/') p++;
	while (*p && count < max_segs) {
		const char *slash = strchr(p, '/');
		size_t len = slash ? (size_t)(slash - p) : strlen(p);
		if (len > 0) {
			segs[count].ptr = p;
			segs[count].len = len;
			count++;
		}
		if (!slash) break;
		p = slash + 1;
		while (*p == '/') p++;
	}
	return count;
}

int hw_nextjs_match_pattern(const char *pattern, const char *path, hw_nextjs_match *out) {
	if (!pattern || !path || pattern[0] != '/' || path[0] != '/') return 0;

	seg_slice psegs[32], usegs[32];
	size_t pn = split_segments(pattern, psegs, 32);
	size_t un = split_segments(path, usegs, 32);

	hw_nextjs_match local;
	memset(&local, 0, sizeof(local));
	local.priority = 3; // start as exact; downgraded by dynamic segments

	size_t pi = 0, ui = 0;
	while (pi < pn) {
		const char *ps = psegs[pi].ptr;
		size_t pl = psegs[pi].len;

		// Optional catch-all: [[...slug]]
		if (pl > 7 && memcmp(ps, "[[...", 5) == 0 && ps[pl - 2] == ']' && ps[pl - 1] == ']') {
			if (pi + 1 != pn) return 0; // must be final segment
			if (local.priority > 0) local.priority = 0;
			if (local.param_count < HW_JS_MAX_PARAMS) {
				hw_nextjs_param *pm = &local.params[local.param_count++];
				size_t klen = pl - 7;
				if (klen >= sizeof(pm->key)) klen = sizeof(pm->key) - 1;
				memcpy(pm->key, ps + 5, klen);
				pm->key[klen] = '\0';
				size_t voff = 0;
				for (size_t k = ui; k < un; k++) {
					if (k > ui && voff + 1 < sizeof(pm->value)) pm->value[voff++] = '/';
					size_t copy = usegs[k].len;
					if (voff + copy >= sizeof(pm->value)) copy = sizeof(pm->value) - 1 - voff;
					memcpy(pm->value + voff, usegs[k].ptr, copy);
					voff += copy;
				}
				pm->value[voff] = '\0';
			}
			ui = un;
			pi++;
			break;
		}

		// Required catch-all: [...slug]
		if (pl > 5 && memcmp(ps, "[...", 4) == 0 && ps[pl - 1] == ']') {
			if (pi + 1 != pn) return 0; // must be final segment
			if (ui >= un) return 0;     // requires at least 1 segment
			if (local.priority > 1) local.priority = 1;
			if (local.param_count < HW_JS_MAX_PARAMS) {
				hw_nextjs_param *pm = &local.params[local.param_count++];
				size_t klen = pl - 5;
				if (klen >= sizeof(pm->key)) klen = sizeof(pm->key) - 1;
				memcpy(pm->key, ps + 4, klen);
				pm->key[klen] = '\0';
				size_t voff = 0;
				for (size_t k = ui; k < un; k++) {
					if (k > ui && voff + 1 < sizeof(pm->value)) pm->value[voff++] = '/';
					size_t copy = usegs[k].len;
					if (voff + copy >= sizeof(pm->value)) copy = sizeof(pm->value) - 1 - voff;
					memcpy(pm->value + voff, usegs[k].ptr, copy);
					voff += copy;
				}
				pm->value[voff] = '\0';
			}
			ui = un;
			pi++;
			break;
		}

		// Single dynamic segment: [id]
		if (pl > 2 && ps[0] == '[' && ps[pl - 1] == ']') {
			if (ui >= un) return 0;
			if (local.priority > 2) local.priority = 2;
			if (local.param_count < HW_JS_MAX_PARAMS) {
				hw_nextjs_param *pm = &local.params[local.param_count++];
				size_t klen = pl - 2;
				if (klen >= sizeof(pm->key)) klen = sizeof(pm->key) - 1;
				memcpy(pm->key, ps + 1, klen);
				pm->key[klen] = '\0';
				size_t vlen = usegs[ui].len;
				if (vlen >= sizeof(pm->value)) vlen = sizeof(pm->value) - 1;
				memcpy(pm->value, usegs[ui].ptr, vlen);
				pm->value[vlen] = '\0';
			}
			pi++;
			ui++;
			continue;
		}

		// Literal segment
		if (ui >= un || usegs[ui].len != pl || memcmp(usegs[ui].ptr, ps, pl) != 0) return 0;
		pi++;
		ui++;
	}

	if (ui != un) return 0;
	if (out) *out = local;
	return 1;
}

// ---- Snapshot & route table structures -------------------------------------------------------

typedef struct nextjs_route {
	char pattern[256];    // e.g. "/blog/[slug]" or "/api/hello"
	char module_rel[256]; // relative path under .next/server/ (e.g. "app/blog/[slug]/page.js")
	int is_api;           // 1 for API routes (/api/* or App Router .../route)
	int is_app_router;    // 1 for App Router, 0 for Pages Router
	int is_prerendered;   // 1 if listed in prerender-manifest.json
} nextjs_route;

typedef struct hw_nextjs_snapshot {
	_Atomic int refs;
	uint64_t generation;
	char site_root[PATH_MAX];
	char next_dir[PATH_MAX];
	char static_dir[PATH_MAX];
	char public_dir[PATH_MAX];
	char build_id[64];
	char base_path[128];
	nextjs_route routes[HW_NEXTJS_MAX_ROUTES];
	int route_count;
} hw_nextjs_snapshot;

struct hw_nextjs_app {
	char site_root[PATH_MAX];
	char site_name[64];

	const hw_js_runtime_v1 *rt;
	void *rt_ctx;
	hw_js_plugin *plugin; // non-NULL if loaded via dlopen

	pthread_mutex_t reload_mu; // serializes reloads
	pthread_mutex_t snap_mu;   // brief lock for snapshot refcount acquire/swap
	hw_nextjs_snapshot *current;
	_Atomic uint64_t generation;

	struct hw_dev_hmr *hmr;
};

static void snapshot_unref(hw_nextjs_snapshot *snap) {
	if (!snap) return;
	if (atomic_fetch_sub(&snap->refs, 1) == 1) {
		free(snap);
	}
}

static hw_nextjs_snapshot *snapshot_acquire(hw_nextjs_app *app) {
	pthread_mutex_lock(&app->snap_mu);
	hw_nextjs_snapshot *s = app->current;
	if (s) atomic_fetch_add(&s->refs, 1);
	pthread_mutex_unlock(&app->snap_mu);
	return s;
}

static void add_route(hw_nextjs_snapshot *snap, const char *pattern, const char *module_rel, int is_api,
                      int is_app_router, int is_prerendered) {
	if (!pattern || pattern[0] != '/') return;
	// Update existing route if already registered.
	for (int i = 0; i < snap->route_count; i++) {
		if (strcmp(snap->routes[i].pattern, pattern) == 0) {
			if (module_rel && module_rel[0] && !snap->routes[i].module_rel[0]) {
				snprintf(snap->routes[i].module_rel, sizeof(snap->routes[i].module_rel), "%s", module_rel);
			}
			if (is_api) snap->routes[i].is_api = 1;
			if (is_app_router) snap->routes[i].is_app_router = 1;
			if (is_prerendered) snap->routes[i].is_prerendered = 1;
			return;
		}
	}
	if (snap->route_count >= HW_NEXTJS_MAX_ROUTES) return;
	nextjs_route *r = &snap->routes[snap->route_count++];
	memset(r, 0, sizeof(*r));
	snprintf(r->pattern, sizeof(r->pattern), "%s", pattern);
	if (module_rel && module_rel[0]) {
		snprintf(r->module_rel, sizeof(r->module_rel), "%s", module_rel);
	}
	r->is_api = is_api;
	r->is_app_router = is_app_router;
	r->is_prerendered = is_prerendered;
}

// ---- Minimal JSON helpers for Next.js manifests ----------------------------------------------

static const char *skip_ws(const char *p) {
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	return p;
}

// Parse a JSON string starting at opening '"', writing unescaped bytes into `out`.
// Returns pointer just after closing '"', or NULL on failure.
static const char *parse_json_str(const char *p, char *out, size_t cap) {
	if (!p || *p != '"') return NULL;
	p++;
	size_t o = 0;
	while (*p && *p != '"') {
		char ch = *p++;
		if (ch == '\\' && *p) {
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
		if (out && o + 1 < cap) out[o++] = ch;
	}
	if (*p != '"') return NULL;
	if (out && cap > 0) out[o] = '\0';
	return p + 1;
}

// Skip over an arbitrary JSON value (string, object, array, number, bool, null).
static const char *skip_json_value(const char *p) {
	p = skip_ws(p);
	if (!*p) return p;
	if (*p == '"') {
		const char *end = parse_json_str(p, NULL, 0);
		return end ? end : p + strlen(p);
	}
	if (*p == '{' || *p == '[') {
		char open = *p;
		char close = (open == '{') ? '}' : ']';
		int depth = 1;
		p++;
		while (*p && depth > 0) {
			if (*p == '"') {
				const char *end = parse_json_str(p, NULL, 0);
				if (!end) return p + strlen(p);
				p = end;
				continue;
			}
			if (*p == open)
				depth++;
			else if (*p == close)
				depth--;
			p++;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
	return p;
}

// Find `"key":` inside a JSON object starting at `{`, returning pointer to value or NULL.
static const char *find_json_obj_field(const char *obj, const char *want_key) {
	const char *p = skip_ws(obj);
	if (*p != '{') return NULL;
	p++;
	while (*p) {
		p = skip_ws(p);
		if (*p == '}' || !*p) return NULL;
		if (*p == ',') {
			p++;
			continue;
		}
		char key[256];
		p = parse_json_str(p, key, sizeof(key));
		if (!p) return NULL;
		p = skip_ws(p);
		if (*p != ':') return NULL;
		p = skip_ws(p + 1);
		if (strcmp(key, want_key) == 0) return p;
		p = skip_json_value(p);
	}
	return NULL;
}

static void parse_routes_array(hw_nextjs_snapshot *snap, const char *arr) {
	const char *p = skip_ws(arr);
	if (*p != '[') return;
	p++;
	while (*p) {
		p = skip_ws(p);
		if (*p == ']' || !*p) break;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '{') {
			const char *page_val = find_json_obj_field(p, "page");
			if (page_val && *page_val == '"') {
				char page[256];
				if (parse_json_str(page_val, page, sizeof(page))) {
					int is_api = (strncmp(page, "/api/", 5) == 0 || strcmp(page, "/api") == 0);
					add_route(snap, page, NULL, is_api, 0, 0);
				}
			}
		}
		p = skip_json_value(p);
	}
}

static void parse_routes_manifest(hw_nextjs_snapshot *snap) {
	char path[PATH_MAX];
	int n = snprintf(path, sizeof(path), "%s/routes-manifest.json", snap->next_dir);
	if (n <= 0 || (size_t)n >= sizeof(path)) return;
	char *json = read_file_alloc(path, HW_NEXTJS_MANIFEST_LIMIT, NULL);
	if (!json) return;

	const char *bp = find_json_obj_field(json, "basePath");
	if (bp && *bp == '"') {
		parse_json_str(bp, snap->base_path, sizeof(snap->base_path));
	}
	const char *sr = find_json_obj_field(json, "staticRoutes");
	if (sr) parse_routes_array(snap, sr);
	const char *dr = find_json_obj_field(json, "dynamicRoutes");
	if (dr) parse_routes_array(snap, dr);
	free(json);
}

static void parse_prerender_object(hw_nextjs_snapshot *snap, const char *obj, int is_static) {
	const char *p = skip_ws(obj);
	if (*p != '{') return;
	p++;
	while (*p) {
		p = skip_ws(p);
		if (*p == '}' || !*p) break;
		if (*p == ',') {
			p++;
			continue;
		}
		char route_key[256];
		p = parse_json_str(p, route_key, sizeof(route_key));
		if (!p) break;
		p = skip_ws(p);
		if (*p != ':') break;
		p = skip_ws(p + 1);
		if (route_key[0] == '/') {
			int is_api = (strncmp(route_key, "/api/", 5) == 0 || strcmp(route_key, "/api") == 0);
			add_route(snap, route_key, NULL, is_api, 0, is_static);
		}
		p = skip_json_value(p);
	}
}

static void parse_prerender_manifest(hw_nextjs_snapshot *snap) {
	char path[PATH_MAX];
	int n = snprintf(path, sizeof(path), "%s/prerender-manifest.json", snap->next_dir);
	if (n <= 0 || (size_t)n >= sizeof(path)) return;
	char *json = read_file_alloc(path, HW_NEXTJS_MANIFEST_LIMIT, NULL);
	if (!json) return;

	const char *routes = find_json_obj_field(json, "routes");
	if (routes) parse_prerender_object(snap, routes, 1);
	const char *droutes = find_json_obj_field(json, "dynamicRoutes");
	if (droutes) parse_prerender_object(snap, droutes, 0);
	free(json);
}

static void parse_app_path_routes_manifest(hw_nextjs_snapshot *snap) {
	char path[PATH_MAX];
	int n = snprintf(path, sizeof(path), "%s/app-path-routes-manifest.json", snap->next_dir);
	if (n <= 0 || (size_t)n >= sizeof(path)) return;
	char *json = read_file_alloc(path, HW_NEXTJS_MANIFEST_LIMIT, NULL);
	if (!json) return;

	const char *p = skip_ws(json);
	if (*p == '{') {
		p++;
		while (*p) {
			p = skip_ws(p);
			if (*p == '}' || !*p) break;
			if (*p == ',') {
				p++;
				continue;
			}
			char app_key[256];
			char route_val[256];
			p = parse_json_str(p, app_key, sizeof(app_key));
			if (!p) break;
			p = skip_ws(p);
			if (*p != ':') break;
			p = skip_ws(p + 1);
			if (*p == '"') {
				p = parse_json_str(p, route_val, sizeof(route_val));
				if (!p) break;
				size_t klen = strlen(app_key);
				int is_route_handler = (klen >= 6 && strcmp(app_key + klen - 6, "/route") == 0);
				int is_api = is_route_handler || strncmp(route_val, "/api/", 5) == 0 || strcmp(route_val, "/api") == 0;
				char mod_rel[256];
				snprintf(mod_rel, sizeof(mod_rel), "app%s.js", app_key);
				add_route(snap, route_val, mod_rel, is_api, 1, 0);
			} else {
				p = skip_json_value(p);
			}
		}
	}
	free(json);
}

static hw_nextjs_snapshot *load_snapshot(const char *site_root, uint64_t generation, char *err, size_t err_cap) {
	char next_dir[PATH_MAX];
	if (!hw_nextjs_detect_dir(site_root, next_dir, sizeof(next_dir))) {
		if (err && err_cap) snprintf(err, err_cap, "no Next.js .next build found under '%s'", site_root);
		return NULL;
	}

	hw_nextjs_snapshot *snap = calloc(1, sizeof(*snap));
	if (!snap) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	atomic_init(&snap->refs, 1);
	snap->generation = generation;
	snprintf(snap->site_root, sizeof(snap->site_root), "%s", site_root);
	snprintf(snap->next_dir, sizeof(snap->next_dir), "%s", next_dir);
	snprintf(snap->static_dir, sizeof(snap->static_dir), "%s/static", next_dir);
	snprintf(snap->public_dir, sizeof(snap->public_dir), "%s/public", site_root);

	// Read .next/BUILD_ID (optional if only manifests exist, default "dev").
	char bid_path[PATH_MAX];
	int bn = snprintf(bid_path, sizeof(bid_path), "%s/BUILD_ID", next_dir);
	if (bn > 0 && (size_t)bn < sizeof(bid_path)) {
		char *bid = read_file_alloc(bid_path, 256, NULL);
		if (bid) {
			char *s = bid;
			while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
			size_t len = strlen(s);
			while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
				s[--len] = '\0';
			}
			snprintf(snap->build_id, sizeof(snap->build_id), "%s", s);
			free(bid);
		}
	}
	if (!snap->build_id[0]) snprintf(snap->build_id, sizeof(snap->build_id), "development");

	parse_app_path_routes_manifest(snap);
	parse_routes_manifest(snap);
	parse_prerender_manifest(snap);

	return snap;
}

// ==============================================================================================
// Part 3: Containment-safe file opening and HTTP request dispatch
// ==============================================================================================

static int hex_nibble_nj(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

// Decode percent-encoded URL path (stopping at '?') and reject traversal, NUL, or backslashes.
static int decode_clean_next_path(const char *target, char *out, size_t cap) {
	if (!target || target[0] != '/') return -1;
	size_t o = 0;
	for (const char *p = target; *p && *p != '?'; p++) {
		char ch = *p;
		if (ch == '%') {
			int hi = p[1] ? hex_nibble_nj(p[1]) : -1;
			int lo = hi >= 0 && p[2] ? hex_nibble_nj(p[2]) : -1;
			if (hi < 0 || lo < 0) return -1;
			ch = (char)((hi << 4) | lo);
			p += 2;
		}
		if (ch == '\0' || ch == '\\' || (unsigned char)ch < 0x20 || (unsigned char)ch == 0x7f) return -1;
		if (ch == '/' && o > 0 && out[o - 1] == '/') continue;
		if (o + 1 >= cap) return -1;
		out[o++] = ch;
	}
	out[o] = '\0';
	const char *seg = out;
	while (*seg) {
		if (*seg == '/') seg++;
		const char *next = strchr(seg, '/');
		size_t slen = next ? (size_t)(next - seg) : strlen(seg);
		if ((slen == 1 && seg[0] == '.') || (slen == 2 && seg[0] == '.' && seg[1] == '.')) return -1;
		if (!next) break;
		seg = next + 1;
	}
	return 0;
}

static int open_contained_next_file(const char *root, const char *rel_path, struct stat *st_out) {
	const char *p = rel_path;
	while (*p == '/') p++;
	if (!*p) return -1;

#if defined(O_NOFOLLOW) && defined(O_DIRECTORY)
	int dir_flags = O_RDONLY | O_DIRECTORY;
#ifdef O_CLOEXEC
	dir_flags |= O_CLOEXEC;
#endif
	int dirfd = open(root, dir_flags);
	if (dirfd < 0) return -1;

	int fd = -1;
	char comp[NAME_MAX + 1];
	while (*p) {
		const char *slash = strchr(p, '/');
		size_t clen = slash ? (size_t)(slash - p) : strlen(p);
		if (clen == 0 || clen >= sizeof(comp) || (clen == 1 && p[0] == '.') ||
		    (clen == 2 && p[0] == '.' && p[1] == '.')) {
			close(dirfd);
			return -1;
		}
		memcpy(comp, p, clen);
		comp[clen] = '\0';

		if (slash) {
			int next = openat(dirfd, comp, dir_flags | O_NOFOLLOW);
			close(dirfd);
			if (next < 0) return -1;
			dirfd = next;
			p = slash + 1;
			if (!*p) {
				close(dirfd);
				return -1;
			}
		} else {
			int file_flags = O_RDONLY | O_NOFOLLOW;
#ifdef O_NONBLOCK
			file_flags |= O_NONBLOCK;
#endif
#ifdef O_CLOEXEC
			file_flags |= O_CLOEXEC;
#endif
			fd = openat(dirfd, comp, file_flags);
			close(dirfd);
			dirfd = -1;
			break;
		}
	}
	if (dirfd >= 0) close(dirfd);
	if (fd < 0) return -1;
#else
	char candidate[PATH_MAX];
	int cn = snprintf(candidate, sizeof(candidate), "%s/%s", root, p);
	if (cn <= 0 || (size_t)cn >= sizeof(candidate)) return -1;
	char real_file[PATH_MAX];
	if (!hw_sys_realpath(candidate, real_file, sizeof(real_file))) return -1;
	size_t rlen = strlen(root);
	if (strncmp(real_file, root, rlen) != 0) return -1;
	if (rlen > 1 && real_file[rlen] != '/' && real_file[rlen] != '\0') return -1;
	int fd = open(real_file, O_RDONLY);
	if (fd < 0) return -1;
#endif

	if (fstat(fd, st_out) != 0 || !S_ISREG(st_out->st_mode)) {
		close(fd);
		return -1;
	}
	return fd;
}

static int fill_static_target(const char *root, const char *rel_path, const char *content_type_override,
                              const char *cache_ctrl, int status, hw_static_target *out) {
	struct stat st;
	int fd = open_contained_next_file(root, rel_path, &st);
	if (fd < 0) return -1;
	memset(out, 0, sizeof(*out));
	out->status = status;
	out->fd = fd;
	out->size = (uint64_t)st.st_size;
	out->mtime = (int64_t)st.st_mtime;
	snprintf(out->etag, sizeof(out->etag), "W/\"%llx-%llx\"", (unsigned long long)out->size,
	         (unsigned long long)out->mtime);
	out->content_type = content_type_override ? content_type_override : hw_mime_type(rel_path);
	out->content_encoding = NULL;
	out->cache_control = cache_ctrl;
	out->vary_encoding = 1;
	return 0;
}

static int is_rsc_request(const hw_js_request *req) {
	if (!req) return 0;
	if (req->is_rsc) return 1;
	if (req->query && (strncmp(req->query, "_rsc=", 5) == 0 || strstr(req->query, "&_rsc=") != NULL)) return 1;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].key && strcasecmp(req->headers[i].key, "RSC") == 0 && req->headers[i].value &&
		    strcmp(req->headers[i].value, "1") == 0) {
			return 1;
		}
	}
	return 0;
}

// Try serving a pre-rendered HTML or RSC file from `.next/server/app` or `.next/server/pages`.
static int try_prerendered_file(const hw_nextjs_snapshot *snap, const char *clean_path, int want_rsc,
                                hw_static_target *out) {
	char server_dir[PATH_MAX];
	int sn = snprintf(server_dir, sizeof(server_dir), "%s/server", snap->next_dir);
	if (sn <= 0 || (size_t)sn >= sizeof(server_dir)) return -1;

	const char *trimmed = clean_path;
	if (strcmp(trimmed, "/") == 0) {
		trimmed = "/index";
	} else {
		size_t len = strlen(trimmed);
		if (len > 1 && trimmed[len - 1] == '/') {
			// Handled via candidate formatting below.
		}
	}

	char rel[PATH_MAX];
	const char *cc = "public, max-age=0, must-revalidate";
	if (want_rsc) {
		// App Router RSC payload: .next/server/app/<path>.rsc
		if (snprintf(rel, sizeof(rel), "app%s.rsc", trimmed) > 0 &&
		    fill_static_target(server_dir, rel, "text/x-component; charset=utf-8", cc, 200, out) == 0) {
			return 0;
		}
		if (strcmp(clean_path, "/") != 0 && snprintf(rel, sizeof(rel), "app%s/index.rsc", clean_path) > 0 &&
		    fill_static_target(server_dir, rel, "text/x-component; charset=utf-8", cc, 200, out) == 0) {
			return 0;
		}
	}

	// Pre-rendered HTML under .next/server/app and .next/server/pages.
	if (snprintf(rel, sizeof(rel), "app%s.html", trimmed) > 0 &&
	    fill_static_target(server_dir, rel, "text/html; charset=utf-8", cc, 200, out) == 0) {
		return 0;
	}
	if (snprintf(rel, sizeof(rel), "pages%s.html", trimmed) > 0 &&
	    fill_static_target(server_dir, rel, "text/html; charset=utf-8", cc, 200, out) == 0) {
		return 0;
	}
	if (strcmp(clean_path, "/") != 0) {
		if (snprintf(rel, sizeof(rel), "app%s/index.html", clean_path) > 0 &&
		    fill_static_target(server_dir, rel, "text/html; charset=utf-8", cc, 200, out) == 0) {
			return 0;
		}
		if (snprintf(rel, sizeof(rel), "pages%s/index.html", clean_path) > 0 &&
		    fill_static_target(server_dir, rel, "text/html; charset=utf-8", cc, 200, out) == 0) {
			return 0;
		}
	}
	return -1;
}

static void resolve_module_abs(const hw_nextjs_snapshot *snap, const nextjs_route *rt, int want_rsc, char *out,
                               size_t cap) {
	out[0] = '\0';
	if (rt->module_rel[0]) {
		snprintf(out, cap, "%s/server/%s", snap->next_dir, rt->module_rel);
		if (nj_file_exists(out)) return;
	}
	const char *sub = rt->is_app_router ? "app" : "pages";
	const char *pat = strcmp(rt->pattern, "/") == 0 ? "/index" : rt->pattern;
	if (want_rsc) {
		snprintf(out, cap, "%s/server/app%s.rsc", snap->next_dir, pat);
		if (nj_file_exists(out)) return;
	}
	snprintf(out, cap, "%s/server/%s%s.html", snap->next_dir, sub, pat);
	if (nj_file_exists(out)) return;
	snprintf(out, cap, "%s/server/%s%s/route.js", snap->next_dir, sub, pat);
	if (nj_file_exists(out)) return;
	snprintf(out, cap, "%s/server/%s%s/page.js", snap->next_dir, sub, pat);
	if (nj_file_exists(out)) return;
	snprintf(out, cap, "%s/server/%s%s.js", snap->next_dir, sub, pat);
	if (nj_file_exists(out)) return;
	out[0] = '\0';
}

// ==============================================================================================
// Part 4: Public hw_nextjs_app lifecycle & dispatch API
// ==============================================================================================

static hw_nextjs_app *nextjs_new_common(const char *site_root, const hw_js_runtime_v1 *rt, hw_js_plugin *plugin,
                                        char *err, size_t err_cap) {
	if (!site_root || !*site_root || !validate_runtime_vtable(rt)) {
		if (err && err_cap) snprintf(err, err_cap, "invalid Next.js site_root or js runtime");
		return NULL;
	}
	hw_nextjs_snapshot *snap = load_snapshot(site_root, 1, err, err_cap);
	if (!snap) return NULL;

	void *rt_ctx = rt->create(site_root, NULL, err, err_cap);
	if (!rt_ctx) {
		snapshot_unref(snap);
		return NULL;
	}

	hw_nextjs_app *app = calloc(1, sizeof(*app));
	if (!app) {
		rt->destroy(rt_ctx);
		snapshot_unref(snap);
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	snprintf(app->site_root, sizeof(app->site_root), "%s", site_root);
	snprintf(app->site_name, sizeof(app->site_name), "nextjs");
	app->rt = rt;
	app->rt_ctx = rt_ctx;
	app->plugin = plugin;
	pthread_mutex_init(&app->reload_mu, NULL);
	pthread_mutex_init(&app->snap_mu, NULL);
	app->current = snap;
	atomic_init(&app->generation, 1);
	return app;
}

hw_nextjs_app *hw_nextjs_new(const char *site_root, const char *runtime_spec, char *err, size_t err_cap) {
	hw_js_plugin *plugin = NULL;
	const hw_js_runtime_v1 *rt = NULL;

	if (runtime_spec && runtime_spec[0]) {
		size_t slen = strlen(runtime_spec);
		int looks_like_so = (strchr(runtime_spec, '/') != NULL) ||
		                    (slen > 3 && strcmp(runtime_spec + slen - 3, ".so") == 0) ||
		                    (slen > 6 && strcmp(runtime_spec + slen - 6, ".dylib") == 0);
		if (looks_like_so) {
			plugin = hw_js_plugin_load(runtime_spec, err, err_cap);
			if (!plugin) return NULL;
			rt = hw_js_plugin_vtable(plugin);
		} else {
			rt = hw_js_runtime_find(runtime_spec);
			if (!rt) {
				if (err && err_cap) snprintf(err, err_cap, "unknown js-runtime '%s'", runtime_spec);
				return NULL;
			}
		}
	} else {
		rt = hw_js_runtime_builtin();
	}

	hw_nextjs_app *app = nextjs_new_common(site_root, rt, plugin, err, err_cap);
	if (!app && plugin) hw_js_plugin_unload(plugin);
	return app;
}

hw_nextjs_app *hw_nextjs_new_with_runtime(const char *site_root, const hw_js_runtime_v1 *rt, char *err,
                                          size_t err_cap) {
	return nextjs_new_common(site_root, rt, NULL, err, err_cap);
}

void hw_nextjs_free(hw_nextjs_app *app) {
	if (!app) return;
	pthread_mutex_lock(&app->snap_mu);
	hw_nextjs_snapshot *old = app->current;
	app->current = NULL;
	pthread_mutex_unlock(&app->snap_mu);
	snapshot_unref(old);

	if (app->rt && app->rt_ctx) app->rt->destroy(app->rt_ctx);
	if (app->plugin) hw_js_plugin_unload(app->plugin);
	pthread_mutex_destroy(&app->snap_mu);
	pthread_mutex_destroy(&app->reload_mu);
	free(app);
}

void hw_nextjs_attach_hmr(hw_nextjs_app *app, struct hw_dev_hmr *hmr, const char *site_name) {
	if (!app) return;
	pthread_mutex_lock(&app->reload_mu);
	app->hmr = hmr;
	if (site_name && *site_name) {
		snprintf(app->site_name, sizeof(app->site_name), "%s", site_name);
	}
	pthread_mutex_unlock(&app->reload_mu);
}

int hw_nextjs_reload(hw_nextjs_app *app, char *err, size_t err_cap) {
	if (!app) {
		if (err && err_cap) snprintf(err, err_cap, "nextjs app is NULL");
		return -1;
	}
	pthread_mutex_lock(&app->reload_mu);
	uint64_t next_gen = atomic_load(&app->generation) + 1;
	hw_nextjs_snapshot *fresh = load_snapshot(app->site_root, next_gen, err, err_cap);
	if (!fresh) {
		pthread_mutex_unlock(&app->reload_mu);
		return -1;
	}

	char new_bid[64];
	snprintf(new_bid, sizeof(new_bid), "%s", fresh->build_id);

	// Atomic pointer swap under brief snap_mu; old snapshot stays alive for in-flight requests.
	pthread_mutex_lock(&app->snap_mu);
	hw_nextjs_snapshot *old = app->current;
	app->current = fresh;
	atomic_store(&app->generation, next_gen);
	pthread_mutex_unlock(&app->snap_mu);

	snapshot_unref(old);

	if (app->rt && app->rt->invalidate_module && app->rt_ctx) {
		(void)app->rt->invalidate_module(app->rt_ctx, NULL, next_gen);
	}

	struct hw_dev_hmr *hmr = app->hmr;
	char sname[64];
	snprintf(sname, sizeof(sname), "%s", app->site_name);
	pthread_mutex_unlock(&app->reload_mu);

	if (hmr) {
		(void)hw_hmr_broadcast_reload(hmr, sname, "nextjs", new_bid);
	}
	return 0;
}

int hw_nextjs_invalidate_module(hw_nextjs_app *app, const char *module_path) {
	if (!app) return -1;
	uint64_t gen = atomic_load(&app->generation);
	int rc = 0;
	if (app->rt && app->rt->invalidate_module && app->rt_ctx) {
		rc = app->rt->invalidate_module(app->rt_ctx, module_path, gen);
	}
	pthread_mutex_lock(&app->reload_mu);
	struct hw_dev_hmr *hmr = app->hmr;
	char sname[64];
	snprintf(sname, sizeof(sname), "%s", app->site_name);
	pthread_mutex_unlock(&app->reload_mu);
	if (hmr) {
		(void)hw_hmr_invalidate_module(hmr, sname, module_path ? module_path : "*");
	}
	return rc;
}

uint64_t hw_nextjs_generation(const hw_nextjs_app *app) {
	if (!app) return 0;
	return atomic_load(&app->generation);
}

int hw_nextjs_build_id(const hw_nextjs_app *app, char *out, size_t cap) {
	if (!app || !out || cap == 0) return -1;
	hw_nextjs_app *mut = (hw_nextjs_app *)(uintptr_t)app;
	hw_nextjs_snapshot *snap = snapshot_acquire(mut);
	if (!snap) return -1;
	snprintf(out, cap, "%s", snap->build_id);
	snapshot_unref(snap);
	return 0;
}

const char *hw_nextjs_runtime_name(const hw_nextjs_app *app) {
	return (app && app->rt) ? app->rt->name : "none";
}

int hw_nextjs_handle_http(hw_nextjs_app *app, const hw_js_request *req, const char *accept_encoding,
                          hw_static_target *static_out, hw_js_response *resp_out, char *err, size_t err_cap) {
	(void)accept_encoding;
	if (!app || !req || !req->path || !static_out || !resp_out) return HW_NEXTJS_ERROR;

	memset(static_out, 0, sizeof(*static_out));
	static_out->fd = -1;
	static_out->status = 404;

	char clean[512];
	if (decode_clean_next_path(req->path, clean, sizeof(clean)) != 0) {
		return HW_NEXTJS_BAD_PATH;
	}

	hw_nextjs_snapshot *snap = snapshot_acquire(app);
	if (!snap) return HW_NEXTJS_NOT_FOUND;

	int is_get_or_head = (!req->method || strcmp(req->method, "GET") == 0 || strcmp(req->method, "HEAD") == 0);
	int want_rsc = is_rsc_request(req);

	// 1. `/_next/static/*` -> `.next/static/*` with immutable caching.
	if (strncmp(clean, "/_next/static/", 14) == 0) {
		const char *rel = clean + 14;
		if (!*rel || !is_get_or_head) {
			snapshot_unref(snap);
			return HW_NEXTJS_NOT_FOUND;
		}
		if (fill_static_target(snap->static_dir, rel, NULL, "public, max-age=31536000, immutable", 200, static_out) ==
		    0) {
			snapshot_unref(snap);
			return HW_NEXTJS_STATIC;
		}
		snapshot_unref(snap);
		return HW_NEXTJS_NOT_FOUND;
	}

	// 2. `/_next/data/<BUILD_ID>/*.json` -> Pages Router data endpoint.
	if (strncmp(clean, "/_next/data/", 12) == 0) {
		const char *after = clean + 12;
		size_t bid_len = strlen(snap->build_id);
		if (bid_len == 0 || strncmp(after, snap->build_id, bid_len) != 0 || after[bid_len] != '/') {
			// Mismatched BUILD_ID: return 404 so the Next.js client triggers a full navigation reload.
			snapshot_unref(snap);
			return HW_NEXTJS_NOT_FOUND;
		}
		const char *data_rel = after + bid_len + 1; // e.g. "blog/hello.json" or "index.json"
		size_t dlen = strlen(data_rel);
		if (dlen < 6 || strcmp(data_rel + dlen - 5, ".json") != 0) {
			snapshot_unref(snap);
			return HW_NEXTJS_NOT_FOUND;
		}
		char server_dir[PATH_MAX];
		snprintf(server_dir, sizeof(server_dir), "%s/server", snap->next_dir);
		char cand[PATH_MAX];
		if (snprintf(cand, sizeof(cand), "pages/%s", data_rel) > 0 &&
		    fill_static_target(server_dir, cand, "application/json; charset=utf-8",
		                       "public, max-age=0, must-revalidate", 200, static_out) == 0) {
			snapshot_unref(snap);
			return HW_NEXTJS_STATIC;
		}
		if (snprintf(cand, sizeof(cand), "app/%s", data_rel) > 0 &&
		    fill_static_target(server_dir, cand, "application/json; charset=utf-8",
		                       "public, max-age=0, must-revalidate", 200, static_out) == 0) {
			snapshot_unref(snap);
			return HW_NEXTJS_STATIC;
		}
		if (snprintf(cand, sizeof(cand), "data/%s/%s", snap->build_id, data_rel) > 0 &&
		    fill_static_target(snap->next_dir, cand, "application/json; charset=utf-8",
		                       "public, max-age=0, must-revalidate", 200, static_out) == 0) {
			snapshot_unref(snap);
			return HW_NEXTJS_STATIC;
		}
		// Dynamic data route fallback: strip `.json` and match against Next.js routes.
		char route_path[512];
		size_t rlen = dlen - 5;
		if (rlen == 5 && memcmp(data_rel, "index", 5) == 0) {
			snprintf(route_path, sizeof(route_path), "/");
		} else {
			if (rlen + 2 >= sizeof(route_path)) rlen = sizeof(route_path) - 2;
			route_path[0] = '/';
			memcpy(route_path + 1, data_rel, rlen);
			route_path[rlen + 1] = '\0';
		}
		int best_idx = -1;
		hw_nextjs_match best_match;
		memset(&best_match, 0, sizeof(best_match));
		best_match.priority = -1;
		for (int i = 0; i < snap->route_count; i++) {
			hw_nextjs_match m;
			if (hw_nextjs_match_pattern(snap->routes[i].pattern, route_path, &m)) {
				if (m.priority > best_match.priority) {
					best_match = m;
					best_idx = i;
				}
			}
		}
		if (best_idx >= 0 && app->rt && app->rt->exec_api) {
			hw_js_kv kvs[HW_JS_MAX_PARAMS];
			for (size_t k = 0; k < best_match.param_count; k++) {
				kvs[k].key = best_match.params[k].key;
				kvs[k].value = best_match.params[k].value;
			}
			hw_js_request dreq = *req;
			dreq.path = route_path;
			dreq.route_pattern = snap->routes[best_idx].pattern;
			dreq.build_id = snap->build_id;
			dreq.params = kvs;
			dreq.param_count = best_match.param_count;
			hw_js_response_init(resp_out);
			int rc = app->rt->exec_api(app->rt_ctx, &dreq, resp_out, err, err_cap);
			snapshot_unref(snap);
			if (rc == 1) return HW_NEXTJS_DYNAMIC;
			hw_js_response_free(resp_out);
			return rc < 0 ? HW_NEXTJS_ERROR : HW_NEXTJS_NOT_FOUND;
		}
		snapshot_unref(snap);
		return HW_NEXTJS_NOT_FOUND;
	}

	// 3. Static files under `<site_root>/public/*` (e.g. favicon.ico, robots.txt, images).
	if (is_get_or_head && strcmp(clean, "/") != 0 && nj_dir_exists(snap->public_dir)) {
		if (fill_static_target(snap->public_dir, clean, NULL, "public, max-age=3600", 200, static_out) == 0) {
			snapshot_unref(snap);
			return HW_NEXTJS_STATIC;
		}
	}

	// 4. Pre-rendered static/ISR HTML or RSC files under `.next/server/app` & `.next/server/pages`.
	if (is_get_or_head && try_prerendered_file(snap, clean, want_rsc, static_out) == 0) {
		snapshot_unref(snap);
		return HW_NEXTJS_STATIC;
	}

	// 5. Match against loaded Next.js static + dynamic route table (highest priority wins).
	int best_idx = -1;
	hw_nextjs_match best_match;
	memset(&best_match, 0, sizeof(best_match));
	best_match.priority = -1;
	for (int i = 0; i < snap->route_count; i++) {
		hw_nextjs_match m;
		if (hw_nextjs_match_pattern(snap->routes[i].pattern, clean, &m)) {
			if (m.priority > best_match.priority) {
				best_match = m;
				best_idx = i;
			}
		}
	}

	if (best_idx >= 0 && app->rt) {
		const nextjs_route *rt_entry = &snap->routes[best_idx];
		char mod_abs[PATH_MAX];
		resolve_module_abs(snap, rt_entry, want_rsc, mod_abs, sizeof(mod_abs));

		hw_js_kv kvs[HW_JS_MAX_PARAMS];
		for (size_t k = 0; k < best_match.param_count; k++) {
			kvs[k].key = best_match.params[k].key;
			kvs[k].value = best_match.params[k].value;
		}

		hw_js_request jreq = *req;
		jreq.path = clean;
		jreq.route_pattern = rt_entry->pattern;
		jreq.module_path = mod_abs[0] ? mod_abs : NULL;
		jreq.build_id = snap->build_id;
		jreq.params = kvs;
		jreq.param_count = best_match.param_count;
		jreq.is_rsc = want_rsc;

		hw_js_response_init(resp_out);
		int rc = rt_entry->is_api ? app->rt->exec_api(app->rt_ctx, &jreq, resp_out, err, err_cap)
		                          : app->rt->render_ssr(app->rt_ctx, &jreq, resp_out, err, err_cap);
		snapshot_unref(snap);
		if (rc == 1) return HW_NEXTJS_DYNAMIC;
		hw_js_response_free(resp_out);
		return rc < 0 ? HW_NEXTJS_ERROR : HW_NEXTJS_NOT_FOUND;
	}

	// 6. Custom Next.js 404 page if present in `.next/server/pages/404.html` or `.next/server/app/_not-found.html`.
	if (is_get_or_head) {
		char server_dir[PATH_MAX];
		snprintf(server_dir, sizeof(server_dir), "%s/server", snap->next_dir);
		if (fill_static_target(server_dir, "app/_not-found.html", "text/html; charset=utf-8", "no-store", 404,
		                       static_out) == 0 ||
		    fill_static_target(server_dir, "pages/404.html", "text/html; charset=utf-8", "no-store", 404, static_out) ==
		        0) {
			snapshot_unref(snap);
			return HW_NEXTJS_STATIC;
		}
	}

	snapshot_unref(snap);
	return HW_NEXTJS_NOT_FOUND;
}
