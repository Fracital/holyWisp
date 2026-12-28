/*
 * apps/roblox_portal.c - Astro static site server for the 1:1 Roblox Web rebuild
 * (`use roblox_portal [key=value ...];`), implementing HW_APP_ABI_VERSION 1 (include/holywisp/app.h).
 */
#include "roblox_portal.h"

#include "holywisp/app.h"
#include "holywisp/buf.h"
#include "holywisp/roblox_session.h"
#include "holywisp/sys.h"

#include "rcc_rooms.h"
#include "roblox_trending.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define RP_DEFAULT_STATIC_DIR    "tools/roblox-astro/dist"
#define RP_DEFAULT_PRIVATE_URL   "/roblox-web"
#define RP_DEFAULT_FRONTEND_HOST "roblox.int.eli.gift"
#define RP_DEFAULT_ROOMS_API     "/rcc/rooms"
#define RP_DEFAULT_ACCOUNTS_API  "/roblox/account"
#define RP_DEFAULT_STOMP_URL     "/_pb"
#define RP_MAX_HOST_LEN          128

typedef struct roblox_portal_state {
	char static_dir[PATH_MAX];
	char real_root[PATH_MAX];
	size_t real_root_len;
	char private_url[128];
	size_t private_url_len;
	char frontend_host[RP_MAX_HOST_LEN];
	int enforce_host;
	char cdn_dir[PATH_MAX];
	char rooms_api[128];
	char accounts_api[128];
	char stomp_url[128];
	char trending_path[PATH_MAX];
	_Atomic int trending_loaded;
	pthread_mutex_t trending_mu;
	int64_t started_sec;
	hw_app_pg_pool *pg;
	_Atomic uint64_t requests;
	_Atomic uint64_t shell_hits;
	_Atomic uint64_t static_hits;
	_Atomic uint64_t not_modified;
	_Atomic uint64_t errors;
} roblox_portal_state;

// ---- Helpers ----------------------------------------------------------------------------------

static void add_hdr(hw_app_http_resp *resp, const char *line) {
	if (!resp || !line || strchr(line, '\r') || strchr(line, '\n')) return;
	if (resp->extra_header_count < HW_APP_MAX_HEADERS) {
		snprintf(resp->extra_headers[resp->extra_header_count++], HW_APP_MAX_HDR_LINE, "%s", line);
	}
}

static void add_security_headers(hw_app_http_resp *resp, int is_html) {
	add_hdr(resp, "X-Content-Type-Options: nosniff");
	add_hdr(resp, "Referrer-Policy: no-referrer");
	add_hdr(resp, "Cross-Origin-Resource-Policy: same-origin");
	if (is_html) {
		add_hdr(resp, "Cross-Origin-Opener-Policy: same-origin");
		add_hdr(resp, "Cross-Origin-Embedder-Policy: require-corp");
		add_hdr(
		    resp,
		    "Content-Security-Policy: default-src 'self'; "
		    "script-src 'self' 'unsafe-inline' 'unsafe-eval' 'wasm-unsafe-eval' blob: https://js.rev.iq; "
		    "style-src 'self' 'unsafe-inline'; "
		    "img-src 'self' data: blob: https://*.rbxcdn.com https://*.roblox.com https://fracit.al https://*.rev.iq; "
		    "font-src 'self' data: https://*.rbxcdn.com; "
		    "connect-src 'self' ws: wss: https://*.roblox.com https://*.rbxcdn.com https://*.int.eli.gift https://*.roblox.int.eli.gift https://apis.roblox.int.eli.gift https://games.roblox.int.eli.gift https://*.roblox.in.net https://apis.roblox.in.net https://games.roblox.in.net https://js.rev.iq https://*.rev.iq https://fracit.al roblox-studio-auth-in: roblox-studio-auth:; "
		    "media-src 'self' blob: https://*.rbxcdn.com; "
		    "worker-src 'self' blob:; frame-src 'self' blob: https://fracit.al roblox-studio-auth-in: roblox-studio-auth:; frame-ancestors 'self'");
	}
}

static void json_escape(const char *in, char *out, size_t cap) {
	size_t o = 0;
	for (const char *p = in ? in : ""; *p && o + 2 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '"' || c == '\\') {
			out[o++] = '\\';
			out[o++] = (char)c;
		} else if (c == '\n') {
			out[o++] = '\\';
			out[o++] = 'n';
		} else if (c == '\r') {
			out[o++] = '\\';
			out[o++] = 'r';
		} else if (c == '\t') {
			out[o++] = '\\';
			out[o++] = 't';
		} else if (c >= 0x20 && c != 0x7f) {
			out[o++] = (char)c;
		}
	}
	out[o] = '\0';
}

static int valid_prefix(const char *s) {
	if (!s || s[0] != '/') return 0;
	size_t n = strlen(s);
	if (n < 2 || n >= 120) return 0;
	if (s[n - 1] == '/') return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '_' ||
		      c == '-')) {
			return 0;
		}
		if (c == '/' && i > 0 && s[i - 1] == '/') return 0;
	}
	return 1;
}

static int valid_host_str(const char *s) {
	if (!s || !s[0]) return 0;
	size_t n = strlen(s);
	if (n >= RP_MAX_HOST_LEN) return 0;
	int seen_colon = 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == ':') {
			if (seen_colon || i == 0 || i + 1 == n) return 0;
			seen_colon = 1;
			continue;
		}
		if (seen_colon) {
			if (!(c >= '0' && c <= '9')) return 0;
		} else {
			if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) {
				return 0;
			}
			if (c == '.' && i > 0 && s[i - 1] == '.') return 0;
		}
	}
	return 1;
}

static int host_matches_frontend(const char *req_host, const char *configured) {
	if (!req_host || !req_host[0] || !configured || !configured[0]) return 0;
	const char *colon = strchr(req_host, ':');
	size_t rlen = colon ? (size_t)(colon - req_host) : strlen(req_host);
	const char *ccolon = strchr(configured, ':');
	size_t clen = ccolon ? (size_t)(ccolon - configured) : strlen(configured);
	return rlen == clen && strncasecmp(req_host, configured, rlen) == 0;
}

static int contains_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !*needle) return 0;
	size_t nlen = strlen(needle);
	for (const char *p = hay; *p; p++) {
		if (strncasecmp(p, needle, nlen) == 0) return 1;
	}
	return 0;
}

