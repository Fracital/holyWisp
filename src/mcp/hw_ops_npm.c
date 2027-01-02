/*
 * src/mcp/hw_ops_npm.c - Pure C11 implementation of hw_npm_login, hw_npm_sync,
 * and hw_pm_list MCP tools.
 *
 * Security invariants:
 * - Never prints, returns, or logs a bearer/CouchDB token value.
 * - Persists verified credentials to ~/.npmrc with mode 0600 via hw_hnpm_write_npmrc_auth.
 * - hw_npm_sync defaults to dryRun=true, apply=false and writes package.json only when
 *   apply is true and dryRun is false.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_npm.h"

#include "holywisp/buf.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define HW_NPM_DEFAULT_PM_REG "https://pm.eli.gift"
#define HW_NPM_DEFAULT_NPMJS  "https://registry.npmjs.org"

typedef struct {
	char www_authenticate[256];
	char npm_notice[256];
	int otp_required;
} hw_hnpm_http_meta;

extern int hw_hnpm_normalize_registry_url(const char *raw, char *out, size_t out_cap);
extern int hw_hnpm_write_npmrc_auth(const char *registry, const char *token);
extern int hw_hnpm_http_request_ex(const char *method, const char *url, const char *content_type, const char *accept,
                                   const char *auth_header, const char *otp, const uint8_t *body, size_t body_len,
                                   uint8_t **out_body, size_t *out_len, long *out_status, hw_hnpm_http_meta *out_meta);
extern int hw_hnpm_http_get_accept(const char *url, const char *accept, const char *bearer, uint8_t **out_body,
                                   size_t *out_len, long *out_status);

static const char *const DEFAULT_CONSUMER_ROOTS[] = {
    "/home/dev/src/Fracital",   "/home/dev/src/powermouse", "/home/dev/src/SystemYA", "/home/dev/src/abstract",
    "/home/dev/src/abstractv2", "/home/dev/src/holyWisp",   "/home/dev/src/vibeos",   "/home/dev/src/holt",
    "/home/dev/src/estrogen",   "/home/dev/src/kewl",
};

static const char *resolve_consumer_root(const char *path, char *buf, size_t cap) {
	if (!path || !buf || cap == 0) return path;
	if (access(path, R_OK) == 0 || strncmp(path, "/home/dev/src/", 14) != 0) return path;
	const char *home = getenv("HOME");
	if (!home || !home[0]) return path;
	snprintf(buf, cap, "%s/src/%s", home, path + 14);
	if (access(buf, R_OK) == 0) return buf;
	if (strcmp(path + 14, "powermouse") == 0) {
		snprintf(buf, cap, "%s/src/powerMouse", home);
		if (access(buf, R_OK) == 0) return buf;
	}
	return path;
}

// ---- Minimal JSON helpers --------------------------------------------------------------------

static void buf_puts(hw_buf *b, const char *s) {
	if (s) (void)hw_buf_append(b, s, strlen(s));
}

static void buf_printf(hw_buf *b, const char *fmt, ...) {
	char tmp[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n > 0) {
		size_t len = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1;
		(void)hw_buf_append(b, tmp, len);
	}
}

static void buf_json_str(hw_buf *b, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	(void)hw_buf_append(b, "\"", 1);
	const char *p = s ? s : "";
	while (*p) {
		const char *run = p;
		while (*p) {
			unsigned char c = (unsigned char)*p;
			if (c < 0x20 || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run) (void)hw_buf_append(b, run, (size_t)(p - run));
		if (!*p) break;
		unsigned char c = (unsigned char)*p++;
		if (c == '"' || c == '\\') {
			char esc[2] = {'\\', (char)c};
			(void)hw_buf_append(b, esc, 2);
		} else if (c == '\n') {
			(void)hw_buf_append(b, "\\n", 2);
		} else if (c == '\r') {
			(void)hw_buf_append(b, "\\r", 2);
		} else if (c == '\t') {
			(void)hw_buf_append(b, "\\t", 2);
		} else {
			char uesc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
			(void)hw_buf_append(b, uesc, 6);
		}
	}
	(void)hw_buf_append(b, "\"", 1);
}

static const char *j_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
	return p;
}

static const char *j_skip_val(const char *p) {
	p = j_ws(p);
	if (!p || !*p) return p;
	if (*p == '"') {
		p++;
		while (*p) {
			if (*p == '\\' && p[1]) {
				p += 2;
				continue;
			}
			if (*p == '"') return p + 1;
			p++;
		}
		return p;
	}
	if (*p == '{' || *p == '[') {
		char open = *p, close = (*p == '{') ? '}' : ']';
		int depth = 1;
		p++;
		while (*p && depth > 0) {
			if (*p == '"') {
				p = j_skip_val(p);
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
	while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
	return p;
}

static const char *j_find_key_obj(const char *obj, const char *key) {
	const char *p = j_ws(obj);
	if (!p || *p != '{') return NULL;
	p++;
	size_t klen = strlen(key);
	for (;;) {
		p = j_ws(p);
		if (!*p || *p == '}') return NULL;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '"') return NULL;
		const char *ks = p + 1;
		const char *ke = j_skip_val(p);
		size_t cur_len = (ke > ks && *(ke - 1) == '"') ? (size_t)(ke - 1 - ks) : 0;
		p = j_ws(ke);
		if (*p != ':') return NULL;
		const char *val = j_ws(p + 1);
		if (cur_len == klen && strncmp(ks, key, klen) == 0) return val;
		p = j_skip_val(val);
	}
}

static int j_get_str_obj(const char *obj, const char *key, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	const char *v = j_find_key_obj(obj, key);
	if (!v || *v != '"') return 0;
	v++;
	size_t o = 0;
	while (*v && *v != '"' && o + 1 < cap) {
		if (*v == '\\' && v[1]) {
			v++;
			if (*v == 'n')
				out[o++] = '\n';
			else if (*v == 'r')
				out[o++] = '\r';
			else if (*v == 't')
				out[o++] = '\t';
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

static int j_get_bool_obj(const char *obj, const char *key, int def_val) {
	const char *v = j_find_key_obj(obj, key);
	if (!v) return def_val;
	if (strncmp(v, "true", 4) == 0) return 1;
	if (strncmp(v, "false", 5) == 0) return 0;
	return def_val;
}

static int j_iter_arr(const char *arr, const char **cursor, const char **out_elem) {
	const char *p = *cursor ? *cursor : j_ws(arr);
	if (!p) return 0;
	if (!*cursor) {
		if (*p != '[') return 0;
		p++;
	}
	p = j_ws(p);
	while (*p == ',') p = j_ws(p + 1);
	if (!*p || *p == ']') return 0;
	*out_elem = p;
	*cursor = j_skip_val(p);
	return 1;
}

static void resolve_reg_url(const char *raw, const char *fallback, char *out, size_t cap) {
	const char *in = (raw && raw[0]) ? raw : fallback;
	if (strcasecmp(in, "pm") == 0 || strcasecmp(in, "pm.eli.gift") == 0) {
		in = HW_NPM_DEFAULT_PM_REG;
	} else if (strcasecmp(in, "npmjs") == 0 || strcasecmp(in, "npmjs.org") == 0 ||
	           strcasecmp(in, "registry.npmjs.org") == 0) {
		in = HW_NPM_DEFAULT_NPMJS;
	}
	if (hw_hnpm_normalize_registry_url(in, out, cap) != 0) {
		snprintf(out, cap, "%s", in);
	}
	size_t len = strlen(out);
	while (len > 0 && out[len - 1] == '/') out[--len] = '\0';
}

static void url_encode_path(const char *src, char *dst, size_t cap) {
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;
	for (const char *p = src ? src : ""; *p && o + 4 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		    c == '.' || c == '~') {
			dst[o++] = (char)c;
		} else {
			dst[o++] = '%';
			dst[o++] = hex[(c >> 4) & 0x0F];
			dst[o++] = hex[c & 0x0F];
		}
	}
	dst[o] = '\0';
}

static long npm_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
	return (long)(ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

static const char *strip_ver_prefix(const char *v) {
	if (!v) return "";
	while (*v == '^' || *v == '~') v++;
	return v;
}

// ---- hw_npm_login ----------------------------------------------------------------------------

int hw_ops_npm_login(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";

	char reg_raw[256] = "", token[512] = "", username[256] = "", password[512] = "", otp[64] = "";
	(void)j_get_str_obj(args, "registry", reg_raw, sizeof(reg_raw));
	(void)j_get_str_obj(args, "token", token, sizeof(token));
	(void)j_get_str_obj(args, "username", username, sizeof(username));
	(void)j_get_str_obj(args, "password", password, sizeof(password));
	(void)j_get_str_obj(args, "otp", otp, sizeof(otp));
	int persist = j_get_bool_obj(args, "persist", 1);

	char base[384];
	resolve_reg_url(reg_raw, HW_NPM_DEFAULT_NPMJS, base, sizeof(base));

	if (token[0]) {
		char url[512];
		snprintf(url, sizeof(url), "%s/-/whoami", base);
		char auth_hdr[600];
		snprintf(auth_hdr, sizeof(auth_hdr), "Bearer %s", token);
		uint8_t *resp = NULL;
		size_t rlen = 0;
		long status = 0;
		hw_hnpm_http_meta meta;
		memset(&meta, 0, sizeof(meta));
		int rc = hw_hnpm_http_request_ex("GET", url, NULL, "application/json", auth_hdr, otp[0] ? otp : NULL, NULL, 0,
		                                 &resp, &rlen, &status, &meta);
		memset(auth_hdr, 0, sizeof(auth_hdr));
		char who[256] = "";
		if (rc == 0 && status >= 200 && status < 300 && resp) {
			(void)j_get_str_obj((const char *)resp, "username", who, sizeof(who));
		}
		if (rc != 0 || status < 200 || status >= 300 || !who[0]) {
			char err_msg[256] = "token verification failed";
			if (resp) (void)j_get_str_obj((const char *)resp, "error", err_msg, sizeof(err_msg));
			free(resp);
			memset(token, 0, sizeof(token));
			buf_puts(out, "{\"ok\":false,\"mode\":\"token\",\"registry\":");
			buf_json_str(out, base);
			buf_printf(out, ",\"status\":%ld,\"error\":", status);
			buf_json_str(out, err_msg);
			buf_puts(out, "}\n");
			(void)hw_buf_append_u8(out, '\0');
			if (is_error) *is_error = 1;
			return -1;
		}
		free(resp);
		int persisted = 0;
		if (persist) {
			persisted = (hw_hnpm_write_npmrc_auth(base, token) == 0);
		}
		memset(token, 0, sizeof(token));
		// Never include the token value in the response.
		buf_puts(out, "{\"ok\":true,\"mode\":\"token\",\"registry\":");
		buf_json_str(out, base);
		buf_puts(out, ",\"username\":");
		buf_json_str(out, who);
		buf_printf(out, ",\"persisted\":%s}\n", persisted ? "true" : "false");
		(void)hw_buf_append_u8(out, '\0');
		return 0;
	}

	if (username[0] && password[0]) {
		char enc_user[512];
		url_encode_path(username, enc_user, sizeof(enc_user));
		char url[960];
		snprintf(url, sizeof(url), "%s/-/user/org.couchdb.user:%s", base, enc_user);

		char date_buf[64];
		time_t now = time(NULL);
		struct tm tmv;
		gmtime_r(&now, &tmv);
		strftime(date_buf, sizeof(date_buf), "%Y-%m-%dT%H:%M:%SZ", &tmv);

		hw_buf body;
		hw_buf_init(&body);
		buf_puts(&body, "{\"_id\":");
		char id_str[300];
		snprintf(id_str, sizeof(id_str), "org.couchdb.user:%s", username);
		buf_json_str(&body, id_str);
		buf_puts(&body, ",\"name\":");
		buf_json_str(&body, username);
		buf_puts(&body, ",\"password\":");
		buf_json_str(&body, password);
		buf_puts(&body, ",\"type\":\"user\",\"roles\":[],\"date\":");
		buf_json_str(&body, date_buf);
		buf_puts(&body, "}");

		uint8_t *resp = NULL;
		size_t rlen = 0;
		long status = 0;
		hw_hnpm_http_meta meta;
		memset(&meta, 0, sizeof(meta));
		int rc = hw_hnpm_http_request_ex("PUT", url, "application/json", "application/json", NULL, otp[0] ? otp : NULL,
		                                 hw_buf_head(&body), hw_buf_avail(&body), &resp, &rlen, &status, &meta);
		memset(password, 0, sizeof(password));
		if (body.data) memset(body.data, 0, body.cap);
		hw_buf_free(&body);

		char issued_tok[512] = "";
		if (rc == 0 && status >= 200 && status < 300 && resp) {
			(void)j_get_str_obj((const char *)resp, "token", issued_tok, sizeof(issued_tok));
		}
		if (!issued_tok[0]) {
			char err_msg[256] = "registry login did not return a token";
			if (resp) (void)j_get_str_obj((const char *)resp, "error", err_msg, sizeof(err_msg));
			free(resp);
			buf_puts(out, "{\"ok\":false,\"mode\":\"couchdb\",\"registry\":");
			buf_json_str(out, base);
			buf_printf(out, ",\"status\":%ld,\"error\":", status);
			buf_json_str(out, err_msg);
			buf_printf(out, ",\"otpRequired\":%s,\"wwwAuthenticate\":", meta.otp_required ? "true" : "false");
			buf_json_str(out, meta.www_authenticate);
			buf_puts(out, "}\n");
			(void)hw_buf_append_u8(out, '\0');
			if (is_error) *is_error = 1;
			return -1;
		}
		free(resp);
		int persisted = 0;
		if (persist) {
			persisted = (hw_hnpm_write_npmrc_auth(base, issued_tok) == 0);
		}
		memset(issued_tok, 0, sizeof(issued_tok));
		// Never include the token value in the response.
		buf_puts(out, "{\"ok\":true,\"mode\":\"couchdb\",\"registry\":");
		buf_json_str(out, base);
		buf_puts(out, ",\"username\":");
		buf_json_str(out, username);
		buf_printf(out, ",\"persisted\":%s}\n", persisted ? "true" : "false");
		(void)hw_buf_append_u8(out, '\0');
		return 0;
	}

	// Web login initiation fallback (POST /-/v1/login).
	char host[128] = "localhost";
	(void)gethostname(host, sizeof(host) - 1);
	hw_buf body;
	hw_buf_init(&body);
	buf_puts(&body, "{\"hostname\":");
	buf_json_str(&body, host);
	buf_puts(&body, "}");
	char url[512];
	snprintf(url, sizeof(url), "%s/-/v1/login", base);
	uint8_t *resp = NULL;
	size_t rlen = 0;
	long status = 0;
	hw_hnpm_http_meta meta;
	memset(&meta, 0, sizeof(meta));
	int rc = hw_hnpm_http_request_ex("POST", url, "application/json", "application/json", NULL, NULL,
	                                 hw_buf_head(&body), hw_buf_avail(&body), &resp, &rlen, &status, &meta);
	hw_buf_free(&body);

	char login_url[512] = "", done_url[512] = "";
	if (rc == 0 && status >= 200 && status < 300 && resp) {
		(void)j_get_str_obj((const char *)resp, "loginUrl", login_url, sizeof(login_url));
		(void)j_get_str_obj((const char *)resp, "doneUrl", done_url, sizeof(done_url));
	}
	if (!login_url[0]) {
		char err_msg[320] = "registry does not support /-/v1/login web auth; supply token instead";
		if (resp) (void)j_get_str_obj((const char *)resp, "error", err_msg, sizeof(err_msg));
		free(resp);
		buf_puts(out, "{\"ok\":false,\"mode\":\"web\",\"registry\":");
		buf_json_str(out, base);
		buf_printf(out, ",\"status\":%ld,\"error\":", status);
		buf_json_str(out, err_msg);
		buf_puts(out, "}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	free(resp);
	buf_puts(out, "{\"ok\":true,\"mode\":\"web\",\"registry\":");
	buf_json_str(out, base);
	buf_puts(out, ",\"loginUrl\":");
	buf_json_str(out, login_url);
	buf_puts(out, ",\"doneUrl\":");
	if (done_url[0])
		buf_json_str(out, done_url);
	else
		buf_puts(out, "null");
	buf_puts(out, "}\n");
	(void)hw_buf_append_u8(out, '\0');
	return 0;
}

// ---- Catalog helper shared by hw_pm_list and hw_npm_sync -------------------------------------

typedef struct {
	char name[192];
	char latest[64];
	char nightly[64];
	unsigned long long size_bytes;
} cat_pkg;

static int fetch_catalog_json(const char *base, uint8_t **out_body, size_t *out_len, long *out_status) {
	char url[512];
	snprintf(url, sizeof(url), "%s/-/v1/catalog", base);
	int rc = hw_hnpm_http_get_accept(url, "application/json", NULL, out_body, out_len, out_status);
	if (rc == 0 && *out_status >= 200 && *out_status < 300 && *out_body) return 0;
	free(*out_body);
	*out_body = NULL;
	*out_len = 0;
	return -1;
}

static size_t parse_catalog_pkgs(const char *json, cat_pkg *out, size_t max_out) {
	const char *arr = j_find_key_obj(json, "packages");
	if (!arr || *arr != '[') return 0;
	size_t n = 0;
	const char *cur = NULL, *elem = NULL;
	while (n < max_out && j_iter_arr(arr, &cur, &elem)) {
		if (*elem != '{') continue;
		cat_pkg *p = &out[n];
		memset(p, 0, sizeof(*p));
		if (!j_get_str_obj(elem, "name", p->name, sizeof(p->name)) || !p->name[0]) continue;
		(void)j_get_str_obj(elem, "latest", p->latest, sizeof(p->latest));
		(void)j_get_str_obj(elem, "nightly", p->nightly, sizeof(p->nightly));
		const char *dt = j_find_key_obj(elem, "dist-tags");
		if (dt && *dt == '{') {
			if (!p->latest[0]) (void)j_get_str_obj(dt, "latest", p->latest, sizeof(p->latest));
			if (!p->nightly[0]) (void)j_get_str_obj(dt, "nightly", p->nightly, sizeof(p->nightly));
		}
		if (!p->latest[0]) (void)j_get_str_obj(elem, "version", p->latest, sizeof(p->latest));
		const char *sz = j_find_key_obj(elem, "size");
		if (sz && isdigit((unsigned char)*sz)) p->size_bytes = strtoull(sz, NULL, 10);
		n++;
	}
	return n;
}

static const cat_pkg *find_cat_pkg(const cat_pkg *pkgs, size_t count, const char *name) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(pkgs[i].name, name) == 0) return &pkgs[i];
	}
	return NULL;
}

// ---- hw_npm_sync -----------------------------------------------------------------------------

static char *read_file_text(const char *path) {
	FILE *fp = fopen(path, "r");
	if (!fp) return NULL;
	hw_buf b;
	hw_buf_init(&b);
	char chunk[4096];
	size_t n;
	while ((n = fread(chunk, 1, sizeof(chunk), fp)) > 0) {
		(void)hw_buf_append(&b, chunk, n);
	}
	fclose(fp);
	(void)hw_buf_append_u8(&b, '\0');
	return (char *)b.data;
}

// Replace `"<pkg>": "<old>"` inside a specific dependency section of package.json text
// while preserving surrounding formatting.
static int replace_dep_spec(hw_buf *doc, const char *pkg_name, const char *old_spec, const char *new_ver) {
	char needle[512];
	size_t plen = strlen(pkg_name);
	if (plen + 3 > sizeof(needle)) return 0;
	needle[0] = '"';
	memcpy(needle + 1, pkg_name, plen);
	needle[1 + plen] = '"';
	needle[2 + plen] = '\0';
	size_t nlen = plen + 2;
	const char *text = (const char *)hw_buf_head(doc);
	const char *p = text;
	while ((p = strstr(p, needle)) != NULL) {
		const char *after = j_ws(p + nlen);
		if (*after != ':') {
			p += nlen;
			continue;
		}
		const char *vs = j_ws(after + 1);
		if (*vs != '"') {
			p += nlen;
			continue;
		}
		size_t old_len = strlen(old_spec);
		if (strncmp(vs + 1, old_spec, old_len) == 0 && vs[1 + old_len] == '"') {
			size_t prefix = (size_t)(vs + 1 - text);
			size_t suffix_off = prefix + old_len;
			size_t tail_len = strlen(text + suffix_off);
			hw_buf next;
			hw_buf_init(&next);
			(void)hw_buf_append(&next, text, prefix);
			(void)hw_buf_append(&next, new_ver, strlen(new_ver));
			(void)hw_buf_append(&next, text + suffix_off, tail_len + 1);
			hw_buf_free(doc);
			*doc = next;
			return 1;
		}
		p += nlen;
	}
	return 0;
}

int hw_ops_npm_sync(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	const char *args = (args_json && args_json[0]) ? args_json : "{}";

	char reg_raw[256] = "", channel[32] = "latest";
	(void)j_get_str_obj(args, "registry", reg_raw, sizeof(reg_raw));
	(void)j_get_str_obj(args, "channel", channel, sizeof(channel));
	if (!channel[0]) snprintf(channel, sizeof(channel), "latest");
	if (strcmp(channel, "latest") != 0 && strcmp(channel, "nightly") != 0) {
		buf_puts(out, "{\"ok\":false,\"error\":\"channel must be 'latest' or 'nightly'\",\"projects\":[]}\n");
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}
	int dry_run = j_get_bool_obj(args, "dryRun", 1);
	int apply = j_get_bool_obj(args, "apply", 0);
	int should_write = apply && !dry_run;

	char base[384];
	resolve_reg_url(reg_raw, HW_NPM_DEFAULT_PM_REG, base, sizeof(base));

	uint8_t *cat_raw = NULL;
	size_t cat_len = 0;
	long cat_status = 0;
	if (fetch_catalog_json(base, &cat_raw, &cat_len, &cat_status) != 0) {
		buf_puts(out, "{\"ok\":false,\"registry\":");
		buf_json_str(out, base);
		buf_printf(out, ",\"error\":\"failed to fetch catalog (HTTP %ld)\",\"projects\":[]}\n", cat_status);
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	cat_pkg pkgs[256];
	size_t pkg_count = parse_catalog_pkgs((const char *)cat_raw, pkgs, sizeof(pkgs) / sizeof(pkgs[0]));
	free(cat_raw);

	char custom_roots[32][512];
	size_t root_count = 0;
	const char *roots_arr = j_find_key_obj(args, "roots");
	if (roots_arr && *roots_arr == '[') {
		const char *cur = NULL, *elem = NULL;
		while (root_count < 32 && j_iter_arr(roots_arr, &cur, &elem)) {
			if (*elem != '"') continue;
			elem++;
			size_t o = 0;
			while (*elem && *elem != '"' && o + 1 < sizeof(custom_roots[0])) {
				custom_roots[root_count][o++] = *elem++;
			}
			custom_roots[root_count][o] = '\0';
			if (o > 0) root_count++;
		}
	}

	static const char *const DEP_SECTIONS[] = {"dependencies", "devDependencies", "optionalDependencies",
	                                           "peerDependencies"};
	size_t total_roots = root_count > 0 ? root_count
	                                    : sizeof(DEFAULT_CONSUMER_ROOTS) / sizeof(DEFAULT_CONSUMER_ROOTS[0]);
	size_t total_updates = 0;

	hw_buf projects_json;
	hw_buf_init(&projects_json);
	buf_puts(&projects_json, "[");

	for (size_t ri = 0; ri < total_roots; ri++) {
		char root_buf[512];
		const char *root_dir =
		    root_count > 0 ? custom_roots[ri]
		                   : resolve_consumer_root(DEFAULT_CONSUMER_ROOTS[ri], root_buf, sizeof(root_buf));
		if (ri > 0) buf_puts(&projects_json, ",");
		char pkg_path[768];
		snprintf(pkg_path, sizeof(pkg_path), "%.750s/package.json", root_dir);
		char *raw_pkg = read_file_text(pkg_path);
		if (!raw_pkg) {
			buf_puts(&projects_json, "{\"root\":");
			buf_json_str(&projects_json, root_dir);
			buf_puts(&projects_json, ",\"exists\":false,\"updates\":[]}");
			continue;
		}

		char proj_name[256] = "";
		(void)j_get_str_obj(raw_pkg, "name", proj_name, sizeof(proj_name));
		hw_buf updates_json;
		hw_buf_init(&updates_json);
		buf_puts(&updates_json, "[");
		int u_count = 0;
		hw_buf doc_buf;
		hw_buf_init(&doc_buf);
		(void)hw_buf_append(&doc_buf, raw_pkg, strlen(raw_pkg) + 1);
		int modified = 0;

		for (size_t si = 0; si < sizeof(DEP_SECTIONS) / sizeof(DEP_SECTIONS[0]); si++) {
			const char *sec_name = DEP_SECTIONS[si];
			const char *sec_obj = j_find_key_obj(raw_pkg, sec_name);
			if (!sec_obj || *sec_obj != '{') continue;
			const char *p = sec_obj + 1;
			for (;;) {
				p = j_ws(p);
				if (!*p || *p == '}') break;
				if (*p == ',') {
					p++;
					continue;
				}
				if (*p != '"') break;
				char dep_name[256] = "";
				const char *ks = p + 1;
				const char *ke = j_skip_val(p);
				size_t klen = (ke > ks && *(ke - 1) == '"') ? (size_t)(ke - 1 - ks) : 0;
				if (klen >= sizeof(dep_name)) klen = sizeof(dep_name) - 1;
				memcpy(dep_name, ks, klen);
				dep_name[klen] = '\0';
				p = j_ws(ke);
				if (*p != ':') break;
				const char *val = j_ws(p + 1);
				char cur_spec[128] = "";
				if (*val == '"') {
					const char *vs = val + 1;
					const char *ve = j_skip_val(val);
					size_t vlen = (ve > vs && *(ve - 1) == '"') ? (size_t)(ve - 1 - vs) : 0;
					if (vlen >= sizeof(cur_spec)) vlen = sizeof(cur_spec) - 1;
					memcpy(cur_spec, vs, vlen);
					cur_spec[vlen] = '\0';
				}
				p = j_skip_val(val);

				const cat_pkg *entry = find_cat_pkg(pkgs, pkg_count, dep_name);
				if (!entry) continue;
				const char *target = (strcmp(channel, "nightly") == 0)
				                         ? (entry->nightly[0] ? entry->nightly : entry->latest)
				                         : (entry->latest[0] ? entry->latest : entry->nightly);
				if (!target || !target[0]) continue;
				if (strcmp(strip_ver_prefix(cur_spec), target) == 0) continue;

				if (u_count++ > 0) buf_puts(&updates_json, ",");
				buf_puts(&updates_json, "{\"section\":");
				buf_json_str(&updates_json, sec_name);
				buf_puts(&updates_json, ",\"package\":");
				buf_json_str(&updates_json, dep_name);
				buf_puts(&updates_json, ",\"from\":");
				buf_json_str(&updates_json, cur_spec);
				buf_puts(&updates_json, ",\"to\":");
				buf_json_str(&updates_json, target);
				buf_printf(&updates_json, ",\"applied\":%s}", should_write ? "true" : "false");
				total_updates++;

				if (should_write && replace_dep_spec(&doc_buf, dep_name, cur_spec, target)) {
					modified = 1;
				}
			}
		}
		buf_puts(&updates_json, "]");
		(void)hw_buf_append_u8(&updates_json, '\0');

		if (should_write && modified) {
			FILE *wf = fopen(pkg_path, "w");
			if (wf) {
				const char *d = (const char *)hw_buf_head(&doc_buf);
				if (d) fputs(d, wf);
				fclose(wf);
			}
		}
		hw_buf_free(&doc_buf);
		free(raw_pkg);

		buf_puts(&projects_json, "{\"root\":");
		buf_json_str(&projects_json, root_dir);
		buf_puts(&projects_json, ",\"name\":");
		buf_json_str(&projects_json, proj_name);
		buf_puts(&projects_json, ",\"exists\":true,\"updates\":");
		buf_puts(&projects_json, (const char *)hw_buf_head(&updates_json));
		buf_puts(&projects_json, "}");
		hw_buf_free(&updates_json);
	}
	buf_puts(&projects_json, "]");
	(void)hw_buf_append_u8(&projects_json, '\0');

	buf_puts(out, "{\"ok\":true,\"registry\":");
	buf_json_str(out, base);
	buf_puts(out, ",\"channel\":");
	buf_json_str(out, channel);
	buf_printf(out, ",\"dryRun\":%s,\"totalUpdates\":%zu,\"projects\":", dry_run ? "true" : "false", total_updates);
	buf_puts(out, (const char *)hw_buf_head(&projects_json));
	buf_puts(out, "}\n");
	(void)hw_buf_append_u8(out, '\0');
	hw_buf_free(&projects_json);
	return 0;
}

// ---- hw_pm_list ------------------------------------------------------------------------------

int hw_ops_pm_list(const char *args_json, hw_buf *out, int *is_error) {
	if (!out) return -1;
	if (is_error) *is_error = 0;
	long t0 = npm_now_ms();
	const char *args = (args_json && args_json[0]) ? args_json : "{}";

	char reg_raw[256] = "";
	(void)j_get_str_obj(args, "registry", reg_raw, sizeof(reg_raw));
	char base[384];
	resolve_reg_url(reg_raw, HW_NPM_DEFAULT_PM_REG, base, sizeof(base));

	uint8_t *cat_raw = NULL;
	size_t cat_len = 0;
	long cat_status = 0;
	if (fetch_catalog_json(base, &cat_raw, &cat_len, &cat_status) != 0) {
		long dur_ms = npm_now_ms() - t0;
		buf_puts(out, "{\"ok\":false,\"engine\":\"c11\",\"registry\":");
		buf_json_str(out, base);
		buf_printf(out, ",\"durationMs\":%ld,\"error\":\"failed to fetch catalog (HTTP %ld)\"}\n",
		           dur_ms < 0 ? 0 : dur_ms, cat_status);
		(void)hw_buf_append_u8(out, '\0');
		if (is_error) *is_error = 1;
		return -1;
	}

	char deployed_at[64] = "";
	(void)j_get_str_obj((const char *)cat_raw, "deployedAt", deployed_at, sizeof(deployed_at));
	cat_pkg pkgs[256];
	size_t pkg_count = parse_catalog_pkgs((const char *)cat_raw, pkgs, sizeof(pkgs) / sizeof(pkgs[0]));
	unsigned long long total_size = 0;
	hw_buf tbl;
	hw_buf_init(&tbl);
	buf_printf(&tbl, "%-32s %-18s %-18s %10s\n", "PACKAGE", "LATEST", "NIGHTLY", "SIZE");
	for (size_t i = 0; i < pkg_count; i++) {
		total_size += pkgs[i].size_bytes;
		buf_printf(&tbl, "%-32s %-18s %-18s %10llu\n", pkgs[i].name, pkgs[i].latest[0] ? pkgs[i].latest : "-",
		           pkgs[i].nightly[0] ? pkgs[i].nightly : "-", pkgs[i].size_bytes);
	}
	(void)hw_buf_append_u8(&tbl, '\0');

	const char *pkgs_raw = j_find_key_obj((const char *)cat_raw, "packages");
	size_t pkgs_raw_len = 2;
	const char *pkgs_slice = "[]";
	if (pkgs_raw && *pkgs_raw == '[') {
		const char *pkgs_end = j_skip_val(pkgs_raw);
		pkgs_slice = pkgs_raw;
		pkgs_raw_len = (size_t)(pkgs_end - pkgs_raw);
	}

	long dur_ms = npm_now_ms() - t0;
	buf_puts(out, "{\"ok\":true,\"engine\":\"c11\",\"registry\":");
	buf_json_str(out, base);
	buf_puts(out, ",\"deployedAt\":");
	buf_json_str(out, deployed_at);
	buf_printf(out, ",\"totalPackages\":%zu,\"totalSize\":%llu,\"durationMs\":%ld,\"packages\":", pkg_count, total_size,
	           dur_ms < 0 ? 0 : dur_ms);
	(void)hw_buf_append(out, pkgs_slice, pkgs_raw_len);
	buf_puts(out, ",\"table\":");
	buf_json_str(out, (const char *)hw_buf_head(&tbl));
	buf_puts(out, "}\n");
	(void)hw_buf_append_u8(out, '\0');

	hw_buf_free(&tbl);
	free(cat_raw);
	return 0;
}

// ---- Registration contract -------------------------------------------------------------------

static const char *const HW_OPS_NPM_SCHEMAS[] = {
    "{\"name\":\"hw_npm_login\",\"description\":\"Sign in to registry.npmjs.org or pm.eli.gift (token verify, CouchDB user/pass+OTP, or /-/v1/login web flow) and persist credentials to ~/.npmrc (0600).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"registry\":{\"type\":\"string\",\"description\":\"Registry URL or alias ('pm', 'npmjs'; default https://registry.npmjs.org).\"},\"token\":{\"type\":\"string\",\"description\":\"Existing automation/granular token to verify and save to ~/.npmrc.\"},\"username\":{\"type\":\"string\",\"description\":\"Registry username for CouchDB login.\"},\"password\":{\"type\":\"string\",\"description\":\"Registry password for CouchDB login.\"},\"otp\":{\"type\":\"string\",\"description\":\"Optional 2FA OTP sent via npm-otp header.\"},\"persist\":{\"type\":\"boolean\",\"description\":\"Write verified token to ~/.npmrc (default true).\"}}}}",
    "{\"name\":\"hw_npm_sync\",\"description\":\"Scan consumer repos for dependencies published in the holyWisp npm registry and report or apply updates.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"registry\":{\"type\":\"string\",\"description\":\"Registry URL (default https://pm.eli.gift).\"},\"channel\":{\"type\":\"string\",\"enum\":[\"latest\",\"nightly\"],\"description\":\"Target dist-tag channel (default latest).\"},\"roots\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Optional override list of consumer repo paths.\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Preview updates without modifying package.json (default true).\"},\"apply\":{\"type\":\"boolean\",\"description\":\"Write updates when dryRun is false (default false).\"}}}}",
    "{\"name\":\"hw_pm_list\",\"description\":\"List packages on https://pm.eli.gift/ with version, tarball size, visibility, site deployedAt, and per-package last-deployed timestamp/age (prefers native C11 `holywisp pm list`).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"registry\":{\"type\":\"string\",\"description\":\"Registry URL (default https://pm.eli.gift).\"}}}}",
};

const char *const *hw_ops_npm_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(HW_OPS_NPM_SCHEMAS) / sizeof(HW_OPS_NPM_SCHEMAS[0]);
	return HW_OPS_NPM_SCHEMAS;
}

int hw_ops_npm_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(HW_OPS_NPM_SCHEMAS) / sizeof(HW_OPS_NPM_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		if (add_tool(HW_OPS_NPM_SCHEMAS[i], ud) != 0) return -1;
	}
	return 0;
}

int hw_ops_npm_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name) return -1;
	if (strcmp(tool_name, "hw_npm_login") == 0) return hw_ops_npm_login(args_json, out, is_error);
	if (strcmp(tool_name, "hw_npm_sync") == 0) return hw_ops_npm_sync(args_json, out, is_error);
	if (strcmp(tool_name, "hw_pm_list") == 0) return hw_ops_pm_list(args_json, out, is_error);
	return -2;
}