static const char *req_hdr(const hw_app_http_req *req, const char *name) {
	if (!req || !req->headers || !name) return NULL;
	for (size_t i = 0; i < req->header_count; i++) {
		if (req->headers[i].name && strcasecmp(req->headers[i].name, name) == 0) {
			return req->headers[i].value;
		}
	}
	return NULL;
}

static int accept_encoding_has(const char *ae, const char *enc) {
	if (!ae || !*ae || !enc || !*enc) return 0;
	size_t elen = strlen(enc);
	const char *p = ae;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *tok = p;
		while (*p && *p != ',' && *p != ';' && *p != ' ' && *p != '\t') p++;
		size_t tlen = (size_t)(p - tok);
		if (tlen == elen && strncasecmp(tok, enc, elen) == 0) return 1;
		while (*p && *p != ',') p++;
	}
	return 0;
}

static int etag_matches(const char *if_none_match, const char *etag) {
	if (!if_none_match || !*if_none_match || !etag || !*etag) return 0;
	const char *target = (strncmp(etag, "W/", 2) == 0) ? etag + 2 : etag;
	size_t tlen = strlen(target);
	const char *p = if_none_match;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',') p++;
		const char *end = p;
		while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
		size_t len = (size_t)(end - start);
		if (len == 1 && start[0] == '*') return 1;
		if (len >= 2 && start[0] == 'W' && start[1] == '/') {
			start += 2;
			len -= 2;
		}
		if (len == tlen && memcmp(start, target, tlen) == 0) return 1;
	}
	return 0;
}

static const char *mime_for_path(const char *path) {
	const char *dot = strrchr(path, '.');
	if (!dot) return "application/octet-stream";
	if (strcasecmp(dot, ".html") == 0 || strcasecmp(dot, ".htm") == 0) return "text/html; charset=utf-8";
	if (strcasecmp(dot, ".css") == 0) return "text/css; charset=utf-8";
	if (strcasecmp(dot, ".js") == 0 || strcasecmp(dot, ".mjs") == 0) return "application/javascript; charset=utf-8";
	if (strcasecmp(dot, ".json") == 0 || strcasecmp(dot, ".map") == 0) return "application/json; charset=utf-8";
	if (strcasecmp(dot, ".webmanifest") == 0) return "application/manifest+json; charset=utf-8";
	if (strcasecmp(dot, ".wasm") == 0) return "application/wasm";
	if (strcasecmp(dot, ".svg") == 0) return "image/svg+xml";
	if (strcasecmp(dot, ".png") == 0) return "image/png";
	if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) return "image/jpeg";
	if (strcasecmp(dot, ".webp") == 0) return "image/webp";
	if (strcasecmp(dot, ".ico") == 0) return "image/x-icon";
	if (strcasecmp(dot, ".txt") == 0) return "text/plain; charset=utf-8";
	if (strcasecmp(dot, ".xml") == 0) return "application/xml; charset=utf-8";
	if (strcasecmp(dot, ".ttf") == 0) return "font/ttf";
	if (strcasecmp(dot, ".otf") == 0) return "font/otf";
	if (strcasecmp(dot, ".woff") == 0) return "font/woff";
	if (strcasecmp(dot, ".woff2") == 0) return "font/woff2";
	return "application/octet-stream";
}

// Serve a regular file strictly contained under `root_dir` via sendfile (`resp->file_fd`).
// Returns 1 if served (200 or 304), 0 if not found, -1 if path rejected as unsafe.
static int has_valid_session_cookie(const hw_app_http_req *req);

static int serve_contained_file(roblox_portal_state *portal, const char *root_dir, const char *rel_path,
                                const hw_app_http_req *req, hw_app_http_resp *resp, int is_html, int immutable) {
	if (!root_dir || !root_dir[0] || !rel_path || !rel_path[0] || !req || !req->method) return 0;
	if (rel_path[0] == '/' || strstr(rel_path, "..") || strchr(rel_path, '\\')) return -1;
	if (contains_ci(rel_path, "%2e") || contains_ci(rel_path, "%2f") || contains_ci(rel_path, "%5c") ||
	    contains_ci(rel_path, ".roblosecurity")) {
		return -1;
	}
	for (const char *p = rel_path; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c < 0x20 || c == 0x7f) return -1;
	}

	char real_root_buf[PATH_MAX];
	const char *real_root = NULL;
	size_t rlen = 0;
	if (portal && portal->real_root_len > 0 && strcmp(root_dir, portal->static_dir) == 0) {
		real_root = portal->real_root;
		rlen = portal->real_root_len;
	} else {
		if (!hw_sys_realpath(root_dir, real_root_buf, sizeof(real_root_buf))) return 0;
		real_root = real_root_buf;
		rlen = strlen(real_root);
	}

	char candidate[PATH_MAX];
	int cn = snprintf(candidate, sizeof(candidate), "%s/%s", real_root, rel_path);
	if (cn <= 0 || (size_t)cn >= sizeof(candidate)) return -1;

	char real_file[PATH_MAX];
	if (!hw_sys_realpath(candidate, real_file, sizeof(real_file))) return 0;

	if (strncmp(real_file, real_root, rlen) != 0 || real_file[rlen] != '/') return -1;

	const char *mime = mime_for_path(real_file);
	const char *serve_path = real_file;
	const char *chosen_enc = NULL;
	char sidecar_cand[PATH_MAX];
	char sidecar_real[PATH_MAX];

	const int try_ssr = is_html && portal && portal->pg && has_valid_session_cookie(req) &&
	                    strcmp(req->method, "GET") == 0;

	int fd = -1;
	struct stat st;
	const char *ae = try_ssr ? NULL : req_hdr(req, "Accept-Encoding");
	const int want_br = !try_ssr && accept_encoding_has(ae, "br");
	const int want_gz = !try_ssr && accept_encoding_has(ae, "gzip");

	if (want_br || want_gz) {
		struct stat plain_st;
		if (stat(real_file, &plain_st) != 0 || !S_ISREG(plain_st.st_mode)) return 0;

		static const struct {
			const char *enc;
			const char *ext;
		} sidecars[] = {
		    {"br", ".br"},
		    {"gzip", ".gz"},
		};
		for (size_t i = 0; i < sizeof(sidecars) / sizeof(sidecars[0]); i++) {
			if (i == 0 && !want_br) continue;
			if (i == 1 && !want_gz) continue;
			int sn = snprintf(sidecar_cand, sizeof(sidecar_cand), "%s%s", real_file, sidecars[i].ext);
			if (sn <= 0 || (size_t)sn >= sizeof(sidecar_cand)) continue;
			if (!hw_sys_realpath(sidecar_cand, sidecar_real, sizeof(sidecar_real))) continue;
			if (strncmp(sidecar_real, real_root, rlen) != 0 || sidecar_real[rlen] != '/') continue;
			int sfd = open(sidecar_real, O_RDONLY | O_CLOEXEC);
			if (sfd < 0) continue;
			struct stat sst;
			if (fstat(sfd, &sst) == 0 && S_ISREG(sst.st_mode) && sst.st_mtime >= plain_st.st_mtime) {
				fd = sfd;
				st = sst;
				serve_path = sidecar_real;
				chosen_enc = sidecars[i].enc;
				break;
			}
			close(sfd);
		}
	}

	if (fd < 0) {
		fd = open(real_file, O_RDONLY | O_CLOEXEC);
		if (fd < 0) return 0;
		if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
			close(fd);
			return 0;
		}
	}

	char etag[96];
	if (chosen_enc) {
		snprintf(etag, sizeof(etag), "W/\"%llx-%llx-%s\"", (unsigned long long)st.st_mtime,
		         (unsigned long long)st.st_size, chosen_enc);
	} else {
		snprintf(etag, sizeof(etag), "W/\"%llx-%llx\"", (unsigned long long)st.st_mtime,
		         (unsigned long long)st.st_size);
	}

	char etag_hdr[128];
	snprintf(etag_hdr, sizeof(etag_hdr), "ETag: %s", etag);

	const int is_json_manifest = strstr(rel_path, "manifest.json") != NULL;
	const int is_studio_long = !is_json_manifest && (strncmp(rel_path, "vibedos-wasm/", 13) == 0 ||
	                                                 strncmp(rel_path, "roblox-studio/auth-snapshot/", 28) == 0 ||
	                                                 strncmp(rel_path, "roblox-studio/menu-snapshot/", 28) == 0 ||
	                                                 strncmp(rel_path, "macos-studio/build/", 19) == 0);
	const int is_studio_rt = strncmp(rel_path, "vibestudio-runtime/", 19) == 0 ||
	                         strncmp(rel_path, "macos-studio/web/", 17) == 0;
	const char *cache_hdr =
	    immutable ? "Cache-Control: public, max-age=31536000, immutable"
	              : ((is_html || is_json_manifest || strcmp(rel_path, "sw.js") == 0)
	                     ? "Cache-Control: no-cache"
	                     : (is_studio_long
	                            ? "Cache-Control: public, max-age=86400, stale-while-revalidate=604800"
	                            : (is_studio_rt ? "Cache-Control: public, max-age=3600, stale-while-revalidate=86400"
	                                            : "Cache-Control: public, max-age=300")));

	const char *inm = req_hdr(req, "If-None-Match");
	if (!try_ssr && etag_matches(inm, etag)) {
		close(fd);
		if (portal) atomic_fetch_add(&portal->not_modified, 1);
		resp->status = 304;
		add_security_headers(resp, is_html);
		if (!is_html && (strncmp(rel_path, "assets/rt/", 10) == 0 || strncmp(rel_path, "macos-studio/", 13) == 0)) {
			add_hdr(resp, "Cross-Origin-Embedder-Policy: require-corp");
		}
		add_hdr(resp, etag_hdr);
		add_hdr(resp, cache_hdr);
		add_hdr(resp, "Vary: Accept-Encoding");
		return 1;
	}

	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "%s", mime);
	add_security_headers(resp, is_html);
	if (!is_html && (strncmp(rel_path, "assets/rt/", 10) == 0 || strncmp(rel_path, "macos-studio/", 13) == 0)) {
		add_hdr(resp, "Cross-Origin-Embedder-Policy: require-corp");
	}
	add_hdr(resp, etag_hdr);
	add_hdr(resp, cache_hdr);
	add_hdr(resp, "Vary: Accept-Encoding");
	if (chosen_enc) {
		char ce[64];
		snprintf(ce, sizeof(ce), "Content-Encoding: %s", chosen_enc);
		add_hdr(resp, ce);
	}

	if (is_html && portal && portal->pg && !chosen_enc && has_valid_session_cookie(req) &&
	    strcmp(req->method, "GET") == 0 && st.st_size > 0 && st.st_size <= (2 * 1024 * 1024)) {
		hw_roblox_account_session sess;
		char serr[128] = {0};
		hw_roblox_session_lookup_fn lookup = hw_roblox_account_session_lookup();
		if (lookup && lookup(req, portal->pg, &sess, serr, sizeof(serr)) == 1 && !sess.is_guest &&
		    sess.account_id > 0) {
			size_t fsz = (size_t)st.st_size;
			char *html = malloc(fsz + 1);
			if (html) {
				size_t got = 0;
				while (got < fsz) {
					ssize_t r = read(fd, html + got, fsz - got);
					if (r <= 0) break;
					got += (size_t)r;
				}
				close(fd);
				if (got == fsz) {
					html[fsz] = '\0';
					char e_uname[160], e_dname[160], e_thumb[1024];
					json_escape(sess.username, e_uname, sizeof(e_uname));
					json_escape(sess.display_name[0] ? sess.display_name : sess.username, e_dname, sizeof(e_dname));
					json_escape(sess.thumbnail, e_thumb, sizeof(e_thumb));
					char ssr_tag[1600];
					int sn = snprintf(ssr_tag, sizeof(ssr_tag),
					                  "<script>window.__RBX_SSR_SESSION__={\"userId\":\"%" PRId64
					                  "\",\"accountId\":%" PRId64 ",\"username\":\"%s\",\"displayName\":\"%s\","
					                  "\"thumbnail\":\"%s\",\"isAdmin\":%s};</script>",
					                  sess.account_id, sess.account_id, e_uname, e_dname, e_thumb,
					                  sess.is_admin ? "true" : "false");
					const char *needle_auth = "data-auth=\"guest\"";
					const char *rep_auth = "data-auth=\"authed\"";
					const char *p_auth = strstr(html, needle_auth);
					const char *p_head = strstr(html, "</head>");
					hw_buf out;
					hw_buf_init(&out);
					int ok = (sn > 0 && (size_t)sn < sizeof(ssr_tag) && p_head);
					if (ok) {
						const char *cur = html;
						if (p_auth && p_auth < p_head) {
							ok &= hw_buf_append(&out, cur, (size_t)(p_auth - cur)) == 0;
							ok &= hw_buf_append(&out, rep_auth, strlen(rep_auth)) == 0;
							cur = p_auth + strlen(needle_auth);
						}
						ok &= hw_buf_append(&out, cur, (size_t)(p_head - cur)) == 0;
						ok &= hw_buf_append(&out, ssr_tag, (size_t)sn) == 0;
						ok &= hw_buf_append(&out, p_head, fsz - (size_t)(p_head - html)) == 0;
					}
					if (ok) {
						resp->extra_header_count = 0;
						resp->status = 200;
						snprintf(resp->content_type, sizeof(resp->content_type), "%s", mime);
						add_security_headers(resp, 1);
						add_hdr(resp, "Cache-Control: private, no-store");
						add_hdr(resp, "Vary: Cookie, Accept-Encoding");
						(void)hw_app_http_resp_set_body(resp, hw_buf_head(&out), hw_buf_avail(&out));
						hw_buf_free(&out);
						free(html);
						return 1;
					}
					hw_buf_free(&out);
				}
				free(html);
				// Fall back to opening the file fresh if SSR splice failed.
				fd = open(serve_path, O_RDONLY | O_CLOEXEC);
				if (fd < 0) return -1;
			}
		}
	}

	resp->file_fd = fd;
	resp->file_size = (uint64_t)st.st_size;
	return 1;
}

// ---- Config parsing ---------------------------------------------------------------------------

static void apply_kv(roblox_portal_state *st, const char *k, const char *v) {
	if (!k || !v || !*k) return;
	if (strcmp(k, "static_dir") == 0) {
		if (*v) snprintf(st->static_dir, sizeof(st->static_dir), "%s", v);
	} else if (strcmp(k, "private_url") == 0) {
		if (valid_prefix(v)) {
			snprintf(st->private_url, sizeof(st->private_url), "%s", v);
			st->private_url_len = strlen(st->private_url);
		}
	} else if (strcmp(k, "frontend_host") == 0) {
		if (valid_host_str(v)) snprintf(st->frontend_host, sizeof(st->frontend_host), "%s", v);
	} else if (strcmp(k, "enforce_host") == 0) {
		st->enforce_host = (strcmp(v, "1") == 0 || strcasecmp(v, "true") == 0 || strcasecmp(v, "on") == 0) ? 1 : 0;
	} else if (strcmp(k, "cdn_dir") == 0) {
		snprintf(st->cdn_dir, sizeof(st->cdn_dir), "%s", v);
	} else if (strcmp(k, "rooms_api") == 0) {
		if (valid_prefix(v)) snprintf(st->rooms_api, sizeof(st->rooms_api), "%s", v);
	} else if (strcmp(k, "accounts_api") == 0) {
		if (valid_prefix(v)) snprintf(st->accounts_api, sizeof(st->accounts_api), "%s", v);
	} else if (strcmp(k, "stomp_url") == 0) {
		if (valid_prefix(v)) snprintf(st->stomp_url, sizeof(st->stomp_url), "%s", v);
	} else if (strcmp(k, "trending_path") == 0) {
		if (*v) snprintf(st->trending_path, sizeof(st->trending_path), "%s", v);
	}
}

static void load_env_overrides(roblox_portal_state *st) {
	static const struct {
		const char *env;
		const char *key;
	} env_map[] = {
	    {"HW_ROBLOX_PORTAL_STATIC_DIR", "static_dir"},
	    {"HW_ROBLOX_PORTAL_PRIVATE_URL", "private_url"},
	    {"HW_ROBLOX_PORTAL_FRONTEND_HOST", "frontend_host"},
	    {"HW_ROBLOX_PORTAL_ENFORCE_HOST", "enforce_host"},
	    {"HW_ROBLOX_PORTAL_CDN_DIR", "cdn_dir"},
	    {"HW_ROBLOX_PORTAL_ROOMS_API", "rooms_api"},
	    {"HW_ROBLOX_PORTAL_ACCOUNTS_API", "accounts_api"},
	    {"HW_ROBLOX_PORTAL_STOMP_URL", "stomp_url"},
	    {"HW_ROBLOX_PORTAL_TRENDING_PATH", "trending_path"},
	};
	for (size_t i = 0; i < sizeof(env_map) / sizeof(env_map[0]); i++) {
		const char *val = getenv(env_map[i].env);
		if (val && val[0]) apply_kv(st, env_map[i].key, val);
	}
}

static void parse_arg_string(roblox_portal_state *st, const char *arg) {
	if (!arg || !*arg) return;
	const char *p = arg;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';' || *p == ',') p++;
		if (!*p) break;
		const char *tok = p;
		while (*p && *p != ' ' && *p != '\t' && *p != ';' && *p != ',') p++;
		size_t tlen = (size_t)(p - tok);
		const char *eq = memchr(tok, '=', tlen);
		if (!eq || eq == tok) continue;
		size_t klen = (size_t)(eq - tok);
		size_t vlen = tlen - klen - 1;
		if (klen >= 64 || vlen >= PATH_MAX) continue;
		char key[64];
		char val[PATH_MAX];
		memcpy(key, tok, klen);
		key[klen] = '\0';
		memcpy(val, eq + 1, vlen);
		val[vlen] = '\0';
		apply_kv(st, key, val);
	}
}

// ---- Fallback shell HTML ----------------------------------------------------------------------

static const char K_FALLBACK_SHELL_HTML[] = "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
                                            "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                                            "<title>Roblox</title></head><body>"
                                            "<div id=\"app\" data-portal=\"roblox_portal\">Loading Roblox Web...</div>"
                                            "</body></html>\n";

// ---- JSON endpoints ---------------------------------------------------------------------------

static int dir_has_index(const char *dir) {
	if (!dir || !dir[0]) return 0;
	char p[PATH_MAX];
	int n = snprintf(p, sizeof(p), "%s/index.html", dir);
	if (n <= 0 || (size_t)n >= sizeof(p)) return 0;
	struct stat st;
	return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static int serve_config_json(const roblox_portal_state *st, hw_app_http_resp *resp) {
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: no-store");

	char esc_dir[512], esc_priv[256], esc_host[256], esc_rooms[256], esc_accts[256], esc_stomp[256];
	json_escape(st->static_dir, esc_dir, sizeof(esc_dir));
	json_escape(st->private_url, esc_priv, sizeof(esc_priv));
	json_escape(st->frontend_host, esc_host, sizeof(esc_host));
	json_escape(st->rooms_api, esc_rooms, sizeof(esc_rooms));
	json_escape(st->accounts_api, esc_accts, sizeof(esc_accts));
	json_escape(st->stomp_url, esc_stomp, sizeof(esc_stomp));

	char buf[4096];
	snprintf(
	    buf, sizeof(buf),
	    "{\"ok\":true,\"app\":\"roblox_portal\",\"staticDir\":\"%s\",\"privateUrl\":\"%s\","
	    "\"frontendHost\":\"%s\",\"enforceHost\":%s,\"roomsApi\":\"%s\",\"accountsApi\":\"%s\","
	    "\"stompUrl\":\"%s\",\"catalogApi\":\"/roblox/catalog/entries\",\"marketApi\":\"/roblox/market\","
	    "\"socialApi\":\"/roblox/social\",\"trendingApi\":\"/roblox/trending\",\"krunkConfigUrl\":\"/krunk/config\","
	    "\"features\":{\"astroShell\":true,\"sendfile\":true,\"etag\":true,\"precompressed\":true,"
	    "\"cdnReady\":%s,\"staticReady\":%s}}\n",
	    esc_dir, esc_priv, esc_host, st->enforce_host ? "true" : "false", esc_rooms, esc_accts, esc_stomp,
	    st->cdn_dir[0] ? "true" : "false", dir_has_index(st->static_dir) ? "true" : "false");
	hw_app_http_resp_set_json(resp, 200, buf);
	return 1;
}

static int serve_health_json(const roblox_portal_state *st, hw_app_http_resp *resp) {
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: no-store");
	int64_t up = (int64_t)time(NULL) - st->started_sec;
	char json[512];
	snprintf(json, sizeof(json),
	         "{\"ok\":true,\"app\":\"roblox_portal\",\"engine\":\"holywisp-c11\",\"uptime\":%lld,"
	         "\"requests\":%llu,\"shell_hits\":%llu,\"static_hits\":%llu,\"not_modified\":%llu,"
	         "\"errors\":%llu,\"static_ready\":%s}\n",
	         (long long)(up > 0 ? up : 0), (unsigned long long)atomic_load(&st->requests),
	         (unsigned long long)atomic_load(&st->shell_hits), (unsigned long long)atomic_load(&st->static_hits),
	         (unsigned long long)atomic_load(&st->not_modified), (unsigned long long)atomic_load(&st->errors),
	         dir_has_index(st->static_dir) ? "true" : "false");
	hw_app_http_resp_set_json(resp, 200, json);
	return 1;
}

static int query_param_copy(const char *query, const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	if (!query || !query[0] || !key || !key[0]) return 0;
	size_t klen = strlen(key);
	const char *p = query;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t plen = amp ? (size_t)(amp - p) : strlen(p);
		if (plen > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
			const char *v = p + klen + 1;
			size_t vlen = plen - klen - 1;
			size_t o = 0;
			for (size_t i = 0; i < vlen && o + 1 < cap; i++) {
				if (v[i] == '+') {
					out[o++] = ' ';
				} else if (v[i] == '%' && i + 2 < vlen && isxdigit((unsigned char)v[i + 1]) &&
				           isxdigit((unsigned char)v[i + 2])) {
					char hex[3] = {v[i + 1], v[i + 2], '\0'};
					out[o++] = (char)strtoul(hex, NULL, 16);
					i += 2;
				} else {
					out[o++] = v[i];
				}
			}
			out[o] = '\0';
			return 1;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static int parse_positive_int(const char *s, int *out) {
	if (!s || !s[0] || !out) return 0;
	char *end = NULL;
	errno = 0;
	long v = strtol(s, &end, 10);
	if (errno != 0 || !end || *end != '\0' || v < 1 || v > 1000000L) return 0;
	*out = (int)v;
	return 1;
}

static int serve_trending_json(roblox_portal_state *st, const hw_app_http_req *req, hw_app_http_resp *resp) {
	if (atomic_load(&st->trending_loaded) == 0) {
		pthread_mutex_lock(&st->trending_mu);
		if (atomic_load(&st->trending_loaded) == 0) {
			const char *tp = st->trending_path[0] ? st->trending_path : HW_ROBLOX_TRENDING_DEFAULT_PATH;
			if (hw_roblox_trending_load(tp) == 0) {
				atomic_store(&st->trending_loaded, 1);
			}
		}
		pthread_mutex_unlock(&st->trending_mu);
	}

	char era[32];
	char sort[32];
	char page_str[32];
	char limit_str[32];
	int has_era = query_param_copy(req->query, "era", era, sizeof(era));
	int has_sort = query_param_copy(req->query, "sort", sort, sizeof(sort));
	int has_page = query_param_copy(req->query, "page", page_str, sizeof(page_str));
	int has_limit = query_param_copy(req->query, "limit", limit_str, sizeof(limit_str));

	int page = 1;
	int limit = HW_ROBLOX_TRENDING_DEFAULT_LIMIT;
	if (has_page && page_str[0] && !parse_positive_int(page_str, &page)) {
		atomic_fetch_add(&st->errors, 1);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid page parameter\"}\n");
		return 1;
	}
	if (has_limit && limit_str[0] && !parse_positive_int(limit_str, &limit)) {
		atomic_fetch_add(&st->errors, 1);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid limit parameter\"}\n");
		return 1;
	}

	hw_buf out;
	hw_buf_init(&out);
	int rc = hw_roblox_trending_query_json(has_era && era[0] ? era : NULL, has_sort && sort[0] ? sort : NULL, page,
	                                       limit, &out);
	if (rc != 0) {
		int err = errno;
		hw_buf_free(&out);
		atomic_fetch_add(&st->errors, 1);
		add_security_headers(resp, 0);
		if (err == EINVAL) {
			hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid trending query parameters\"}\n");
		} else if (err == ENOENT) {
			hw_app_http_resp_set_json(resp, 503, "{\"ok\":false,\"error\":\"trending dataset unavailable\"}\n");
		} else {
			hw_app_http_resp_set_json(resp, 500, "{\"ok\":false,\"error\":\"failed to query trending dataset\"}\n");
		}
		return 1;
	}

	resp->status = 200;
	snprintf(resp->content_type, sizeof(resp->content_type), "application/json; charset=utf-8");
	add_security_headers(resp, 0);
	add_hdr(resp, "Cache-Control: public, max-age=60");
	if (strcmp(req->method, "GET") == 0) {
		(void)hw_app_http_resp_set_body(resp, hw_buf_head(&out), hw_buf_avail(&out));
	}
	hw_buf_free(&out);
	return 1;
}

// ---- Route matching & redirects ---------------------------------------------------------------

static int has_valid_session_cookie(const hw_app_http_req *req) {
	const char *cookie = req_hdr(req, "Cookie");
	if (!cookie || !cookie[0]) return 0;
	static const char k_name[] = "hw_roblox_sid";
	const size_t nlen = sizeof(k_name) - 1;
	const char *p = cookie;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (!*p) break;
		if (strncmp(p, k_name, nlen) == 0 && p[nlen] == '=') {
			const char *val = p + nlen + 1;
			const char *semi = strchr(val, ';');
			size_t vlen = semi ? (size_t)(semi - val) : strlen(val);
			while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) vlen--;
			if (vlen < 8 || vlen > 128) return 0;
			if ((vlen == 7 && strncasecmp(val, "deleted", 7) == 0) ||
			    (vlen == 7 && strncasecmp(val, "expired", 7) == 0) ||
			    (vlen == 9 && strncasecmp(val, "undefined", 9) == 0)) {
				return 0;
			}
			for (size_t i = 0; i < vlen; i++) {
				unsigned char c = (unsigned char)val[i];
				if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
				      c == '_')) {
					return 0;
				}
			}
			return 1;
		}
		const char *semi = strchr(p, ';');
		if (!semi) break;
		p = semi + 1;
	}
	return 0;
}

static const char *match_exact_redirect(const char *path) {
	if (!path || path[0] != '/') return NULL;
	size_t len = strlen(path);
	while (len > 1 && path[len - 1] == '/') len--;

	// `/My/Messages` -> `/my/messages` (avoid redirecting canonical lowercase `/my/messages`).
	if (len == 12 && strncasecmp(path, "/my/messages", 12) == 0 && strncmp(path, "/my/messages", 12) != 0) {
		return "/my/messages";
	}

	static const struct {
		const char *from;
		const char *to;
	} redirects[] = {
	    {"/discover", "/charts"},
	    {"/games", "/charts"},
	    {"/groups", "/communities"},
	    {"/develop", "/create"},
	    {"/library", "/catalog"},
	    {"/marketplace", "/catalog"},
	    {"/avatar", "/my/avatar"},
	    {"/NewLogin", "/login"},
	    {"/login/new", "/login"},
	    {"/upgrades/robux", "/robux"},
	    {"/My/Avatar.aspx", "/my/avatar"},
	    {"/my/character", "/my/avatar"},
	    {"/My/Account.aspx", "/my/account"},
	    {"/My/Money.aspx", "/transactions"},
	};
	for (size_t i = 0; i < sizeof(redirects) / sizeof(redirects[0]); i++) {
		size_t flen = strlen(redirects[i].from);
		if (len == flen && strncasecmp(path, redirects[i].from, flen) == 0) {
			return redirects[i].to;
		}
	}
	return NULL;
}

static int serve_redirect(hw_app_http_resp *resp, int status, const char *target, const char *query) {
	char loc[HW_APP_MAX_HDR_LINE];
	int has_q = (query && query[0] && !strchr(query, '\r') && !strchr(query, '\n'));
	int n = has_q ? snprintf(loc, sizeof(loc), "Location: %s?%s", target, query)
	              : snprintf(loc, sizeof(loc), "Location: %s", target);
	if (n <= 0 || (size_t)n >= sizeof(loc)) {
		snprintf(loc, sizeof(loc), "Location: %s", target);
	}
	resp->status = status;
	add_security_headers(resp, 0);
	add_hdr(resp, loc);
	if (status == 301) {
		add_hdr(resp, "Cache-Control: public, max-age=3600");
	} else {
		add_hdr(resp, "Cache-Control: no-store");
		add_hdr(resp, "Vary: Cookie");
	}
	return 1;
}

static int path_is_prefix_or_exact(const char *path, const char *prefix) {
	size_t n = strlen(prefix);
	return strncmp(path, prefix, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

static int path_ends_with_segment(const char *path, const char *segment) {
	if (!path || !segment) return 0;
	size_t plen = strlen(path);
	while (plen > 1 && path[plen - 1] == '/') plen--;
	size_t slen = strlen(segment);
	if (plen < slen) return 0;
	return strncmp(path + plen - slen, segment, slen) == 0;
}

// Match all live Roblox Web SPA deep-link routes so direct loads serve index.html (200), never 404.
static int is_shell_route(const roblox_portal_state *st, const char *path) {
	if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0 || strcmp(path, st->private_url) == 0 ||
	    (strncmp(path, st->private_url, st->private_url_len) == 0 && strcmp(path + st->private_url_len, "/") == 0)) {
		return 1;
	}
	static const char *const spa_routes[] = {
	    "/home",      "/charts",        "/discover",       "/games",     "/catalog",     "/bundles", "/inventory",
	    "/trades",    "/transactions",  "/users",          "/my",        "/communities", "/groups",  "/create",
	    "/login",     "/signup",        "/robux",          "/tix",       "/giftcards",   "/redeem",  "/download",
	    "/support",   "/info",          "/search",         "/admin",     "/play-frame",  "/studio",  "/studiowin",
	    "/studiomac", "/studiomac-xnu", "/private-server", "/giveaways",
	};
	for (size_t i = 0; i < sizeof(spa_routes) / sizeof(spa_routes[0]); i++) {
		if (path_is_prefix_or_exact(path, spa_routes[i])) return 1;
	}
	return 0;
}

static int has_static_ext(const char *path) {
	const char *slash = strrchr(path, '/');
	const char *base = slash ? slash + 1 : path;
	const char *dot = strrchr(base, '.');
	if (!dot || dot == base) return 0;
	static const char *const exts[] = {
	    ".css",  ".js",  ".mjs", ".wasm", ".svg",  ".png",   ".jpg", ".jpeg", ".webp",        ".ico",
	    ".json", ".map", ".ttf", ".otf",  ".woff", ".woff2", ".txt", ".xml",  ".webmanifest",
	};
	for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
		if (strcasecmp(dot, exts[i]) == 0) return 1;
	}
	return 0;
}

// Resolve an Astro shell route to its pre-rendered `<route>/index.html`, parameterized template
// fallback (e.g. `/games/12345` -> `games/1/index.html`), or root `index.html`.
static int serve_astro_shell_route(roblox_portal_state *st, const char *path, const hw_app_http_req *req,
                                   hw_app_http_resp *resp) {
	// 1. Exact pre-rendered Astro directory page `<trimmed>/index.html` (e.g. `/home` -> `home/index.html`).
	const char *p = path;
	while (*p == '/') p++;
	size_t plen = strlen(p);
	while (plen > 0 && p[plen - 1] == '/') plen--;
	if (plen > 0 && plen < PATH_MAX - 16 && strcmp(p, "index.html") != 0 &&
	    !(plen == st->private_url_len - 1 && strncmp(p, st->private_url + 1, plen) == 0)) {
		char rel[PATH_MAX];
		int rn = snprintf(rel, sizeof(rel), "%.*s/index.html", (int)plen, p);
		if (rn > 0 && (size_t)rn < sizeof(rel)) {
			int rc = serve_contained_file(st, st->static_dir, rel, req, resp, 1, 0);
			if (rc == 1) return 1;
		}
	}

	// 2. Dynamic `/users/<id>/friends` and `/users/<id>/inventory` sub-pages.
	if (strncmp(path, "/users/", 7) == 0) {
		if (path_ends_with_segment(path, "/friends")) {
			int rc = serve_contained_file(st, st->static_dir, "users/friends/index.html", req, resp, 1, 0);
			if (rc == 1) return 1;
		} else if (path_ends_with_segment(path, "/inventory")) {
			int rc = serve_contained_file(st, st->static_dir, "users/inventory/index.html", req, resp, 1, 0);
			if (rc == 1) return 1;
		}
	}

	// Let /users/account-info fall through to roblox_api_compat for Studio JSON.
	if (strcmp(path, "/users/account-info") == 0) return 0;

	// 3. Parameterized Astro template fallbacks for dynamic IDs not pre-rendered at build time.
	static const struct {
		const char *prefix;
		const char *template_rel;
	} template_fallbacks[] = {
	    {"/games/", "games/1/index.html"},
	    {"/games", "games/1/index.html"},
	    {"/catalog/", "catalog/1/index.html"},
	    {"/catalog/", "catalog/index.html"},
	    {"/bundles/", "bundles/1/index.html"},
	    {"/bundles/", "catalog/index.html"},
	    {"/bundles", "bundles/1/index.html"},
	    {"/bundles", "catalog/index.html"},
	    {"/groups/", "groups/1/index.html"},
	    {"/groups", "groups/1/index.html"},
	    {"/users/friends", "users/friends/index.html"},
	    {"/users/inventory", "users/inventory/index.html"},
	    {"/users/", "users/1/profile/index.html"},
	    {"/users", "users/friends/index.html"},
	    {"/discover", "charts/index.html"},
	    {"/my/avatar", "my/avatar/index.html"},
	    {"/my/messages", "my/messages/index.html"},
	    {"/studio/", "studio/index.html"},
	    {"/my/", "my/account/index.html"},
	    {"/my", "my/account/index.html"},
	    {"/info/", "info/about/index.html"},
	    {"/info", "info/about/index.html"},
	    {"/search/", "search/experiences/index.html"},
	    {"/search", "search/experiences/index.html"},
	};
	for (size_t i = 0; i < sizeof(template_fallbacks) / sizeof(template_fallbacks[0]); i++) {
		size_t flen = strlen(template_fallbacks[i].prefix);
		if (strncmp(path, template_fallbacks[i].prefix, flen) == 0) {
			int rc = serve_contained_file(st, st->static_dir, template_fallbacks[i].template_rel, req, resp, 1, 0);
			if (rc == 1) return 1;
		}
	}

	// 4. Root `/` or `<private_url>` -> `index.html` (or `home/index.html` if root redirect is absent).
	int rc = serve_contained_file(st, st->static_dir, "index.html", req, resp, 1, 0);
	if (rc == 1) return 1;
	return serve_contained_file(st, st->static_dir, "home/index.html", req, resp, 1, 0);
}

// ---- hw_app_module lifecycle ------------------------------------------------------------------

static void *roblox_portal_init(const hw_app_host_ctx *host, char *err, size_t err_cap) {
	roblox_portal_state *st = calloc(1, sizeof(*st));
	if (!st) {
		if (err && err_cap) snprintf(err, err_cap, "out of memory");
		return NULL;
	}
	snprintf(st->static_dir, sizeof(st->static_dir), "%s", RP_DEFAULT_STATIC_DIR);
	snprintf(st->private_url, sizeof(st->private_url), "%s", RP_DEFAULT_PRIVATE_URL);
	st->private_url_len = strlen(st->private_url);
	snprintf(st->frontend_host, sizeof(st->frontend_host), "%s", RP_DEFAULT_FRONTEND_HOST);
	st->enforce_host = 0;
	st->cdn_dir[0] = '\0';
	snprintf(st->rooms_api, sizeof(st->rooms_api), "%s", RP_DEFAULT_ROOMS_API);
	snprintf(st->accounts_api, sizeof(st->accounts_api), "%s", RP_DEFAULT_ACCOUNTS_API);
	snprintf(st->stomp_url, sizeof(st->stomp_url), "%s", RP_DEFAULT_STOMP_URL);
	snprintf(st->trending_path, sizeof(st->trending_path), "%s", HW_ROBLOX_TRENDING_DEFAULT_PATH);
	atomic_init(&st->trending_loaded, 0);
	pthread_mutex_init(&st->trending_mu, NULL);
	if (host && host->arg && host->arg[0]) {
		parse_arg_string(st, host->arg);
	}
	load_env_overrides(st);
	if (hw_sys_realpath(st->static_dir, st->real_root, sizeof(st->real_root))) {
		st->real_root_len = strlen(st->real_root);
	} else {
		st->real_root[0] = '\0';
		st->real_root_len = 0;
	}
	if (host) st->pg = host->pg;
	st->started_sec = (int64_t)time(NULL);
	return st;
}

static int roblox_portal_on_http(void *state, const hw_app_http_req *req, hw_app_http_resp *resp) {
	roblox_portal_state *st = state;
	if (!st || !req || !req->path || !req->method || !resp) return 0;

	const char *path = req->path;

	int is_trending = (strcmp(path, "/roblox/trending") == 0);

	// Never swallow dedicated sibling app routes (except /roblox/trending owned by roblox_portal).
	if (!is_trending &&
	    (strncmp(path, "/rcc/", 5) == 0 || strcmp(path, "/rcc") == 0 || strncmp(path, "/roblox/", 8) == 0 ||
	     strncmp(path, "/krunk/", 7) == 0 || strcmp(path, "/krunk") == 0 || strncmp(path, "/__estrogen_fw", 14) == 0 ||
	     strncmp(path, "/rbx/", 5) == 0 || strncmp(path, "/stomp/", 7) == 0 || strcmp(path, "/_pb") == 0 ||
	     strncmp(path, "/_ho/", 5) == 0 || strcmp(path, "/api/status") == 0 || strcmp(path, "/studio/pbe") == 0 ||
	     strncmp(path, "/oauth/", 7) == 0 || strncmp(path, "/studio-login/", 14) == 0)) {
		return 0;
	}

	int is_config = (strncmp(path, st->private_url, st->private_url_len) == 0 &&
	                 strcmp(path + st->private_url_len, "/config") == 0);

	int is_health = (strncmp(path, st->private_url, st->private_url_len) == 0 &&
	                 strcmp(path + st->private_url_len, "/health") == 0);

	const char *redirect_to = (!is_trending && !is_config && !is_health) ? match_exact_redirect(path) : NULL;

	int is_shell = !is_trending && !is_config && !is_health && !redirect_to && is_shell_route(st, path);

	const char *asset_rel = NULL;
	int asset_immutable = 0;
	int asset_exclusive = 0;
	if (!is_trending && !is_config && !is_health && !redirect_to && !is_shell) {
		if (strncmp(path, "/_astro/", 8) == 0) {
			asset_rel = path + 1;
			asset_immutable = 1;
			asset_exclusive = 1;
		} else if (strncmp(path, "/fonts/", 7) == 0) {
			asset_rel = path + 1;
			asset_immutable = 1;
			asset_exclusive = 0;
		} else if (strncmp(path, "/assets/rt/", 11) == 0) {
			asset_rel = path + 1;
			asset_immutable = 0;
			asset_exclusive = 1;
		} else if (strncmp(path, "/icons/", 7) == 0) {
			asset_rel = path + 1;
			asset_immutable = 0;
			asset_exclusive = 1;
		} else if (strncmp(path, st->private_url, st->private_url_len) == 0 && path[st->private_url_len] == '/') {
			asset_rel = path + st->private_url_len + 1;
			asset_exclusive = 1;
		} else if (path[0] == '/' && path[1] != '\0' && has_static_ext(path)) {
			asset_rel = path + 1;
			asset_exclusive = 0;
		}
	}

	if (!is_trending && !is_config && !is_health && !redirect_to && !is_shell && !asset_rel) return 0;

	if (st->enforce_host && !host_matches_frontend(req->host, st->frontend_host)) {
		atomic_fetch_add(&st->requests, 1);
		atomic_fetch_add(&st->errors, 1);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"error\":\"host does not match configured frontend\"}\n");
		return 1;
	}

	// Same-origin guard when Origin is sent on non-GET/HEAD or when enforce_host is active.
	const char *origin = req_hdr(req, "Origin");
	if (origin && origin[0] &&
	    ((strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) || st->enforce_host) &&
	    !hw_rcc_same_origin(origin, req->host)) {
		atomic_fetch_add(&st->requests, 1);
		atomic_fetch_add(&st->errors, 1);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 403, "{\"ok\":false,\"error\":\"cross-origin request rejected\"}\n");
		return 1;
	}

	if (strcmp(req->method, "GET") != 0 && strcmp(req->method, "HEAD") != 0) {
		atomic_fetch_add(&st->requests, 1);
		add_security_headers(resp, 0);
		resp->status = 405;
		return 1;
	}

	if (is_trending) {
		atomic_fetch_add(&st->requests, 1);
		return serve_trending_json(st, req, resp);
	}

	if (is_health) {
		atomic_fetch_add(&st->requests, 1);
		return serve_health_json(st, resp);
	}

	if (is_config) {
		atomic_fetch_add(&st->requests, 1);
		return serve_config_json(st, resp);
	}

	if (redirect_to) {
		atomic_fetch_add(&st->requests, 1);
		return serve_redirect(resp, 301, redirect_to, req->query);
	}

	if (is_shell) {
		atomic_fetch_add(&st->requests, 1);
		if (strcmp(path, "/") == 0 && has_valid_session_cookie(req)) {
			return serve_redirect(resp, 302, "/home", NULL);
		}
		atomic_fetch_add(&st->shell_hits, 1);
		if (st->cdn_dir[0]) {
			add_hdr(resp, "Link: </rbx/clientsettingscdn/ClientSettings.json>; rel=preload; as=fetch; crossorigin, "
			              "</rbx/cdn/WasmLoader.js>; rel=preload; as=script; crossorigin, "
			              "</rbx/cdn/WasmPlayer.js>; rel=preload; as=script; crossorigin");
		}
		int rc = serve_astro_shell_route(st, path, req, resp);
		if (rc == 1) return 1;
		resp->status = 200;
		snprintf(resp->content_type, sizeof(resp->content_type), "text/html; charset=utf-8");
		add_security_headers(resp, 1);
		add_hdr(resp, "Cache-Control: no-cache");
		if (strcmp(req->method, "GET") == 0) {
			(void)hw_app_http_resp_set_body(resp, K_FALLBACK_SHELL_HTML, sizeof(K_FALLBACK_SHELL_HTML) - 1);
		}
		return 1;
	}

	int rc = serve_contained_file(st, st->static_dir, asset_rel, req, resp, 0, asset_immutable);
	if (rc == 1) {
		atomic_fetch_add(&st->requests, 1);
		atomic_fetch_add(&st->static_hits, 1);
		return 1;
	}
	if (rc < 0) {
		atomic_fetch_add(&st->requests, 1);
		atomic_fetch_add(&st->errors, 1);
		add_security_headers(resp, 0);
		hw_app_http_resp_set_json(resp, 400, "{\"ok\":false,\"error\":\"invalid asset path\"}\n");
		return 1;
	}
	// Pass through non-exclusive root static files (e.g. /client.js) so sibling apps like roblox_krunk can serve them.
	if (!asset_exclusive) return 0;

	atomic_fetch_add(&st->requests, 1);
	add_security_headers(resp, 0);
	hw_app_http_resp_set_json(resp, 404, "{\"ok\":false,\"error\":\"asset not found\"}\n");
	return 1;
}

static void roblox_portal_destroy(void *state) {
	roblox_portal_state *st = state;
	if (!st) return;
	pthread_mutex_destroy(&st->trending_mu);
	free(st);
}

static const hw_app_module K_ROBLOX_PORTAL_MODULE = {
    .abi_version = HW_APP_ABI_VERSION,
    .name = "roblox_portal",
    .default_mounts = {NULL},
    .default_mount_count = 0,
    .init = roblox_portal_init,
    .on_http = roblox_portal_on_http,
    .on_ws = NULL,
    .allow_domain = NULL,
    .on_reload = NULL,
    .destroy = roblox_portal_destroy,
};

const hw_app_module *hw_app_roblox_portal_v1(void) {
	return &K_ROBLOX_PORTAL_MODULE;
}
