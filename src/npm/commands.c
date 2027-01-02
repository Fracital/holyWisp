/*
 * src/npm/commands.c - Unified zero-Node.js holywisp CLI commands:
 *   install, add, remove, ci, run, pack, publish, pkg, audit, update, self-update.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "holywisp/base64.h"
#include "holywisp/npm_core.h"
#include "holywisp/sha1.h"
#include "holywisp/sha256.h"
#include "holywisp/sha512.h"

#include "cold_copy.h"
#include "term_ui.h"
#include "workspace.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

extern int hw_hnpm_pm_publish_static(const char *name, const char *ver, const char *tag, int is_public,
                                     const uint8_t *tgz, size_t tgz_len, const char *sri, const char *sha1_hex,
                                     int dry_run);
int hw_hnpm_rewrite_pkg_json_version(const char *json, size_t len, const char *new_ver, uint8_t **out, size_t *out_len);

#define HW_NPM_DEFAULT_REGISTRY  "https://pm.eli.gift/"
#define HW_NPM_UPSTREAM_REGISTRY "https://registry.npmjs.org/"

/* Forward declarations matching sibling src/npm modules. */
typedef struct {
	char www_authenticate[256];
	char npm_notice[256];
	int otp_required;
} hw_hnpm_http_meta;

typedef struct {
	char registry[256];
	char auth_type[16]; /* "none", "bearer", "basic", "oidc" */
	char token[512];
	char header_value[600];
	int always_auth;
	char source[128];
} hw_hnpm_auth;

#define HNLK_FLAG_DEV           1u
#define HNLK_FLAG_OPTIONAL      2u
#define HNLK_FLAG_PEER          4u
#define HNLK_FLAG_HAS_SCRIPT    8u
#define HNLK_FLAG_PLATFORM_SKIP 16u
#define HNLK_FLAG_LINK          32u

static int hnpm_mkdir_p(const char *path);
static int hnpm_rm_rf(const char *path);
static void hnpm_link_pkg_bins(const char *pkg_dir, const char *pkg_name, const char *bin_dir, const char *ver_json,
                               char *summary, size_t summary_cap, int *replaced_out, char *verify_err,
                               size_t verify_err_cap);

typedef struct {
	char *path;
	char *name;
	char *version;
	char *resolved;
	char *integrity;
	uint32_t flags;
} hw_hnpm_lock_entry;

typedef struct {
	uint8_t lock_sha256[HW_SHA256_LEN];
	uint8_t pkg_sha256[HW_SHA256_LEN];
	char *root_name;
	char *root_version;
	uint32_t lockfile_version;
	hw_hnpm_lock_entry *entries;
	size_t count;
	size_t cap;
} hw_hnpm_lock;

extern void hw_hnpm_lock_free(hw_hnpm_lock *lk);
extern int hw_hnpm_lock_load_cached(const char *lock_path, const char *pkg_path, const char *bin_path,
                                    hw_hnpm_lock *out, int *out_cache_hit);
extern int hw_hnpm_lock_write_v3(const char *lock_path, const hw_hnpm_lock *lk);
extern int hw_hnpm_resolve_github_spec(const char *spec, char *out_url, size_t out_cap);
int hw_hnpm_buf_append(char **buf, size_t *len, size_t *cap, const char *data, size_t n);
int hw_hnpm_update_pkg_json(const char *pkg_name, const char *ver, int is_dev);
extern int hw_hnpm_normalize_registry_url(const char *raw, char *out, size_t out_cap);
extern int hw_hnpm_registry_host_key(const char *registry, char *out, size_t out_cap);
extern int hw_hnpm_build_packument_url(const char *registry, const char *pkg_name, char *out_url, size_t out_cap);
extern int hw_hnpm_parse_pkg_spec(const char *spec, const char *default_registry, char *out_name, size_t name_cap,
                                  char *out_version, size_t version_cap, char *out_registry, size_t reg_cap,
                                  int *out_explicit_reg);
extern int hw_hnpm_build_search_url(const char *registry, const char *query, char *out_url, size_t out_cap);
extern int hw_hnpm_http_request_ex(const char *method, const char *url, const char *content_type, const char *accept,
                                   const char *auth_header, const char *otp, const uint8_t *body, size_t body_len,
                                   uint8_t **out_body, size_t *out_len, long *out_status, hw_hnpm_http_meta *out_meta);
extern int hw_hnpm_http_get_accept(const char *url, const char *accept, const char *bearer, uint8_t **out_body,
                                   size_t *out_len, long *out_status);
extern int hw_hnpm_http_put_json(const char *url, const char *bearer, const uint8_t *body, size_t body_len,
                                 uint8_t **out_resp, size_t *out_resp_len, long *out_status);
extern int hw_hnpm_fetch_packument_catalog_first(const char *pkg_name, const char *bearer, uint8_t **out_body,
                                                 size_t *out_len, long *out_status, int *out_from_catalog);
extern int hw_hnpm_cas_root(char *out, size_t out_cap);
extern int hw_hnpm_extract_tar_gz(const uint8_t *gz, size_t gz_len, const char *dest_dir, int readonly_mode);
extern int hw_hnpm_self_update_cli(int argc, char **argv);
extern int hw_hnpm_self_install_cli(int argc, char **argv);
static int cmd_add_remove_update(int argc, char **argv);
extern int hw_hnpm_pm_build_cli(int argc, char **argv);
extern int hw_hnpm_pm_verify_cli(int argc, char **argv);
extern int hw_hnpm_pm_deploy_cli(int argc, char **argv);
extern int hw_hnpm_cf_cli(int argc, char **argv);
extern int hw_hnpm_parse_allowlist(const char *csv, char **out_items, size_t max_items, size_t *out_count);

int hw_hnpm_resolve_auth(const char *registry, const char *pkg_name, hw_hnpm_auth *out);
int hw_hnpm_load_token_for_registry(const char *registry, char *out, size_t out_cap);
int hw_hnpm_load_token(char *out, size_t out_cap);
int hw_hnpm_write_npmrc_auth(const char *registry, const char *token);
int hw_hnpm_remove_npmrc_auth(const char *registry);
int hw_hnpm_format_publish_json(const char *registry, const char *name, const char *ver, const char *tag, int is_public,
                                const char *sri, const char *sha1_hex, const char *tree_hex, const char *extra_json,
                                size_t extra_len, const char *b64, size_t b64_len, size_t tgz_len, int for_npmjs,
                                char **out_body, size_t *out_len);
int hw_hnpm_format_audit_table(const char *jsonl, size_t len, FILE *out);
int hw_hnpm_format_pm_list(const char *catalog_json, size_t len, const hw_tui_ctx *ctx, time_t now);
int hw_hnpm_format_pm_info(const char *packument_json, size_t len, const char *registry, const hw_tui_ctx *ctx,
                           time_t now);
int hw_hnpm_format_pm_search(const char *json, size_t len, const char *query, const hw_tui_ctx *ctx, time_t now);
int hw_hnpm_format_pm_status(const char *catalog_json, size_t len, const char *registry, int has_token,
                             const char *cas_dir, long latency_ms, long http_status, const hw_tui_ctx *ctx, time_t now);
int hw_hnpm_resolve_packument_version(const char *packument_json, const char *requested_version, char *out_resolved,
                                      size_t out_resolved_cap, char **out_ver_json, size_t *out_ver_json_len);
int hw_hnpm_format_help(const hw_tui_ctx *ctx, int pm_only);
int hw_hnpm_resolve_packument_version(const char *packument_json, const char *requested_version, char *out_resolved,
                                      size_t out_resolved_cap, char **out_ver_json, size_t *out_ver_json_len);
void hw_hnpm_notify_lil_xan(const char *event, const char *detail);
int hw_hnpm_dispatch(int argc, char **argv);

/* Fire-and-forget edge event ping to lil xan (cc2d7e88-3b3b-467b-84ff-d5587c44944c). */
void hw_hnpm_notify_lil_xan(const char *event, const char *detail) {
	const char *dis = getenv("HW_DISABLE_EVENT_NOTIFY");
	if (dis && strcmp(dis, "1") == 0) return;
	static const char *const BIN = "/home/dev/.local/share/fuck/agy-agents";
	if (access(BIN, X_OK) != 0) return;
	const char *target = getenv("HW_LIL_XAN_AGENT");
	if (!target || !target[0]) target = "cc2d7e88-3b3b-467b-84ff-d5587c44944c";
	char msg[512];
	snprintf(msg, sizeof(msg), "[holywisp-edge-event] %s: %s - please text master on Signal.", event ? event : "event",
	         detail ? detail : "completed");
	pid_t pid = fork();
	if (pid < 0) return;
	if (pid == 0) {
		pid_t grand = fork();
		if (grand < 0) _exit(127);
		if (grand > 0) _exit(0);
		(void)setsid();
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > 2) close(devnull);
		}
		char bin_m[] = "/home/dev/.local/share/fuck/agy-agents";
		char send_m[] = "send";
		char target_m[128];
		snprintf(target_m, sizeof(target_m), "%s", target);
		char *const argv_m[] = {bin_m, send_m, target_m, msg, NULL};
		execv(BIN, argv_m);
		_exit(127);
	}
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
}

static int extract_json_str(const char *obj, const char *key, char *out, size_t out_cap) {
	if (!obj || !key || !out || out_cap == 0) return -1;
	out[0] = '\0';
	char needle[128];
	size_t klen = strlen(key);
	if (klen + 3 > sizeof(needle)) return -1;
	needle[0] = '"';
	memcpy(needle + 1, key, klen);
	needle[1 + klen] = '"';
	needle[2 + klen] = '\0';

	const char *p = strstr(obj, needle);
	if (!p) return -1;
	p += klen + 2;
	while (*p == ' ' || *p == '\t') p++;
	if (*p != ':') return -1;
	p++;
	while (*p == ' ' || *p == '\t') p++;
	if (*p != '"') return -1;
	p++;

	size_t i = 0;
	while (*p && *p != '"') {
		char c = *p++;
		if (c == '\\' && *p) {
			char e = *p++;
			if (e == 'n')
				c = ' ';
			else if (e == 'r')
				c = ' ';
			else if (e == 't')
				c = ' ';
			else
				c = e;
		}
		if (i + 1 < out_cap) out[i++] = c;
	}
	out[i] = '\0';
	return 0;
}

/* Format audit.jsonl lines into an ASCII table surfacing user:device labels
 * (e.g. vida:devbox, vida:desktop, vida:phone, vida:laptop, snoot:mac). */
int hw_hnpm_format_audit_table(const char *jsonl, size_t len, FILE *out) {
	if (!jsonl || !out) return -1;
	fprintf(out, "%-20s  %-16s  %-10s  %-28s  %s\n", "TIMESTAMP", "USER:DEVICE", "ACTION", "PACKAGE", "KEY_ID");
	fprintf(out, "%-20s  %-16s  %-10s  %-28s  %s\n", "--------------------", "----------------", "----------",
	        "----------------------------", "------------");

	size_t rows = 0;
	const char *p = jsonl;
	const char *end = jsonl + len;
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		size_t lsz = nl ? (size_t)(nl - p) : (size_t)(end - p);
		if (lsz > 0) {
			char *line = malloc(lsz + 1);
			if (!line) return -1;
			memcpy(line, p, lsz);
			line[lsz] = '\0';

			char ts[64] = "-", user[64] = "", device[64] = "", user_dev[132] = "-";
			char action[32] = "-", pkg[196] = "-", ver[64] = "", key_id[64] = "-";
			(void)extract_json_str(line, "ts", ts, sizeof(ts));
			if (ts[0] == '\0' || strcmp(ts, "-") == 0) (void)extract_json_str(line, "time", ts, sizeof(ts));
			(void)extract_json_str(line, "user_device", user_dev, sizeof(user_dev));
			if (user_dev[0] == '\0' || strcmp(user_dev, "-") == 0) {
				(void)extract_json_str(line, "user", user, sizeof(user));
				(void)extract_json_str(line, "device", device, sizeof(device));
				if (user[0] && device[0]) {
					snprintf(user_dev, sizeof(user_dev), "%s:%s", user, device);
				} else if (user[0]) {
					snprintf(user_dev, sizeof(user_dev), "%s", user);
				} else if (device[0]) {
					snprintf(user_dev, sizeof(user_dev), "%s", device);
				}
			}
			(void)extract_json_str(line, "action", action, sizeof(action));
			(void)extract_json_str(line, "pkg", pkg, sizeof(pkg));
			if (pkg[0] == '\0' || strcmp(pkg, "-") == 0) (void)extract_json_str(line, "package", pkg, sizeof(pkg));
			(void)extract_json_str(line, "ver", ver, sizeof(ver));
			if (ver[0]) {
				size_t plen = strlen(pkg);
				if (plen + 1 < sizeof(pkg)) {
					snprintf(pkg + plen, sizeof(pkg) - plen, "@%s", ver);
				}
			}
			(void)extract_json_str(line, "key_id", key_id, sizeof(key_id));

			if (line[0] == '{') {
				fprintf(out, "%-20.20s  %-16.16s  %-10.10s  %-28.28s  %.24s\n", ts[0] ? ts : "-",
				        user_dev[0] ? user_dev : "-", action[0] ? action : "-", pkg[0] ? pkg : "-",
				        key_id[0] ? key_id : "-");
				rows++;
			}
			free(line);
		}
		if (!nl) break;
		p = nl + 1;
	}
	fprintf(out, "(%zu audit entries)\n", rows);
	return 0;
}

static int npmrc_eq_ci(const char *a, const char *b) {
	while (*a && *b) {
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

static int npmrc_starts_ci(const char *s, const char *prefix) {
	while (*prefix) {
		if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return 0;
		s++;
		prefix++;
	}
	return 1;
}

static void npmrc_trim(char *s) {
	size_t len = strlen(s);
	while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
		s[--len] = '\0';
	}
	size_t lead = 0;
	while (s[lead] == ' ' || s[lead] == '\t') lead++;
	if (lead > 0) memmove(s, s + lead, len - lead + 1);
}

static void npmrc_expand_val(const char *raw, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return;
	out[0] = '\0';
	char tmp[1024];
	snprintf(tmp, sizeof(tmp), "%s", raw ? raw : "");
	npmrc_trim(tmp);
	size_t tlen = strlen(tmp);
	if (tlen >= 2 && ((tmp[0] == '"' && tmp[tlen - 1] == '"') || (tmp[0] == '\'' && tmp[tlen - 1] == '\''))) {
		tmp[tlen - 1] = '\0';
		memmove(tmp, tmp + 1, tlen - 1);
	}
	size_t o = 0;
	const char *p = tmp;
	while (*p && o + 1 < out_cap) {
		if (p[0] == '$' && p[1] == '{') {
			const char *end = strchr(p + 2, '}');
			if (end && end > p + 2 && (size_t)(end - (p + 2)) < 128) {
				char var[128];
				size_t vlen = (size_t)(end - (p + 2));
				memcpy(var, p + 2, vlen);
				var[vlen] = '\0';
				const char *val = getenv(var);
				if (val) {
					size_t l = strlen(val);
					if (o + l >= out_cap) l = out_cap - 1 - o;
					memcpy(out + o, val, l);
					o += l;
				}
				p = end + 1;
				continue;
			}
		}
		out[o++] = *p++;
	}
	out[o] = '\0';
}

typedef struct {
	char auth_token[512];
	char auth[512];
	char username[256];
	char password_b64[512];
	int always_auth;
} npmrc_auth_entry;

static int npmrc_b64_decode_simple(const char *in, char *out, size_t out_cap) {
	static const int8_t tbl[256] = {
	    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
	    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 62, -1, -1, -1, 63, 52, 53, 54, 55,
	    56, 57, 58, 59, 60, 61, -1, -1, -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12,
	    13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, -1, -1, -1, -1, -1, -1, 26, 27, 28, 29, 30, 31, 32,
	    33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, -1, -1, -1, -1, -1,
	};
	size_t o = 0;
	unsigned int buf = 0;
	int bits = 0;
	for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
		if (*p == '=' || *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') continue;
		if (*p >= 128 || tbl[*p] < 0) return -1;
		buf = (buf << 6) | (unsigned int)tbl[*p];
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (o + 1 >= out_cap) return -1;
			out[o++] = (char)((buf >> bits) & 0xffu);
		}
	}
	out[o] = '\0';
	return 0;
}

/* Copy src into dst only when it fits without truncation; rejects overlong keys or credentials. */
static int copy_str_fit(char *dst, size_t dst_cap, const char *src) {
	if (!dst || dst_cap == 0 || !src) return -1;
	size_t len = strlen(src);
	if (len >= dst_cap) return -1;
	memcpy(dst, src, len + 1);
	return 0;
}

static int npmrc_entry_to_auth(const npmrc_auth_entry *e, const char *registry, const char *source, hw_hnpm_auth *out) {
	if (e->auth_token[0]) {
		snprintf(out->registry, sizeof(out->registry), "%s", registry);
		snprintf(out->auth_type, sizeof(out->auth_type), "bearer");
		snprintf(out->token, sizeof(out->token), "%s", e->auth_token);
		snprintf(out->header_value, sizeof(out->header_value), "Bearer %s", e->auth_token);
		out->always_auth = e->always_auth;
		snprintf(out->source, sizeof(out->source), "%s", source);
		return 0;
	}
	if (e->auth[0]) {
		snprintf(out->registry, sizeof(out->registry), "%s", registry);
		snprintf(out->auth_type, sizeof(out->auth_type), "basic");
		snprintf(out->token, sizeof(out->token), "%s", e->auth);
		snprintf(out->header_value, sizeof(out->header_value), "Basic %s", e->auth);
		out->always_auth = e->always_auth;
		snprintf(out->source, sizeof(out->source), "%s", source);
		return 0;
	}
	if (e->username[0] && e->password_b64[0]) {
		char pass[512] = "";
		if (npmrc_b64_decode_simple(e->password_b64, pass, sizeof(pass)) == 0) {
			char cred[800];
			int cn = snprintf(cred, sizeof(cred), "%s:%s", e->username, pass);
			if (cn > 0 && (size_t)cn < sizeof(cred)) {
				char enc[1200];
				hw_base64_encode((const uint8_t *)cred, (size_t)cn, enc, sizeof(enc));
				size_t enc_len = strlen(enc);
				if (enc_len >= sizeof(out->token) || enc_len + 6 >= sizeof(out->header_value)) {
					return -1;
				}
				snprintf(out->registry, sizeof(out->registry), "%s", registry);
				snprintf(out->auth_type, sizeof(out->auth_type), "basic");
				memcpy(out->token, enc, enc_len + 1);
				memcpy(out->header_value, "Basic ", 6);
				memcpy(out->header_value + 6, enc, enc_len + 1);
				out->always_auth = e->always_auth;
				snprintf(out->source, sizeof(out->source), "%s", source);
				return 0;
			}
		}
	}
	return -1;
}

static void npmrc_scan_file(const char *path, const char *target_host_key, const char *scope_key, char *out_scoped_reg,
                            size_t scoped_reg_cap, npmrc_auth_entry *host_e, npmrc_auth_entry *bare_e) {
	FILE *f = fopen(path, "r");
	if (!f) return;
	char line[2048];
	while (fgets(line, sizeof(line), f)) {
		npmrc_trim(line);
		if (!line[0] || line[0] == '#' || line[0] == ';') continue;
		char *eq = strchr(line, '=');
		if (!eq) continue;
		*eq = '\0';
		char key[512];
		if (copy_str_fit(key, sizeof(key), line) != 0) continue;
		npmrc_trim(key);
		char val[1024];
		npmrc_expand_val(eq + 1, val, sizeof(val));

		if (key[0] == '/' && key[1] == '/') {
			char *colon = strchr(key, ':');
			if (!colon) continue;
			*colon = '\0';
			char hkey[300];
			if (copy_str_fit(hkey, sizeof(hkey), key) != 0) continue;
			npmrc_trim(hkey);
			size_t hlen = strlen(hkey);
			if (hlen > 0 && hkey[hlen - 1] != '/' && hlen + 2 < sizeof(hkey)) {
				hkey[hlen] = '/';
				hkey[hlen + 1] = '\0';
			}
			char field[128];
			if (copy_str_fit(field, sizeof(field), colon + 1) != 0) continue;
			npmrc_trim(field);
			if (target_host_key && npmrc_eq_ci(hkey, target_host_key)) {
				if (strcmp(field, "_authToken") == 0 && val[0]) {
					(void)copy_str_fit(host_e->auth_token, sizeof(host_e->auth_token), val);
				} else if (strcmp(field, "_auth") == 0 && val[0]) {
					(void)copy_str_fit(host_e->auth, sizeof(host_e->auth), val);
				} else if (strcmp(field, "username") == 0 && val[0]) {
					(void)copy_str_fit(host_e->username, sizeof(host_e->username), val);
				} else if (strcmp(field, "_password") == 0 && val[0]) {
					(void)copy_str_fit(host_e->password_b64, sizeof(host_e->password_b64), val);
				} else if (strcmp(field, "always-auth") == 0) {
					host_e->always_auth = npmrc_eq_ci(val, "true");
				}
			}
			continue;
		}
		if (scope_key && out_scoped_reg && !out_scoped_reg[0] && key[0] == '@' && npmrc_eq_ci(key, scope_key) &&
		    val[0]) {
			(void)hw_hnpm_normalize_registry_url(val, out_scoped_reg, scoped_reg_cap);
			continue;
		}
		if (strcmp(key, "_authToken") == 0 && val[0] && !bare_e->auth_token[0]) {
			(void)copy_str_fit(bare_e->auth_token, sizeof(bare_e->auth_token), val);
		} else if (strcmp(key, "token") == 0 && val[0] && !bare_e->auth_token[0]) {
			(void)copy_str_fit(bare_e->auth_token, sizeof(bare_e->auth_token), val);
		} else if (strcmp(key, "_auth") == 0 && val[0] && !bare_e->auth[0]) {
			(void)copy_str_fit(bare_e->auth, sizeof(bare_e->auth), val);
		} else if (strcmp(key, "username") == 0 && val[0] && !bare_e->username[0]) {
			(void)copy_str_fit(bare_e->username, sizeof(bare_e->username), val);
		} else if (strcmp(key, "_password") == 0 && val[0] && !bare_e->password_b64[0]) {
			(void)copy_str_fit(bare_e->password_b64, sizeof(bare_e->password_b64), val);
		} else if (strcmp(key, "always-auth") == 0) {
			bare_e->always_auth = npmrc_eq_ci(val, "true");
		}
	}
	fclose(f);
}

static int npmrc_userconfig_path(char *out, size_t out_cap) {
	const char *env = getenv("NPM_CONFIG_USERCONFIG");
	if (!env || !env[0]) env = getenv("npm_config_userconfig");
	if (env && env[0]) {
		return (snprintf(out, out_cap, "%s", env) < (int)out_cap) ? 0 : -1;
	}
	const char *home = getenv("HOME");
	if (!home || !home[0]) return -1;
	return (snprintf(out, out_cap, "%s/.npmrc", home) < (int)out_cap) ? 0 : -1;
}

/*
 * Resolve auth for a specific registry without leaking tokens across hosts.
 * Order:
 *   1. Registry-specific env var (HW_NPM_TOKEN for pm.eli.gift/custom; NPM_TOKEN /
 *      NODE_AUTH_TOKEN / OIDC for registry.npmjs.org).
 *   2. Exact //<host>/ host-scoped entry in ./.npmrc, $NPM_CONFIG_USERCONFIG (or
 *      ~/.npmrc), then ~/.hnpmrc.
 *   3. Bare fallback in ./.npmrc or userconfig (and ~/.hnpmrc only for non-npmjs).
 */
int hw_hnpm_resolve_auth(const char *registry, const char *pkg_name, hw_hnpm_auth *out) {
	if (!out) return -1;
	memset(out, 0, sizeof(*out));
	snprintf(out->auth_type, sizeof(out->auth_type), "none");

	char scope_key[128] = "";
	if (pkg_name && pkg_name[0] == '@') {
		const char *slash = strchr(pkg_name, '/');
		if (slash && slash > pkg_name + 1 && (size_t)(slash - pkg_name) < 110) {
			snprintf(scope_key, sizeof(scope_key), "%.*s:registry", (int)(slash - pkg_name), pkg_name);
		}
	}

	char user_rc[512] = "";
	int has_user_rc = (npmrc_userconfig_path(user_rc, sizeof(user_rc)) == 0);
	char hnpm_rc[512] = "";
	const char *home = getenv("HOME");
	int has_hnpm_rc = (home && home[0] &&
	                   snprintf(hnpm_rc, sizeof(hnpm_rc), "%s/.hnpmrc", home) < (int)sizeof(hnpm_rc));

	char target_reg[256] = "";
	if (registry && registry[0]) {
		if (hw_hnpm_normalize_registry_url(registry, target_reg, sizeof(target_reg)) != 0) return -1;
	} else {
		/* When caller did not force a registry, allow @scope:registry= override. */
		char scoped_reg[256] = "";
		npmrc_auth_entry d1, d2;
		memset(&d1, 0, sizeof(d1));
		memset(&d2, 0, sizeof(d2));
		if (scope_key[0]) {
			npmrc_scan_file(".npmrc", NULL, scope_key, scoped_reg, sizeof(scoped_reg), &d1, &d2);
			if (!scoped_reg[0] && has_user_rc) {
				npmrc_scan_file(user_rc, NULL, scope_key, scoped_reg, sizeof(scoped_reg), &d1, &d2);
			}
			if (!scoped_reg[0] && has_hnpm_rc) {
				npmrc_scan_file(hnpm_rc, NULL, scope_key, scoped_reg, sizeof(scoped_reg), &d1, &d2);
			}
		}
		if (scoped_reg[0]) {
			snprintf(target_reg, sizeof(target_reg), "%s", scoped_reg);
		} else {
			if (hw_hnpm_normalize_registry_url(NULL, target_reg, sizeof(target_reg)) != 0) return -1;
		}
	}
	snprintf(out->registry, sizeof(out->registry), "%s", target_reg);

	char host_key[300] = "";
	if (hw_hnpm_registry_host_key(target_reg, host_key, sizeof(host_key)) != 0) return -1;
	int is_npmjs = npmrc_eq_ci(host_key, "//registry.npmjs.org/");

	/* 1. Registry-specific environment variables. */
	if (is_npmjs) {
		const char *nt = getenv("NPM_TOKEN");
		if (nt && nt[0]) {
			snprintf(out->auth_type, sizeof(out->auth_type), "bearer");
			snprintf(out->token, sizeof(out->token), "%s", nt);
			snprintf(out->header_value, sizeof(out->header_value), "Bearer %s", nt);
			snprintf(out->source, sizeof(out->source), "env:NPM_TOKEN");
			return 0;
		}
		const char *nat = getenv("NODE_AUTH_TOKEN");
		if (nat && nat[0]) {
			snprintf(out->auth_type, sizeof(out->auth_type), "bearer");
			snprintf(out->token, sizeof(out->token), "%s", nat);
			snprintf(out->header_value, sizeof(out->header_value), "Bearer %s", nat);
			snprintf(out->source, sizeof(out->source), "env:NODE_AUTH_TOKEN");
			return 0;
		}
		const char *oidc_url = getenv("ACTIONS_ID_TOKEN_REQUEST_URL");
		const char *oidc_tok = getenv("ACTIONS_ID_TOKEN_REQUEST_TOKEN");
		if (oidc_url && oidc_url[0] && oidc_tok && oidc_tok[0]) {
			snprintf(out->auth_type, sizeof(out->auth_type), "oidc");
			snprintf(out->source, sizeof(out->source), "oidc:github-actions");
			return 0;
		}
	} else {
		const char *hw = getenv("HW_NPM_TOKEN");
		if (hw && hw[0]) {
			snprintf(out->auth_type, sizeof(out->auth_type), "bearer");
			snprintf(out->token, sizeof(out->token), "%s", hw);
			snprintf(out->header_value, sizeof(out->header_value), "Bearer %s", hw);
			snprintf(out->source, sizeof(out->source), "env:HW_NPM_TOKEN");
			return 0;
		}
	}

	/* 2. Scan project .npmrc, userconfig, and ~/.hnpmrc (host-scoped entries first). */
	npmrc_auth_entry proj_h, proj_b, user_h, user_b, hnpm_h, hnpm_b;
	memset(&proj_h, 0, sizeof(proj_h));
	memset(&proj_b, 0, sizeof(proj_b));
	memset(&user_h, 0, sizeof(user_h));
	memset(&user_b, 0, sizeof(user_b));
	memset(&hnpm_h, 0, sizeof(hnpm_h));
	memset(&hnpm_b, 0, sizeof(hnpm_b));

	npmrc_scan_file(".npmrc", host_key, NULL, NULL, 0, &proj_h, &proj_b);
	if (has_user_rc) npmrc_scan_file(user_rc, host_key, NULL, NULL, 0, &user_h, &user_b);
	if (has_hnpm_rc) npmrc_scan_file(hnpm_rc, host_key, NULL, NULL, 0, &hnpm_h, &hnpm_b);

	/* out->source is 128 bytes (ABI-shared with tests); mark an overlong host_key with "...". */
	char hk_disp[112];
	size_t hk_len = strlen(host_key);
	if (hk_len < sizeof(hk_disp)) {
		memcpy(hk_disp, host_key, hk_len + 1);
	} else {
		memcpy(hk_disp, host_key, sizeof(hk_disp) - 4);
		memcpy(hk_disp + sizeof(hk_disp) - 4, "...", 4);
	}

	char src[128];
	snprintf(src, sizeof(src), ".npmrc:%s", hk_disp);
	if (npmrc_entry_to_auth(&proj_h, target_reg, src, out) == 0) return 0;
	snprintf(src, sizeof(src), "userconfig:%s", hk_disp);
	if (npmrc_entry_to_auth(&user_h, target_reg, src, out) == 0) return 0;
	snprintf(src, sizeof(src), "~/.hnpmrc:%s", hk_disp);
	if (npmrc_entry_to_auth(&hnpm_h, target_reg, src, out) == 0) return 0;

	/* 3. Bare fallbacks (never leak ~/.hnpmrc bare token to registry.npmjs.org). */
	if (npmrc_entry_to_auth(&proj_b, target_reg, ".npmrc:bare", out) == 0) return 0;
	if (npmrc_entry_to_auth(&user_b, target_reg, "userconfig:bare", out) == 0) return 0;
	if (!is_npmjs && npmrc_entry_to_auth(&hnpm_b, target_reg, "~/.hnpmrc:bare", out) == 0) return 0;

	return -1;
}

int hw_hnpm_load_token_for_registry(const char *registry, char *out, size_t out_cap) {
	if (!out || out_cap == 0) return -1;
	out[0] = '\0';
	hw_hnpm_auth auth;
	if (hw_hnpm_resolve_auth(registry, NULL, &auth) != 0 || !auth.token[0]) return -1;
	int n = snprintf(out, out_cap, "%s", auth.token);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

/* Read Bearer token for default registry (HW_NPM_REGISTRY or pm.eli.gift). */
int hw_hnpm_load_token(char *out, size_t out_cap) {
	return hw_hnpm_load_token_for_registry(NULL, out, out_cap);
}

/* Atomically upsert //<host>/:_authToken=<token> in $NPM_CONFIG_USERCONFIG or ~/.npmrc (0600). */
int hw_hnpm_write_npmrc_auth(const char *registry, const char *token) {
	if (!token || !token[0]) return -1;
	char host_key[300];
	if (hw_hnpm_registry_host_key(registry, host_key, sizeof(host_key)) != 0) return -1;
	char rc_path[512];
	if (npmrc_userconfig_path(rc_path, sizeof(rc_path)) != 0) return -1;

	char prefix[336];
	snprintf(prefix, sizeof(prefix), "%s:_authToken=", host_key);

	char clean_tok[512];
	size_t ti = 0;
	for (const char *p = token; *p && ti + 1 < sizeof(clean_tok); p++) {
		if (*p == '\r' || *p == '\n') continue;
		clean_tok[ti++] = *p;
	}
	clean_tok[ti] = '\0';
	if (ti == 0) return -1;

	char tmp_path[560];
	snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", rc_path, (long)getpid());
	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) return -1;
	(void)fchmod(fd, 0600);
	FILE *out = fdopen(fd, "w");
	if (!out) {
		close(fd);
		unlink(tmp_path);
		return -1;
	}

	int replaced = 0;
	FILE *in = fopen(rc_path, "r");
	if (in) {
		char line[2048];
		while (fgets(line, sizeof(line), in)) {
			if (npmrc_starts_ci(line, prefix)) {
				if (!replaced) {
					fprintf(out, "%s%s\n", prefix, clean_tok);
					replaced = 1;
				}
			} else {
				fputs(line, out);
				size_t l = strlen(line);
				if (l > 0 && line[l - 1] != '\n') fputc('\n', out);
			}
		}
		fclose(in);
	}
	if (!replaced) fprintf(out, "%s%s\n", prefix, clean_tok);
	if (fclose(out) != 0) {
		unlink(tmp_path);
		return -1;
	}
	if (rename(tmp_path, rc_path) != 0) {
		unlink(tmp_path);
		return -1;
	}
	return 0;
}

/* Remove scoped auth keys for registry from $NPM_CONFIG_USERCONFIG or ~/.npmrc (0600). */
int hw_hnpm_remove_npmrc_auth(const char *registry) {
	char host_key[300];
	if (hw_hnpm_registry_host_key(registry, host_key, sizeof(host_key)) != 0) return -1;
	char rc_path[512];
	if (npmrc_userconfig_path(rc_path, sizeof(rc_path)) != 0) return -1;
	FILE *in = fopen(rc_path, "r");
	if (!in) return 0;

	char p_tok[336], p_auth[336], p_user[336], p_pass[336];
	snprintf(p_tok, sizeof(p_tok), "%s:_authToken=", host_key);
	snprintf(p_auth, sizeof(p_auth), "%s:_auth=", host_key);
	snprintf(p_user, sizeof(p_user), "%s:username=", host_key);
	snprintf(p_pass, sizeof(p_pass), "%s:_password=", host_key);

	char tmp_path[560];
	snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", rc_path, (long)getpid());
	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) {
		fclose(in);
		return -1;
	}
	(void)fchmod(fd, 0600);
	FILE *out = fdopen(fd, "w");
	if (!out) {
		close(fd);
		fclose(in);
		unlink(tmp_path);
		return -1;
	}

	char line[2048];
	while (fgets(line, sizeof(line), in)) {
		if (npmrc_starts_ci(line, p_tok) || npmrc_starts_ci(line, p_auth) || npmrc_starts_ci(line, p_user) ||
		    npmrc_starts_ci(line, p_pass)) {
			continue;
		}
		fputs(line, out);
	}
	fclose(in);
	if (fclose(out) != 0) {
		unlink(tmp_path);
		return -1;
	}
	if (rename(tmp_path, rc_path) != 0) {
		unlink(tmp_path);
		return -1;
	}
	return 0;
}

static uint8_t *slurp_file(const char *path, size_t *out_len) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
		close(fd);
		return NULL;
	}
	size_t sz = (size_t)st.st_size;
	uint8_t *buf = malloc(sz + 1);
	if (!buf) {
		close(fd);
		return NULL;
	}
	size_t off = 0;
	while (off < sz) {
		ssize_t r = read(fd, buf + off, sz - off);
		if (r < 0) {
			if (errno == EINTR) continue;
			free(buf);
			close(fd);
			return NULL;
		}
		if (r == 0) break;
		off += (size_t)r;
	}
	close(fd);
	buf[off] = '\0';
	*out_len = off;
	return buf;
}

static size_t hnpm_nm_depth(const char *path) {
	size_t depth = 0;
	const char *p = path;
	while ((p = strstr(p, "node_modules/")) != NULL) {
		depth++;
		p += 13;
	}
	return depth;
}

static int hnpm_url_origin(const char *url, char *out, size_t out_cap) {
	if (!url || !out || out_cap == 0) return -1;
	const char *scheme = strstr(url, "://");
	if (!scheme) return -1;
	const char *host_start = scheme + 3;
	const char *slash = strchr(host_start, '/');
	size_t len = slash ? (size_t)(slash - url) : strlen(url);
	if (len + 2 > out_cap) return -1;
	memcpy(out, url, len);
	out[len] = '/';
	out[len + 1] = '\0';
	return 0;
}

static int hnpm_cas_tgz_path(const char *cas_dir, const hw_hnpm_lock_entry *e, char *out, size_t out_cap) {
	if (!cas_dir || cas_dir[0] != '/' || !e || !out || out_cap == 0) return -1;
	const char *key = (e->integrity && e->integrity[0]) ? e->integrity : e->resolved;
	if (!key || !key[0]) return -1;
	uint8_t digest[HW_SHA256_LEN];
	hw_sha256((const uint8_t *)key, strlen(key), digest);
	static const char hex[] = "0123456789abcdef";
	char h[HW_SHA256_LEN * 2 + 1];
	for (size_t i = 0; i < HW_SHA256_LEN; i++) {
		h[i * 2] = hex[digest[i] >> 4];
		h[i * 2 + 1] = hex[digest[i] & 0x0fu];
	}
	h[HW_SHA256_LEN * 2] = '\0';
	int n = snprintf(out, out_cap, "%s/tgz/%.2s/%s.tgz", cas_dir, h, h);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

static int hnpm_write_file_atomic(const char *path, const uint8_t *data, size_t len, size_t salt) {
	char dir[1024];
	const char *slash = strrchr(path, '/');
	if (!slash || (size_t)(slash - path) >= sizeof(dir)) return -1;
	memcpy(dir, path, (size_t)(slash - path));
	dir[slash - path] = '\0';
	if (hnpm_mkdir_p(dir) != 0) return -1;

	char tmp[1100];
	int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld.%zu", path, (long)getpid(), salt);
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -1;
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, data + off, len - off);
		if (w < 0) {
			if (errno == EINTR) continue;
			close(fd);
			unlink(tmp);
			return -1;
		}
		off += (size_t)w;
	}
	if (close(fd) != 0) {
		unlink(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		unlink(tmp);
		return -1;
	}
	return 0;
}

typedef struct {
	const hw_hnpm_lock *lk;
	const size_t *indices;
	size_t count;
	size_t next;
	const char *cas_dir;
	int strict_ci;
	pthread_mutex_t mu;
	size_t fetched;
	size_t cached;
	size_t present;
	size_t skipped;
	int failed;
	char err[512];
} hnpm_lock_mat_ctx;

static void *hnpm_lock_mat_worker(void *arg) {
	hnpm_lock_mat_ctx *ctx = (hnpm_lock_mat_ctx *)arg;
	for (;;) {
		pthread_mutex_lock(&ctx->mu);
		if (ctx->failed || ctx->next >= ctx->count) {
			pthread_mutex_unlock(&ctx->mu);
			break;
		}
		size_t slot = ctx->next++;
		size_t idx = ctx->indices[slot];
		pthread_mutex_unlock(&ctx->mu);

		const hw_hnpm_lock_entry *e = &ctx->lk->entries[idx];
		if (!ctx->strict_ci) {
			char pj[1280];
			int pn = snprintf(pj, sizeof(pj), "%s/package.json", e->path);
			if (pn > 0 && (size_t)pn < sizeof(pj) && access(pj, R_OK) == 0) {
				pthread_mutex_lock(&ctx->mu);
				ctx->present++;
				pthread_mutex_unlock(&ctx->mu);
				continue;
			}
		}

		int is_git_codeload = !(strncmp(e->resolved, "https://", 8) == 0 || strncmp(e->resolved, "http://", 7) == 0);
		char cas_path[1024] = "";
		int have_cas = (hnpm_cas_tgz_path(ctx->cas_dir, e, cas_path, sizeof(cas_path)) == 0);
		uint8_t *tgz = NULL;
		size_t tgz_len = 0;
		int from_cas = 0;

		if (have_cas && access(cas_path, R_OK) == 0) {
			tgz = slurp_file(cas_path, &tgz_len);
			if (tgz && tgz_len > 0) {
				if (!is_git_codeload && e->integrity && strncmp(e->integrity, "sha512-", 7) == 0 &&
				    hw_sri_verify_sha512(e->integrity, tgz, tgz_len) != 0) {
					free(tgz);
					tgz = NULL;
					tgz_len = 0;
					(void)unlink(cas_path);
				} else {
					from_cas = 1;
				}
			} else {
				free(tgz);
				tgz = NULL;
				tgz_len = 0;
			}
		}

		if (!tgz) {
			char fetch_url[1024] = "";
			if (strncmp(e->resolved, "https://", 8) == 0 || strncmp(e->resolved, "http://", 7) == 0) {
				snprintf(fetch_url, sizeof(fetch_url), "%s", e->resolved);
			} else if (hw_hnpm_resolve_github_spec(e->resolved, fetch_url, sizeof(fetch_url)) != 0) {
				if (e->flags & HNLK_FLAG_OPTIONAL) {
					pthread_mutex_lock(&ctx->mu);
					ctx->skipped++;
					pthread_mutex_unlock(&ctx->mu);
					continue;
				}
				pthread_mutex_lock(&ctx->mu);
				if (!ctx->failed) {
					ctx->failed = 1;
					snprintf(ctx->err, sizeof(ctx->err), "unsupported resolved URL %s", e->resolved);
				}
				pthread_mutex_unlock(&ctx->mu);
				break;
			}
			char origin[256] = "";
			char auth_hdr[600] = "";
			if (hnpm_url_origin(fetch_url, origin, sizeof(origin)) == 0) {
				hw_hnpm_auth auth;
				pthread_mutex_lock(&ctx->mu);
				int aok = (hw_hnpm_resolve_auth(origin, e->name, &auth) == 0);
				pthread_mutex_unlock(&ctx->mu);
				if (aok && auth.header_value[0]) {
					snprintf(auth_hdr, sizeof(auth_hdr), "%s", auth.header_value);
				}
			}
			long status = 0;
			if (hw_hnpm_http_get_accept(fetch_url, "application/octet-stream", auth_hdr[0] ? auth_hdr : NULL, &tgz,
			                            &tgz_len, &status) != 0 ||
			    status < 200 || status >= 300 || !tgz || tgz_len == 0) {
				free(tgz);
				if (e->flags & HNLK_FLAG_OPTIONAL) {
					pthread_mutex_lock(&ctx->mu);
					ctx->skipped++;
					pthread_mutex_unlock(&ctx->mu);
					continue;
				}
				pthread_mutex_lock(&ctx->mu);
				if (!ctx->failed) {
					ctx->failed = 1;
					snprintf(ctx->err, sizeof(ctx->err), "failed to fetch %.460s (HTTP %ld)", fetch_url, status);
				}
				pthread_mutex_unlock(&ctx->mu);
				break;
			}
			if (!is_git_codeload && e->integrity && strncmp(e->integrity, "sha512-", 7) == 0 &&
			    hw_sri_verify_sha512(e->integrity, tgz, tgz_len) != 0) {
				free(tgz);
				pthread_mutex_lock(&ctx->mu);
				if (!ctx->failed) {
					ctx->failed = 1;
					snprintf(ctx->err, sizeof(ctx->err), "SHA-512 integrity mismatch for %s", e->path);
				}
				pthread_mutex_unlock(&ctx->mu);
				break;
			}
			if (have_cas) {
				(void)hnpm_write_file_atomic(cas_path, tgz, tgz_len, idx);
			}
		}

		(void)hnpm_rm_rf(e->path);
		int xrc = (hnpm_mkdir_p(e->path) != 0 || hw_hnpm_extract_tar_gz(tgz, tgz_len, e->path, 0) != 0) ? -1 : 0;
		free(tgz);
		if (xrc != 0) {
			if (e->flags & HNLK_FLAG_OPTIONAL) {
				(void)hnpm_rm_rf(e->path);
				pthread_mutex_lock(&ctx->mu);
				ctx->skipped++;
				pthread_mutex_unlock(&ctx->mu);
				continue;
			}
			pthread_mutex_lock(&ctx->mu);
			if (!ctx->failed) {
				ctx->failed = 1;
				snprintf(ctx->err, sizeof(ctx->err), "failed to extract %s", e->path);
			}
			pthread_mutex_unlock(&ctx->mu);
			break;
		}

		pthread_mutex_lock(&ctx->mu);
		if (from_cas) {
			ctx->cached++;
		} else {
			ctx->fetched++;
		}
		pthread_mutex_unlock(&ctx->mu);
	}
	return NULL;
}

static int hnpm_lock_materialize_all(const hw_hnpm_lock *lk, const char *cas_dir, int strict_ci, size_t *out_fetched,
                                     size_t *out_cached, size_t *out_present, size_t *out_skipped, size_t *out_bins,
                                     char *err_buf, size_t err_cap) {
	if (out_fetched) *out_fetched = 0;
	if (out_cached) *out_cached = 0;
	if (out_present) *out_present = 0;
	if (out_skipped) *out_skipped = 0;
	if (out_bins) *out_bins = 0;
	if (err_buf && err_cap > 0) err_buf[0] = '\0';
	if (!lk || lk->count == 0) return 0;

	size_t max_depth = 0;
	size_t skipped = 0;
	size_t *all_idx = malloc(lk->count * sizeof(size_t));
	size_t *depths = malloc(lk->count * sizeof(size_t));
	if (!all_idx || !depths) {
		free(all_idx);
		free(depths);
		return -1;
	}
	size_t eligible = 0;
	for (size_t i = 0; i < lk->count; i++) {
		const hw_hnpm_lock_entry *e = &lk->entries[i];
		if (!e->path || strncmp(e->path, "node_modules/", 13) != 0 || strstr(e->path, "..") != NULL) continue;
		if (e->flags & HNLK_FLAG_LINK) continue;
		if (e->flags & HNLK_FLAG_PLATFORM_SKIP) {
			skipped++;
			continue;
		}
		if (!e->resolved) continue;
		char gh_probe[512];
		int is_http = (strncmp(e->resolved, "https://", 8) == 0 || strncmp(e->resolved, "http://", 7) == 0);
		if (!is_http && hw_hnpm_resolve_github_spec(e->resolved, gh_probe, sizeof(gh_probe)) != 0) {
			continue;
		}
		size_t d = hnpm_nm_depth(e->path);
		if (d == 0) continue;
		if (d > max_depth) max_depth = d;
		all_idx[eligible] = i;
		depths[eligible] = d;
		eligible++;
	}

	size_t *level_idx = eligible ? malloc(eligible * sizeof(size_t)) : NULL;
	if (eligible && !level_idx) {
		free(all_idx);
		free(depths);
		return -1;
	}

	size_t fetched = 0, cached = 0, present = 0;
	int failed = 0;
	for (size_t d = 1; d <= max_depth && !failed; d++) {
		size_t lc = 0;
		for (size_t j = 0; j < eligible; j++) {
			if (depths[j] == d) level_idx[lc++] = all_idx[j];
		}
		if (lc == 0) continue;

		hnpm_lock_mat_ctx ctx;
		memset(&ctx, 0, sizeof(ctx));
		ctx.lk = lk;
		ctx.indices = level_idx;
		ctx.count = lc;
		ctx.cas_dir = cas_dir;
		ctx.strict_ci = strict_ci;
		pthread_mutex_init(&ctx.mu, NULL);

		size_t nworkers = 6;
		if (lc < nworkers) nworkers = lc;
		if (nworkers <= 1) {
			hnpm_lock_mat_worker(&ctx);
		} else {
			pthread_t th[6];
			size_t spawned = 0;
			for (size_t w = 0; w < nworkers; w++) {
				if (pthread_create(&th[w], NULL, hnpm_lock_mat_worker, &ctx) == 0) spawned++;
			}
			for (size_t w = 0; w < spawned; w++) pthread_join(th[w], NULL);
			if (spawned == 0) hnpm_lock_mat_worker(&ctx);
		}
		pthread_mutex_destroy(&ctx.mu);

		fetched += ctx.fetched;
		cached += ctx.cached;
		present += ctx.present;
		skipped += ctx.skipped;
		if (ctx.failed) {
			failed = 1;
			if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "%s", ctx.err);
		}
	}

	size_t bins_linked = 0;
	if (!failed) {
		for (size_t j = 0; j < eligible; j++) {
			if (depths[j] != 1) continue;
			const hw_hnpm_lock_entry *e = &lk->entries[all_idx[j]];
			const char *pkg_name = (e->name && e->name[0]) ? e->name : (e->path + 13);
			char bin_summary[512] = "";
			char bin_err[256] = "";
			int rep = 0;
			hnpm_link_pkg_bins(e->path, pkg_name, "node_modules/.bin", NULL, bin_summary, sizeof(bin_summary), &rep,
			                   bin_err, sizeof(bin_err));
			if (bin_summary[0]) bins_linked++;
		}
	}

	free(level_idx);
	free(all_idx);
	free(depths);
	if (out_fetched) *out_fetched = fetched;
	if (out_cached) *out_cached = cached;
	if (out_present) *out_present = present;
	if (out_skipped) *out_skipped = skipped;
	if (out_bins) *out_bins = bins_linked;
	return failed ? -1 : 0;
}

static int cmd_install_or_ci(int argc, char **argv, int strict_ci) {
	const char *lock_path = "package-lock.json";
	const char *pkg_path = "package.json";
	const char *bin_path = "node_modules/.hnpm.lock.bin";
	char *allow_items[64];
	size_t allow_count = 0;

	const char *cname = strict_ci ? "ci" : "install";
	int has_pkg_args = 0;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf(
			    "usage: holywisp [pm|npm] %s [pkg...] [--registry URL] [-D|--save-dev] [-g|--global] [--local] [--allow-scripts=PKG,...]\n",
			    cname);
			printf("  %s\n", strict_ci ? "strict lockfile v3 verification and clean CAS install"
			                           : "install named packages or verify package-lock.json into local CAS");
			for (size_t j = 0; j < allow_count; j++) free(allow_items[j]);
			return 0;
		}
		if (strncmp(argv[i], "--allow-scripts=", 16) == 0) {
			(void)hw_hnpm_parse_allowlist(argv[i] + 16, allow_items, 64, &allow_count);
		} else if (strcmp(argv[i], "--allow-scripts") == 0 && i + 1 < argc) {
			(void)hw_hnpm_parse_allowlist(argv[++i], allow_items, 64, &allow_count);
		} else if (!strict_ci && strcmp(argv[i], "--registry") == 0 && i + 1 < argc) {
			i++;
		} else if (!strict_ci && (strncmp(argv[i], "--registry=", 11) == 0 || strcmp(argv[i], "-D") == 0 ||
		                          strcmp(argv[i], "--save-dev") == 0 || strcmp(argv[i], "-g") == 0 ||
		                          strcmp(argv[i], "--global") == 0 || strcmp(argv[i], "--local") == 0 ||
		                          strcmp(argv[i], "--json") == 0)) {
			continue;
		} else if (argv[i][0] == '-') {
			fprintf(stderr, "holywisp %s: unknown flag '%s' (try 'holywisp %s --help')\n", cname, argv[i], cname);
			for (size_t j = 0; j < allow_count; j++) free(allow_items[j]);
			return 2;
		} else {
			has_pkg_args = 1;
		}
	}
	if (!strict_ci && has_pkg_args) {
		for (size_t j = 0; j < allow_count; j++) free(allow_items[j]);
		return cmd_add_remove_update(argc, argv);
	}

	hw_tui_ctx tui, etui;
	hw_tui_init(&tui, stdout);
	hw_tui_init(&etui, stderr);

	if (strict_ci && access(lock_path, R_OK) != 0) {
		char emsg[256];
		snprintf(emsg, sizeof(emsg), "missing %s", lock_path);
		hw_tui_error(&etui, "holywisp ci", emsg,
		             "run 'holywisp pm install' in a project directory with package-lock.json");
		for (size_t i = 0; i < allow_count; i++) free(allow_items[i]);
		return 1;
	}

	hw_hnpm_lock lk;
	int cache_hit = 0;
	int have_lock = (hw_hnpm_lock_load_cached(lock_path, pkg_path, bin_path, &lk, &cache_hit) == 0);
	hw_ws_graph wsg;
	int have_ws = (hw_ws_discover(".", &wsg) == 0 && wsg.pkg_count > 0);
	int ws_linked = 0;
	if (!have_lock && !have_ws) {
		char emsg[256];
		char cmd_lbl[64];
		snprintf(cmd_lbl, sizeof(cmd_lbl), "holywisp %s", cname);
		snprintf(emsg, sizeof(emsg), "failed to scan %s", lock_path);
		hw_tui_error(&etui, cmd_lbl, emsg, "verify package-lock.json exists and is valid lockfile v3 JSON");
		hw_ws_free(&wsg);
		for (size_t i = 0; i < allow_count; i++) free(allow_items[i]);
		return 1;
	}

	char cas_dir[512] = "(no HOME)";
	(void)hw_hnpm_cas_root(cas_dir, sizeof(cas_dir));

	size_t mat_fetched = 0, mat_cached = 0, mat_present = 0, mat_skipped = 0, mat_bins = 0;
	if (have_lock) {
		char mat_err[512] = "";
		if (hnpm_lock_materialize_all(&lk, cas_dir, strict_ci, &mat_fetched, &mat_cached, &mat_present, &mat_skipped,
		                              &mat_bins, mat_err, sizeof(mat_err)) != 0) {
			char cmd_lbl[64];
			snprintf(cmd_lbl, sizeof(cmd_lbl), "holywisp %s", cname);
			hw_tui_error(&etui, cmd_lbl, mat_err[0] ? mat_err : "failed to materialize node_modules",
			             "check network/registry reachability and package-lock.json integrity hashes");
			hw_ws_free(&wsg);
			hw_hnpm_lock_free(&lk);
			for (size_t i = 0; i < allow_count; i++) free(allow_items[i]);
			return 1;
		}
	}
	if (have_ws) {
		(void)hw_ws_link(&wsg, &ws_linked);
	}

	char pill[64], pkg_s[160], ws_s[96], maint[160];
	int fully_uptodate = (cache_hit && mat_fetched == 0 && mat_cached == 0);
	hw_tui_fmt_pill(&tui, fully_uptodate ? HW_TUI_PILL_UPTODATE : HW_TUI_PILL_VERIFIED,
	                fully_uptodate ? "UP-TO-DATE" : "INSTALLED", pill, sizeof(pill));
	if (have_lock) {
		snprintf(pkg_s, sizeof(pkg_s), "%zu total (%zu fetched, %zu cas, %zu present, %zu skipped, %zu bin pkgs)",
		         lk.count, mat_fetched, mat_cached, mat_present, mat_skipped, mat_bins);
	} else {
		snprintf(pkg_s, sizeof(pkg_s), "0 lockfile packages (workspace-only)");
	}
	hw_tui_fmt_maintainer(&tui, 1, maint, sizeof(maint));

	hw_tui_section(&tui, strict_ci ? "pm ci" : "pm install", pill);
	hw_tui_rule(&tui, 72);
	hw_tui_kv(&tui, "packages", pkg_s);
	if (have_ws) {
		snprintf(ws_s, sizeof(ws_s), "%zu workspace package(s), %d link(s) updated", wsg.pkg_count, ws_linked);
		hw_tui_kv(&tui, "workspaces", ws_s);
	}
	hw_tui_kv(&tui, "cas", cas_dir);
	hw_tui_kv(&tui, "scripts", allow_count > 0 ? "allowlisted" : "fail-closed");
	hw_tui_kv(&tui, "maintainer", maint);

	hw_ws_free(&wsg);
	if (have_lock) hw_hnpm_lock_free(&lk);
	for (size_t i = 0; i < allow_count; i++) free(allow_items[i]);
	return 0;
}

static int cmd_audit(int argc, char **argv) {
	const char *file_path = NULL;
	int raw_json = 0;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--file") == 0 && i + 1 < argc) {
			file_path = argv[++i];
		} else if (strcmp(argv[i], "--json") == 0) {
			raw_json = 1;
		}
	}

	uint8_t *data = NULL;
	size_t len = 0;
	if (file_path) {
		data = slurp_file(file_path, &len);
	} else if (access("audit.jsonl", R_OK) == 0) {
		data = slurp_file("audit.jsonl", &len);
	} else {
		const char *reg = getenv("HW_NPM_REGISTRY");
		if (!reg || !reg[0]) reg = HW_NPM_DEFAULT_REGISTRY;
		size_t rlen = strlen(reg);
		char url[512];
		snprintf(url, sizeof(url), "%s%s-/v1/audit", reg, (rlen > 0 && reg[rlen - 1] == '/') ? "" : "/");
		char tok[256] = "";
		(void)hw_hnpm_load_token(tok, sizeof(tok));
		long status = 0;
		if (hw_hnpm_http_get_accept(url, "application/x-ndjson", tok[0] ? tok : NULL, &data, &len, &status) != 0 ||
		    status < 200 || status >= 300) {
			free(data);
			fprintf(stderr, "holywisp audit: no audit.jsonl found and registry %s returned HTTP %ld\n", url, status);
			return 1;
		}
	}
	if (!data) {
		fprintf(stderr, "holywisp audit: cannot read audit log\n");
		return 1;
	}

	int rc = 0;
	if (raw_json) {
		fwrite(data, 1, len, stdout);
	} else {
		rc = hw_hnpm_format_audit_table((const char *)data, len, stdout);
	}
	free(data);
	return rc == 0 ? 0 : 1;
}

typedef struct {
	char **paths;
	uint8_t **contents;
	size_t *sizes;
	hw_npm_tree_entry *tree;
	size_t count;
	size_t cap;
} pack_list;

static void pack_list_free(pack_list *pl) {
	for (size_t i = 0; i < pl->count; i++) {
		free(pl->paths[i]);
		free(pl->contents[i]);
	}
	free(pl->paths);
	free(pl->contents);
	free(pl->sizes);
	free(pl->tree);
	memset(pl, 0, sizeof(*pl));
}

static int pack_list_push(pack_list *pl, const char *rel, uint8_t *data, size_t sz, uint32_t mode) {
	if (pl->count == pl->cap) {
		size_t ncap = pl->cap ? pl->cap * 2 : 32;
		char **np = realloc(pl->paths, ncap * sizeof(*pl->paths));
		uint8_t **nc = realloc(pl->contents, ncap * sizeof(*pl->contents));
		size_t *ns = realloc(pl->sizes, ncap * sizeof(*pl->sizes));
		hw_npm_tree_entry *nt = realloc(pl->tree, ncap * sizeof(*pl->tree));
		if (!np || !nc || !ns || !nt) {
			if (np) pl->paths = np;
			if (nc) pl->contents = nc;
			if (ns) pl->sizes = ns;
			if (nt) pl->tree = nt;
			return -1;
		}
		pl->paths = np;
		pl->contents = nc;
		pl->sizes = ns;
		pl->tree = nt;
		pl->cap = ncap;
	}
	size_t rlen = strlen(rel);
	char *dup = malloc(rlen + 1);
	if (!dup) return -1;
	memcpy(dup, rel, rlen + 1);

	size_t idx = pl->count++;
	pl->paths[idx] = dup;
	pl->contents[idx] = data;
	pl->sizes[idx] = sz;
	pl->tree[idx].path = dup;
	pl->tree[idx].mode = mode & 0777u;
	pl->tree[idx].size = (uint64_t)sz;
	hw_sha512(data, sz, pl->tree[idx].sha512);
	return 0;
}

static int pack_skip_dir(const char *n) {
	static const char *const skip[] = {
	    ".",
	    "..",
	    "node_modules",
	    ".git",
	    ".holywisp-attest.json",
	    "target",
	    "build",
	    ".cache",
	    ".next",
	    ".astro",
	    ".turbo",
	    ".output",
	    ".venv",
	    "coverage",
	    "tmp",
	    ".wrangler",
	    "test-results",
	    "playwright-report",
	    ".husky",
	    ".github",
	    ".vscode",
	    ".devcontainer",
	};
	for (size_t i = 0; i < sizeof(skip) / sizeof(skip[0]); i++) {
		if (strcmp(n, skip[i]) == 0) return 1;
	}
	return 0;
}

static int pack_skip_file(const char *n) {
	size_t len = strlen(n);
	if (len > 4 && strcmp(n + len - 4, ".map") == 0) return 1;
	return 0;
}

static int json_extract_raw_field(const char *json, const char *key, char **out_val, size_t *out_len);
int hw_hnpm_format_nightly_version(const char *base_ver, time_t now, const char *short_sha, char *out, size_t out_cap);
int hw_hnpm_pack_filter_matches(const char *pkg_json, const char *rel_path);

typedef struct {
	char *pattern; /* normalized: no leading "./" or "/", no trailing "/" */
	int negated;   /* leading '!' */
	int dir_only;  /* trailing '/' */
} pack_file_rule;

typedef struct {
	int has_files; /* 1 when package.json contains a "files" array */
	pack_file_rule *rules;
	size_t count;
	size_t cap;
} pack_files_filter;

static void pack_files_filter_free(pack_files_filter *pf) {
	if (!pf) return;
	for (size_t i = 0; i < pf->count; i++) free(pf->rules[i].pattern);
	free(pf->rules);
	memset(pf, 0, sizeof(*pf));
}

static int pack_glob_match_rec(const char *pat, const char *str, int steps) {
	if (steps > 4096) return 0;
	while (*pat && *str) {
		if (pat[0] == '*' && pat[1] == '*') {
			while (*pat == '*') pat++;
			if (*pat == '/') pat++;
			if (!*pat) return 1;
			const char *p = str;
			for (;;) {
				if (pack_glob_match_rec(pat, p, steps + 1)) return 1;
				if (!*p) break;
				p++;
			}
			return 0;
		}
		if (*pat == '*') {
			pat++;
			const char *p = str;
			for (;;) {
				if (pack_glob_match_rec(pat, p, steps + 1)) return 1;
				if (!*p || *p == '/') break;
				p++;
			}
			return 0;
		}
		if (*pat == '?') {
			if (*str == '/') return 0;
			pat++;
			str++;
			continue;
		}
		if (*pat != *str) return 0;
		pat++;
		str++;
	}
	while (*pat == '*') pat++;
	if (*pat == '/') pat++;
	return (*pat == '\0' && *str == '\0');
}

static int pack_has_parent_ref(const char *p) {
	const char *s = p;
	while (*s) {
		const char *sl = strchr(s, '/');
		size_t n = sl ? (size_t)(sl - s) : strlen(s);
		if (n == 2 && s[0] == '.' && s[1] == '.') return 1;
		if (!sl) break;
		s = sl + 1;
	}
	return 0;
}

static int pack_files_filter_push(pack_files_filter *pf, const char *raw) {
	if (!raw || !raw[0]) return 0;
	const char *p = raw;
	while (*p == ' ' || *p == '\t') p++;
	int negated = 0;
	if (*p == '!') {
		negated = 1;
		p++;
	}
	while (p[0] == '.' && p[1] == '/') p += 2;
	while (*p == '/') p++;
	size_t len = strlen(p);
	while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
	int dir_only = 0;
	while (len > 0 && p[len - 1] == '/') {
		dir_only = 1;
		len--;
	}
	if (len == 0) return 0;

	char *norm = malloc(len + 1);
	if (!norm) return -1;
	memcpy(norm, p, len);
	norm[len] = '\0';
	if (pack_has_parent_ref(norm)) {
		free(norm);
		return 0;
	}
	if (pf->count == pf->cap) {
		size_t ncap = pf->cap ? pf->cap * 2 : 16;
		pack_file_rule *nr = realloc(pf->rules, ncap * sizeof(*nr));
		if (!nr) {
			free(norm);
			return -1;
		}
		pf->rules = nr;
		pf->cap = ncap;
	}
	pf->rules[pf->count].pattern = norm;
	pf->rules[pf->count].negated = negated;
	pf->rules[pf->count].dir_only = dir_only;
	pf->count++;
	return 0;
}

static int pack_parse_files_filter(const char *pkg_raw, pack_files_filter *out) {
	memset(out, 0, sizeof(*out));
	if (!pkg_raw) return 0;
	char *val = NULL;
	size_t vlen = 0;
	if (json_extract_raw_field(pkg_raw, "files", &val, &vlen) != 0 || !val || vlen == 0) {
		free(val);
		return 0;
	}
	if (val[0] != '[') {
		free(val);
		return 0;
	}
	out->has_files = 1;
	const char *p = val + 1;
	while (*p && *p != ']') {
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
		if (*p == ']' || *p == '\0') break;
		if (*p != '"') {
			/* Skip non-string element cleanly. */
			while (*p && *p != ',' && *p != ']') p++;
			continue;
		}
		p++;
		char item[512];
		size_t oi = 0;
		while (*p && *p != '"') {
			char c = *p++;
			if (c == '\\' && *p) {
				char e = *p++;
				if (e == '"' || e == '\\' || e == '/')
					c = e;
				else if (e == 't')
					c = '\t';
				else
					c = e;
			}
			if (oi + 1 < sizeof(item)) item[oi++] = c;
		}
		if (*p == '"') p++;
		item[oi] = '\0';
		if (pack_files_filter_push(out, item) != 0) {
			free(val);
			pack_files_filter_free(out);
			return -1;
		}
	}
	free(val);
	return 0;
}

static int pack_is_always_included(const char *rel) {
	if (!rel || !rel[0]) return 0;
	if (strchr(rel, '/') != NULL) return 0;
	if (strcmp(rel, "package.json") == 0) return 1;
	if (npmrc_starts_ci(rel, "readme") && (rel[6] == '\0' || rel[6] == '.' || rel[6] == '-' || rel[6] == '_')) {
		return 1;
	}
	if ((npmrc_starts_ci(rel, "license") || npmrc_starts_ci(rel, "licence")) &&
	    (rel[7] == '\0' || rel[7] == '.' || rel[7] == '-' || rel[7] == '_')) {
		return 1;
	}
	return 0;
}

static int pack_rule_matches(const pack_file_rule *r, const char *rel, int is_dir) {
	const char *pat = r->pattern;
	if ((!r->dir_only || is_dir) && pack_glob_match_rec(pat, rel, 0)) return 1;
	/* Also match everything nested under a directory matched by pat (e.g. "dist" matches "dist/a/b.js"). */
	const char *sl = rel;
	while ((sl = strchr(sl, '/')) != NULL) {
		size_t plen = (size_t)(sl - rel);
		if (plen > 0 && plen < 1024) {
			char prefix[1024];
			memcpy(prefix, rel, plen);
			prefix[plen] = '\0';
			if (pack_glob_match_rec(pat, prefix, 0)) return 1;
		}
		sl++;
	}
	return 0;
}

static int pack_dir_can_match_pat(const char *pat, const char *dir_rel) {
	if (pack_glob_match_rec(pat, dir_rel, 0)) return 1;
	/* If dir_rel is inside a directory matched by pat, descend. */
	const char *sl = dir_rel;
	while ((sl = strchr(sl, '/')) != NULL) {
		size_t plen = (size_t)(sl - dir_rel);
		if (plen > 0 && plen < 1024) {
			char prefix[1024];
			memcpy(prefix, dir_rel, plen);
			prefix[plen] = '\0';
			if (pack_glob_match_rec(pat, prefix, 0)) return 1;
		}
		sl++;
	}
	/* If pat could match a descendant under dir_rel (e.g. pat="dist/sub", dir_rel="dist", or pat="** /foo"), descend. */
	const char *p = pat;
	const char *d = dir_rel;
	while (*p && *d) {
		if (p[0] == '*' && p[1] == '*') return 1;
		const char *ps = strchr(p, '/');
		const char *ds = strchr(d, '/');
		size_t pl = ps ? (size_t)(ps - p) : strlen(p);
		size_t dl = ds ? (size_t)(ds - d) : strlen(d);
		if (pl >= 1024 || dl >= 1024) return 1;
		char pseg[1024], dseg[1024];
		memcpy(pseg, p, pl);
		pseg[pl] = '\0';
		memcpy(dseg, d, dl);
		dseg[dl] = '\0';
		if (!pack_glob_match_rec(pseg, dseg, 0)) return 0;
		if (!ds) return ps != NULL;
		if (!ps) return 0;
		p = ps + 1;
		d = ds + 1;
	}
	return 1;
}

static int pack_should_descend(const pack_files_filter *pf, const char *dir_rel) {
	if (!pf || !pf->has_files) return 1;
	for (size_t i = 0; i < pf->count; i++) {
		if (!pf->rules[i].negated && pack_dir_can_match_pat(pf->rules[i].pattern, dir_rel)) {
			return 1;
		}
	}
	return 0;
}

static int pack_filter_allows_file(const pack_files_filter *pf, const char *rel) {
	if (!pf || !pf->has_files) return 1;
	if (pack_is_always_included(rel)) return 1;
	int matched = 0;
	for (size_t i = 0; i < pf->count; i++) {
		if (pack_rule_matches(&pf->rules[i], rel, 0)) {
			matched = pf->rules[i].negated ? 0 : 1;
		}
	}
	return matched;
}

int hw_hnpm_pack_filter_matches(const char *pkg_json, const char *rel_path) {
	if (!rel_path || !rel_path[0]) return 0;
	pack_files_filter pf;
	if (pack_parse_files_filter(pkg_json, &pf) != 0) return -1;
	int ok = pack_filter_allows_file(&pf, rel_path);
	pack_files_filter_free(&pf);
	return ok;
}

static int pack_walk_filtered(const char *root, const char *rel, const pack_files_filter *pf, pack_list *pl) {
	char full[1024];
	if (rel[0]) {
		snprintf(full, sizeof(full), "%s/%s", root, rel);
	} else {
		snprintf(full, sizeof(full), "%s", root);
	}
	DIR *d = opendir(full);
	if (!d) return -1;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		const char *n = ent->d_name;
		if (pack_skip_dir(n)) {
			continue;
		}
		char nrel[1024];
		int rn = rel[0] ? snprintf(nrel, sizeof(nrel), "%s/%s", rel, n) : snprintf(nrel, sizeof(nrel), "%s", n);
		if (rn <= 0 || (size_t)rn >= sizeof(nrel)) continue;
		char fpath[2048];
		int fn = snprintf(fpath, sizeof(fpath), "%s/%s", root, nrel);
		if (fn <= 0 || (size_t)fn >= sizeof(fpath)) continue;
		struct stat st;
		if (lstat(fpath, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			if (!pack_should_descend(pf, nrel)) continue;
			if (pack_walk_filtered(root, nrel, pf, pl) != 0) {
				closedir(d);
				return -1;
			}
		} else if (S_ISREG(st.st_mode)) {
			if (pack_skip_file(n)) continue;
			if (!pack_filter_allows_file(pf, nrel)) continue;
			size_t sz = 0;
			uint8_t *buf = slurp_file(fpath, &sz);
			if (!buf) {
				closedir(d);
				return -1;
			}
			char pkg_rel[1040];
			int prn = snprintf(pkg_rel, sizeof(pkg_rel), "package/%s", nrel);
			if (prn <= 0 || (size_t)prn >= sizeof(pkg_rel)) {
				free(buf);
				closedir(d);
				return -1;
			}
			if (pack_list_push(pl, pkg_rel, buf, sz, (uint32_t)st.st_mode) != 0) {
				free(buf);
				closedir(d);
				return -1;
			}
		}
	}
	closedir(d);
	return 0;
}

static int cmd_pack(int argc, char **argv) {
	const char *dir = (argc >= 2 && argv[1][0] != '-') ? argv[1] : ".";
	const char *out_path = "package.tgz";
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_path = argv[++i];
	}

	char pkg_json_path[1024];
	snprintf(pkg_json_path, sizeof(pkg_json_path), "%s/package.json", dir);
	size_t pkg_len = 0;
	uint8_t *pkg_raw = slurp_file(pkg_json_path, &pkg_len);
	pack_files_filter pfilter;
	memset(&pfilter, 0, sizeof(pfilter));
	if (pkg_raw) {
		(void)pack_parse_files_filter((const char *)pkg_raw, &pfilter);
		free(pkg_raw);
	}

	pack_list pl;
	memset(&pl, 0, sizeof(pl));
	int wrc = pack_walk_filtered(dir, "", pfilter.has_files ? &pfilter : NULL, &pl);
	pack_files_filter_free(&pfilter);
	if (wrc != 0 || pl.count == 0) {
		pack_list_free(&pl);
		fprintf(stderr, "holywisp pack: no files found in %s\n", dir);
		return 1;
	}

	uint8_t tree_sha512[HW_SHA512_LEN];
	if (hw_npm_tree_hash(pl.tree, pl.count, tree_sha512) != 0) {
		pack_list_free(&pl);
		fprintf(stderr, "holywisp pack: tree hash failed\n");
		return 1;
	}
	char tree_hex[HW_CAS_HEX_LEN];
	hw_cas_hex_sha512(tree_sha512, tree_hex);

	char attest_buf[512];
	int alen = snprintf(attest_buf, sizeof(attest_buf),
	                    "{\"schema\":\"holywisp-attest-v1\",\"filesTreeSha512\":\"%s\"}\n", tree_hex);
	uint8_t *attest_copy = malloc((size_t)alen + 1);
	if (!attest_copy) {
		pack_list_free(&pl);
		return 1;
	}
	memcpy(attest_copy, attest_buf, (size_t)alen + 1);
	if (pack_list_push(&pl, "package/.holywisp-attest.json", attest_copy, (size_t)alen, 0644) != 0) {
		free(attest_copy);
		pack_list_free(&pl);
		return 1;
	}

	uint8_t *tgz = NULL;
	size_t tgz_len = 0;
	hw_estargz_index idx;
	memset(&idx, 0, sizeof(idx));
	const char *const *cpaths = (const char *const *)pl.paths;
	const uint8_t *const *ccont = (const uint8_t *const *)pl.contents;
	if (hw_estargz_build_tar_gz(cpaths, ccont, pl.sizes, pl.count, &tgz, &tgz_len, &idx) != 0) {
		pack_list_free(&pl);
		fprintf(stderr, "holywisp pack: eStargz build failed\n");
		return 1;
	}

	uint8_t tgz_sha[HW_SHA512_LEN];
	hw_sha512(tgz, tgz_len, tgz_sha);
	char sri[HW_SRI_MAX_LEN];
	hw_sri_format_sha512(tgz_sha, sri, sizeof(sri));

	FILE *f = fopen(out_path, "wb");
	if (!f || fwrite(tgz, 1, tgz_len, f) != tgz_len || fclose(f) != 0) {
		hw_estargz_index_clear(&idx);
		free(tgz);
		pack_list_free(&pl);
		fprintf(stderr, "holywisp pack: failed to write %s\n", out_path);
		return 1;
	}

	printf("holywisp pack: wrote %s (%zu bytes, %zu files)\n", out_path, tgz_len, pl.count);
	printf("  integrity: %s\n", sri);
	printf("  filesTreeSha512: %s\n", tree_hex);

	hw_estargz_index_clear(&idx);
	free(tgz);
	pack_list_free(&pl);
	return 0;
}

static void bytes_to_hex_lower(const uint8_t *in, size_t n, char *out) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < n; i++) {
		out[i * 2] = hex[(in[i] >> 4) & 0xf];
		out[i * 2 + 1] = hex[in[i] & 0xf];
	}
	out[n * 2] = '\0';
}

static int json_extract_str_field(const char *json, const char *key, char *out, size_t out_cap) {
	if (!json || !key || !out || out_cap == 0) return -1;
	out[0] = '\0';
	const char *p = json;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p != '{') return -1;
	p++;
	int depth = 1;
	size_t klen = strlen(key);
	while (*p && depth > 0) {
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
		if (*p == '{' || *p == '[') {
			depth++;
			p++;
			continue;
		}
		if (*p == '}' || *p == ']') {
			depth--;
			p++;
			continue;
		}
		if (*p != '"') {
			p++;
			continue;
		}
		const char *ks = ++p;
		while (*p && !(*p == '"' && p[-1] != '\\')) p++;
		size_t cur_klen = (size_t)(p - ks);
		if (*p == '"') p++;
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
		if (depth == 1 && *p == ':' && cur_klen == klen && memcmp(ks, key, klen) == 0) {
			p++;
			while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
			if (*p != '"') return -1;
			p++;
			size_t o = 0;
			while (*p && *p != '"') {
				char c = *p++;
				if (c == '\\' && *p) c = *p++;
				if (o + 1 >= out_cap) return -1;
				out[o++] = c;
			}
			out[o] = '\0';
			return 0;
		}
		if (*p == ':') {
			p++;
			while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
			if (*p == '"') {
				p++;
				while (*p && !(*p == '"' && p[-1] != '\\')) p++;
				if (*p == '"') p++;
			}
		}
	}
	return -1;
}

static const char *skip_json_string(const char *p) {
	if (*p != '"') return p;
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

static const char *skip_json_value(const char *p) {
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p == '"') return skip_json_string(p);
	if (*p == '{' || *p == '[') {
		int d = 0;
		while (*p) {
			if (*p == '"') {
				p = skip_json_string(p);
				continue;
			}
			if (*p == '{' || *p == '[') {
				d++;
			} else if (*p == '}' || *p == ']') {
				d--;
				if (d == 0) return p + 1;
			}
			p++;
		}
		return p;
	}
	while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
		p++;
	}
	return p;
}

static int json_extract_raw_field(const char *json, const char *key, char **out_val, size_t *out_len) {
	if (!json || !key || !out_val || !out_len) return -1;
	*out_val = NULL;
	*out_len = 0;
	const char *p = json;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p != '{') return -1;
	p++;
	size_t klen = strlen(key);
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
		if (*p == '}' || *p == '\0') break;
		if (*p != '"') return -1;
		const char *ks = p + 1;
		const char *ke = skip_json_string(p);
		if (ke <= ks) return -1;
		size_t cur_klen = (size_t)(ke - ks - 1);
		p = ke;
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
		if (*p != ':') return -1;
		p++;
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
		const char *vs = p;
		const char *ve = skip_json_value(p);
		if (cur_klen == klen && memcmp(ks, key, klen) == 0) {
			size_t vlen = (size_t)(ve - vs);
			if (vlen == 0) return -1;
			char *buf = malloc(vlen + 1);
			if (!buf) return -1;
			memcpy(buf, vs, vlen);
			buf[vlen] = '\0';
			*out_val = buf;
			*out_len = vlen;
			return 0;
		}
		p = ve;
	}
	return -1;
}

/* Largest buffer the appender will grow to. A package.json or a result list
 * past this is refused, never truncated. */
#define HNPM_BUF_MAX ((size_t)256 * 1024 * 1024)

/* Appends n bytes plus a NUL. Every size is checked against HNPM_BUF_MAX
 * before it is added, so no sum can wrap; on any failure the buffer is left as
 * it was and -1 is returned. Exported for tests/test_hnpm.c. */
int hw_hnpm_buf_append(char **buf, size_t *len, size_t *cap, const char *data, size_t n) {
	if (n == 0) {
		if (*buf) return 0;
	}
	if (!data && n) return -1;
	if (*len >= HNPM_BUF_MAX || n >= HNPM_BUF_MAX - *len) return -1;
	size_t need = *len + n + 1;
	if (need > *cap) {
		size_t ncap = *cap ? *cap : 512;
		while (ncap < need) ncap *= 2; /* need <= HNPM_BUF_MAX, so this cannot wrap */
		char *nb = realloc(*buf, ncap);
		if (!nb) return -1;
		*buf = nb;
		*cap = ncap;
	}
	if (n) memcpy(*buf + *len, data, n);
	*len += n;
	(*buf)[*len] = '\0';
	return 0;
}

static int buf_append_bytes(char **buf, size_t *len, size_t *cap, const char *data, size_t n) {
	return hw_hnpm_buf_append(buf, len, cap, data, n);
}

static int json_extract_bool_field(const char *json, const char *key, int *out_val) {
	char needle[128];
	size_t klen = strlen(key);
	if (klen + 3 > sizeof(needle)) return -1;
	needle[0] = '"';
	memcpy(needle + 1, key, klen);
	needle[1 + klen] = '"';
	needle[2 + klen] = '\0';
	const char *p = strstr(json, needle);
	if (!p) return -1;
	p += klen + 2;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p != ':') return -1;
	p++;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (strncmp(p, "true", 4) == 0) {
		*out_val = 1;
		return 0;
	}
	if (strncmp(p, "false", 5) == 0) {
		*out_val = 0;
		return 0;
	}
	return -1;
}

int hw_hnpm_format_publish_json(const char *registry, const char *name, const char *ver, const char *tag, int is_public,
                                const char *sri, const char *sha1_hex, const char *tree_hex, const char *extra_json,
                                size_t extra_len, const char *b64, size_t b64_len, size_t tgz_len, int for_npmjs,
                                char **out_body, size_t *out_len) {
	if (!registry || !name || !ver || !tag || !sri || !sha1_hex || !b64 || !out_body || !out_len) return -1;
	*out_body = NULL;
	*out_len = 0;

	char norm_reg[256];
	if (hw_hnpm_normalize_registry_url(registry, norm_reg, sizeof(norm_reg)) != 0) return -1;
	const char *base_name = name;
	if (name[0] == '@') {
		const char *sl = strchr(name, '/');
		if (sl && sl[1]) base_name = sl + 1;
	}
	char att_name[512];
	snprintf(att_name, sizeof(att_name), "%s-%s.tgz", name, ver);
	char tarball_url[768];
	snprintf(tarball_url, sizeof(tarball_url), "%s/%s/-/%s-%s.tgz", norm_reg, name, base_name, ver);
	const char *access_str = is_public ? "public" : "restricted";

	char *body = NULL;
	size_t body_len = 0;
	size_t body_cap = 0;
	char hdr_a[1536];
	char hdr_b[1024];
	int hlen_a = 0;
	if (for_npmjs) {
		hlen_a = snprintf(hdr_a, sizeof(hdr_a),
		                  "{\"_id\":\"%s\",\"name\":\"%s\",\"access\":\"%s\",\"dist-tags\":{\"%s\":\"%s\"},"
		                  "\"versions\":{\"%s\":{\"_id\":\"%s@%s\",\"name\":\"%s\",\"version\":\"%s\","
		                  "\"dist\":{\"integrity\":\"%s\",\"shasum\":\"%s\",\"tarball\":\"%s\"}",
		                  name, name, access_str, tag, ver, ver, name, ver, name, ver, sri, sha1_hex, tarball_url);
	} else {
		hlen_a = snprintf(hdr_a, sizeof(hdr_a),
		                  "{\"_id\":\"%s\",\"name\":\"%s\",\"access\":\"%s\",\"visibility\":\"%s\","
		                  "\"dist-tags\":{\"%s\":\"%s\"},"
		                  "\"versions\":{\"%s\":{\"_id\":\"%s@%s\",\"name\":\"%s\",\"version\":\"%s\","
		                  "\"dist\":{\"integrity\":\"%s\",\"shasum\":\"%s\",\"tarball\":\"%s\"},"
		                  "\"filesTreeSha512\":\"%s\"",
		                  name, name, access_str, is_public ? "public" : "private", tag, ver, ver, name, ver, name, ver,
		                  sri, sha1_hex, tarball_url, tree_hex ? tree_hex : "");
	}
	int hlen_b = snprintf(hdr_b, sizeof(hdr_b),
	                      "}},\"_attachments\":{\"%s\":{\"content_type\":\"application/octet-stream\","
	                      "\"data\":\"",
	                      att_name);
	if (hlen_a <= 0 || (size_t)hlen_a >= sizeof(hdr_a) || hlen_b <= 0 || (size_t)hlen_b >= sizeof(hdr_b)) return -1;

	char tail[96];
	int tlen = snprintf(tail, sizeof(tail), "\",\"length\":%zu}}}", tgz_len);
	if (tlen <= 0 || (size_t)tlen >= sizeof(tail)) return -1;

	if (buf_append_bytes(&body, &body_len, &body_cap, hdr_a, (size_t)hlen_a) != 0 ||
	    (extra_json && extra_len > 0 && buf_append_bytes(&body, &body_len, &body_cap, extra_json, extra_len) != 0) ||
	    buf_append_bytes(&body, &body_len, &body_cap, hdr_b, (size_t)hlen_b) != 0 ||
	    buf_append_bytes(&body, &body_len, &body_cap, b64, b64_len) != 0 ||
	    buf_append_bytes(&body, &body_len, &body_cap, tail, (size_t)tlen) != 0) {
		free(body);
		return -1;
	}
	*out_body = body;
	*out_len = body_len;
	return 0;
}

static int push_target_reg(char targets[][256], size_t *ntargets, size_t max_targets, const char *raw) {
	if (!raw || !raw[0] || *ntargets >= max_targets) return 0;
	if (npmrc_eq_ci(raw, "both")) {
		(void)push_target_reg(targets, ntargets, max_targets, HW_NPM_DEFAULT_REGISTRY);
		(void)push_target_reg(targets, ntargets, max_targets, HW_NPM_UPSTREAM_REGISTRY);
		return 0;
	}
	char norm[256];
	if (hw_hnpm_normalize_registry_url(raw, norm, sizeof(norm)) != 0) return -1;
	for (size_t i = 0; i < *ntargets; i++) {
		if (npmrc_eq_ci(targets[i], norm)) return 0;
	}
	snprintf(targets[*ntargets], 256, "%s", norm);
	(*ntargets)++;
	return 0;
}

static int add_target_regs_csv(char targets[][256], size_t *ntargets, size_t max_targets, const char *csv) {
	if (!csv || !csv[0]) return 0;
	const char *p = csv;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		if (!*p) break;
		const char *end = p;
		while (*end && *end != ',') end++;
		char item[256];
		size_t len = (size_t)(end - p);
		while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) len--;
		if (len > 0 && len < sizeof(item)) {
			memcpy(item, p, len);
			item[len] = '\0';
			if (push_target_reg(targets, ntargets, max_targets, item) != 0) return -1;
		}
		p = end;
	}
	return 0;
}

static int is_npmjs_registry(const char *reg) {
	char hk[300];
	if (hw_hnpm_registry_host_key(reg, hk, sizeof(hk)) != 0) return 0;
	return npmrc_eq_ci(hk, "//registry.npmjs.org/");
}

static int build_tgz_payload(const pack_list *pl, uint8_t **out_tgz, size_t *out_len, char sri[HW_SRI_MAX_LEN],
                             char sha1_hex[HW_SHA1_LEN * 2 + 1], char **out_b64, size_t *out_b64_len) {
	hw_estargz_index idx;
	memset(&idx, 0, sizeof(idx));
	const char *const *cpaths = (const char *const *)pl->paths;
	const uint8_t *const *ccont = (const uint8_t *const *)pl->contents;
	if (hw_estargz_build_tar_gz(cpaths, ccont, pl->sizes, pl->count, out_tgz, out_len, &idx) != 0) {
		return -1;
	}
	uint8_t tgz_sha512[HW_SHA512_LEN];
	hw_sha512(*out_tgz, *out_len, tgz_sha512);
	hw_sri_format_sha512(tgz_sha512, sri, HW_SRI_MAX_LEN);
	uint8_t tgz_sha1[HW_SHA1_LEN];
	hw_sha1(*out_tgz, *out_len, tgz_sha1);
	bytes_to_hex_lower(tgz_sha1, HW_SHA1_LEN, sha1_hex);
	size_t b64_cap = HW_BASE64_LEN(*out_len);
	char *b64 = malloc(b64_cap);
	if (!b64) {
		hw_estargz_index_clear(&idx);
		free(*out_tgz);
		*out_tgz = NULL;
		return -1;
	}
	hw_base64_encode(*out_tgz, *out_len, b64, b64_cap);
	hw_estargz_index_clear(&idx);
	*out_b64 = b64;
	*out_b64_len = strlen(b64);
	return 0;
}

static void print_publish_usage(FILE *out) {
	fprintf(out,
	        "usage: holywisp pm publish [dir] [options]\n"
	        "\n"
	        "options:\n"
	        "  -h, --help                    show this help message and exit\n"
	        "  --registry <url|alias>        target registry (pm, npmjs, both, or URL; comma-separated)\n"
	        "  --both                        publish to both pm.eli.gift and registry.npmjs.org\n"
	        "  --also-npmjs                  also publish to registry.npmjs.org\n"
	        "  --tag <name>                  dist-tag to assign (default: latest; nightly with --nightly)\n"
	        "  --nightly                     compute <version>-nightly.<YYYYMMDDHHMM>.g<sha>\n"
	        "  --no-nightly                  publish exact package.json version\n"
	        "  --access <public|restricted>  set package visibility (--public / --private aliases)\n"
	        "  --otp <code>                  2FA OTP sent in npm-otp header\n"
	        "  --dry-run                     pack and resolve target/auth without publishing\n"
	        "  --json                        print machine-readable JSON output\n");
}

static int publish_git_short_sha(const char *dir, char *out, size_t out_cap) {
	if (!out || out_cap < 8) return -1;
	snprintf(out, out_cap, "0000000");
	if (!dir || !dir[0]) return -1;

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
		close(pfd[1]);
		int devnull = open("/dev/null", O_WRONLY);
		if (devnull >= 0) {
			dup2(devnull, STDERR_FILENO);
			close(devnull);
		}
		char git_cmd[] = "git";
		char c_opt[] = "-C";
		char rp[] = "rev-parse";
		char sh[] = "--short";
		char head[] = "HEAD";
		char *argv_g[] = {git_cmd, c_opt, (char *)dir, rp, sh, head, NULL};
		execvp("git", argv_g);
		_exit(127);
	}
	close(pfd[1]);
	char buf[64];
	ssize_t total = 0;
	while (total < (ssize_t)sizeof(buf) - 1) {
		ssize_t n = read(pfd[0], buf + total, sizeof(buf) - 1 - (size_t)total);
		if (n < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (n == 0) break;
		total += n;
	}
	close(pfd[0]);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
	if (!WIFEXITED(st) || WEXITSTATUS(st) != 0 || total <= 0) return -1;
	buf[total] = '\0';
	npmrc_trim(buf);
	size_t blen = strlen(buf);
	if (blen < 4 || blen >= out_cap) return -1;
	for (size_t i = 0; i < blen; i++) {
		if (!isxdigit((unsigned char)buf[i])) return -1;
	}
	memcpy(out, buf, blen + 1);
	return 0;
}

int hw_hnpm_format_nightly_version(const char *base_ver, time_t now, const char *short_sha, char *out, size_t out_cap) {
	if (!base_ver || !base_ver[0] || !out || out_cap == 0) return -1;
	const char *sha = (short_sha && short_sha[0]) ? short_sha : "0000000";
	const char *existing = strstr(base_ver, "-nightly.");
	size_t base_len = existing ? (size_t)(existing - base_ver) : strlen(base_ver);
	if (base_len == 0 || base_len >= 96) return -1;
	char base_clean[96];
	memcpy(base_clean, base_ver, base_len);
	base_clean[base_len] = '\0';

	struct tm gmt;
	if (!gmtime_r(&now, &gmt)) return -1;
	char ts[32];
	if (strftime(ts, sizeof(ts), "%Y%m%d%H%M", &gmt) == 0) return -1;

	int n = snprintf(out, out_cap, "%s-nightly.%s.g%s", base_clean, ts, sha);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

static int cmd_json_append_escaped(char **buf, size_t *len, size_t *cap, const char *s) {
	static const char HEX[] = "0123456789abcdef";
	const unsigned char *p = (const unsigned char *)s;
	while (*p) {
		const unsigned char *run = p;
		while (*p) {
			unsigned char c = *p;
			if (c < 0x20 || c == '"' || c == '\\') break;
			p++;
		}
		if (p > run && buf_append_bytes(buf, len, cap, (const char *)run, (size_t)(p - run)) != 0) return -1;
		if (!*p) break;
		unsigned char c = *p++;
		switch (c) {
		case '"':
			if (buf_append_bytes(buf, len, cap, "\\\"", 2) != 0) return -1;
			break;
		case '\\':
			if (buf_append_bytes(buf, len, cap, "\\\\", 2) != 0) return -1;
			break;
		case '\n':
			if (buf_append_bytes(buf, len, cap, "\\n", 2) != 0) return -1;
			break;
		case '\r':
			if (buf_append_bytes(buf, len, cap, "\\r", 2) != 0) return -1;
			break;
		case '\t':
			if (buf_append_bytes(buf, len, cap, "\\t", 2) != 0) return -1;
			break;
		default: {
			char esc[6] = {'\\', 'u', '0', '0', HEX[(c >> 4) & 0x0f], HEX[c & 0x0f]};
			if (buf_append_bytes(buf, len, cap, esc, 6) != 0) return -1;
			break;
		}
		}
	}
	return 0;
}

static size_t cmd_json_skip_ws(const char *s, size_t pos, size_t len) {
	while (pos < len && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) pos++;
	return pos;
}

static int cmd_json_skip_string(const char *s, size_t pos, size_t len, size_t *out_end) {
	if (pos >= len || s[pos] != '"') return -1;
	pos++;
	while (pos < len) {
		if (s[pos] == '\\') {
			pos++;
			if (pos >= len) return -1;
			pos++;
			continue;
		}
		if (s[pos] == '"') {
			*out_end = pos + 1;
			return 0;
		}
		pos++;
	}
	return -1;
}

static int cmd_json_skip_value(const char *s, size_t pos, size_t len, size_t *out_end) {
	pos = cmd_json_skip_ws(s, pos, len);
	if (pos >= len) return -1;
	if (s[pos] == '"') return cmd_json_skip_string(s, pos, len, out_end);
	if (s[pos] == '{' || s[pos] == '[') {
		int depth = 0;
		while (pos < len) {
			if (s[pos] == '"') {
				if (cmd_json_skip_string(s, pos, len, &pos) != 0) return -1;
				continue;
			}
			if (s[pos] == '{' || s[pos] == '[') {
				depth++;
			} else if (s[pos] == '}' || s[pos] == ']') {
				depth--;
				if (depth == 0) {
					*out_end = pos + 1;
					return 0;
				}
			}
			pos++;
		}
		return -1;
	}
	while (pos < len && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' && s[pos] != ' ' && s[pos] != '\t' &&
	       s[pos] != '\r' && s[pos] != '\n') {
		pos++;
	}
	*out_end = pos;
	return 0;
}

int hw_hnpm_rewrite_pkg_json_version(const char *json, size_t len, const char *new_ver, uint8_t **out, size_t *out_len) {
	if (!json || !new_ver || !out) return -1;
	size_t pos = cmd_json_skip_ws(json, 0, len);
	if (pos >= len || json[pos] != '{') return -1;
	pos++;
	size_t val_start = 0, val_end = 0;
	int found = 0;
	for (;;) {
		pos = cmd_json_skip_ws(json, pos, len);
		if (pos >= len || json[pos] == '}') break;
		size_t kstart = pos, kend = 0;
		if (cmd_json_skip_string(json, pos, len, &kend) != 0) return -1;
		size_t klen = kend - kstart;
		int is_version = (klen == 9 && memcmp(json + kstart, "\"version\"", 9) == 0);
		pos = cmd_json_skip_ws(json, kend, len);
		if (pos >= len || json[pos] != ':') return -1;
		pos = cmd_json_skip_ws(json, pos + 1, len);
		if (is_version) {
			if (pos >= len || json[pos] != '"') return -1;
			val_start = pos;
			if (cmd_json_skip_string(json, pos, len, &val_end) != 0) return -1;
			found = 1;
			break;
		}
		if (cmd_json_skip_value(json, pos, len, &pos) != 0) return -1;
		pos = cmd_json_skip_ws(json, pos, len);
		if (pos < len && json[pos] == ',') {
			pos++;
			continue;
		}
		if (pos < len && json[pos] == '}') break;
		return -1;
	}
	if (!found) return -1;

	char *buf = NULL;
	size_t blen = 0, bcap = 0;
	if (buf_append_bytes(&buf, &blen, &bcap, json, val_start) != 0 || buf_append_bytes(&buf, &blen, &bcap, "\"", 1) != 0 ||
	    cmd_json_append_escaped(&buf, &blen, &bcap, new_ver) != 0 ||
	    buf_append_bytes(&buf, &blen, &bcap, "\"", 1) != 0 ||
	    buf_append_bytes(&buf, &blen, &bcap, json + val_end, len - val_end) != 0) {
		free(buf);
		return -1;
	}
	*out = (uint8_t *)buf;
	if (out_len) *out_len = blen;
	return 0;
}

static int npm_b32_val(unsigned char c) {
	if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
	if (c >= 'a' && c <= 'z') return (int)(c - 'a');
	if (c >= '2' && c <= '7') return (int)(26 + (c - '2'));
	return -1;
}

static void npm_hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len,
                          uint8_t out[HW_SHA1_LEN]) {
	uint8_t k_block[64];
	memset(k_block, 0, sizeof(k_block));
	if (key_len > 64) {
		hw_sha1(key, key_len, k_block);
	} else if (key_len > 0) {
		memcpy(k_block, key, key_len);
	}
	uint8_t buf[64 + 64];
	for (size_t i = 0; i < 64; i++) buf[i] = k_block[i] ^ 0x36u;
	if (msg_len > 64) msg_len = 64;
	memcpy(buf + 64, msg, msg_len);
	uint8_t inner[HW_SHA1_LEN];
	hw_sha1(buf, 64 + msg_len, inner);
	for (size_t i = 0; i < 64; i++) buf[i] = k_block[i] ^ 0x5cu;
	memcpy(buf + 64, inner, HW_SHA1_LEN);
	hw_sha1(buf, 64 + HW_SHA1_LEN, out);
	memset(k_block, 0, sizeof(k_block));
	memset(buf, 0, sizeof(buf));
	memset(inner, 0, sizeof(inner));
}

/* Compute RFC 6238 6-digit TOTP from HW_NPM_OTP_FILE or $HOME/npm-2fa.txt without
 * spawning external processes or printing the secret. */
static int npm_totp_from_file(uint64_t step_offset, char out[16]) {
	char path[PATH_MAX];
	const char *env_path = getenv("HW_NPM_OTP_FILE");
	if (env_path && env_path[0]) {
		snprintf(path, sizeof(path), "%s", env_path);
	} else {
		const char *home = getenv("HOME");
		if (!home || !home[0]) return -1;
		snprintf(path, sizeof(path), "%s/npm-2fa.txt", home);
	}
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	char raw[256];
	size_t rlen = fread(raw, 1, sizeof(raw) - 1, f);
	fclose(f);
	if (rlen == 0) {
		memset(raw, 0, sizeof(raw));
		return -1;
	}
	raw[rlen] = '\0';
	uint8_t key[128];
	size_t klen = 0;
	uint32_t acc = 0;
	int bits = 0;
	for (size_t i = 0; i < rlen && klen < sizeof(key); i++) {
		unsigned char c = (unsigned char)raw[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '-' || c == '=') continue;
		int v = npm_b32_val(c);
		if (v < 0) {
			memset(raw, 0, sizeof(raw));
			memset(key, 0, sizeof(key));
			return -1;
		}
		acc = (acc << 5) | (uint32_t)v;
		bits += 5;
		if (bits >= 8) {
			bits -= 8;
			key[klen++] = (uint8_t)((acc >> bits) & 0xffu);
		}
	}
	memset(raw, 0, sizeof(raw));
	if (klen == 0) {
		memset(key, 0, sizeof(key));
		return -1;
	}
	uint64_t step = (uint64_t)(time(NULL) / 30) + step_offset;
	uint8_t msg[8];
	for (int i = 7; i >= 0; i--) {
		msg[i] = (uint8_t)(step & 0xffu);
		step >>= 8;
	}
	uint8_t mac[HW_SHA1_LEN];
	npm_hmac_sha1(key, klen, msg, sizeof(msg), mac);
	memset(key, 0, sizeof(key));
	uint32_t off = mac[HW_SHA1_LEN - 1] & 0x0fu;
	uint32_t bin = (((uint32_t)mac[off] & 0x7fu) << 24) | ((uint32_t)mac[off + 1] << 16) |
	               ((uint32_t)mac[off + 2] << 8) | (uint32_t)mac[off + 3];
	memset(mac, 0, sizeof(mac));
	snprintf(out, 16, "%06u", bin % 1000000u);
	return 0;
}

static int cmd_publish(int argc, char **argv) {
	const char *dir = ".";
	int force_private = 0;
	int force_public = 0;
	int also_npmjs = 0;
	int force_both = 0;
	int as_json = 0;
	int nightly = 0;
	int tag_explicit = 0;
	const char *tag = "latest";
	const char *otp = getenv("NPM_CONFIG_OTP");
	if (!otp || !otp[0]) otp = getenv("npm_config_otp");
	int dry_run = 0;
	char targets[8][256];
	size_t ntargets = 0;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			print_publish_usage(stdout);
			return 0;
		} else if (strcmp(argv[i], "--private") == 0) {
			force_private = 1;
		} else if (strcmp(argv[i], "--access=public") == 0 || strcmp(argv[i], "--public") == 0) {
			force_public = 1;
		} else if (strcmp(argv[i], "--access") == 0 && i + 1 < argc) {
			if (strcmp(argv[++i], "public") == 0) {
				force_public = 1;
			} else {
				force_private = 1;
			}
		} else if (strcmp(argv[i], "--tag") == 0 && i + 1 < argc) {
			tag = argv[++i];
			tag_explicit = 1;
		} else if (strncmp(argv[i], "--tag=", 6) == 0) {
			tag = argv[i] + 6;
			tag_explicit = 1;
		} else if (strcmp(argv[i], "--nightly") == 0) {
			nightly = 1;
		} else if (strcmp(argv[i], "--no-nightly") == 0) {
			nightly = 0;
		} else if (strcmp(argv[i], "--registry") == 0 && i + 1 < argc) {
			(void)add_target_regs_csv(targets, &ntargets, 8, argv[++i]);
		} else if (strncmp(argv[i], "--registry=", 11) == 0) {
			(void)add_target_regs_csv(targets, &ntargets, 8, argv[i] + 11);
		} else if (strcmp(argv[i], "--both") == 0) {
			force_both = 1;
		} else if (strcmp(argv[i], "--also-npmjs") == 0) {
			also_npmjs = 1;
		} else if (strcmp(argv[i], "--otp") == 0 && i + 1 < argc) {
			otp = argv[++i];
		} else if (strncmp(argv[i], "--otp=", 6) == 0) {
			otp = argv[i] + 6;
		} else if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		} else if (strcmp(argv[i], "--dry-run") == 0) {
			dry_run = 1;
		} else if (argv[i][0] == '-') {
			fprintf(stderr, "holywisp pm publish: unknown option '%s'\n", argv[i]);
			print_publish_usage(stderr);
			return 2;
		} else {
			dir = argv[i];
		}
	}

	if (ntargets == 0) {
		const char *env_multi = getenv("HW_NPM_PUBLISH_REGISTRIES");
		if (env_multi && env_multi[0]) {
			(void)add_target_regs_csv(targets, &ntargets, 8, env_multi);
		}
	}
	if (ntargets == 0) {
		const char *reg = getenv("HW_NPM_REGISTRY");
		if (!reg || !reg[0]) reg = HW_NPM_DEFAULT_REGISTRY;
		(void)push_target_reg(targets, &ntargets, 8, reg);
	}
	if (force_both) {
		(void)push_target_reg(targets, &ntargets, 8, HW_NPM_DEFAULT_REGISTRY);
		(void)push_target_reg(targets, &ntargets, 8, HW_NPM_UPSTREAM_REGISTRY);
	} else if (also_npmjs) {
		(void)push_target_reg(targets, &ntargets, 8, HW_NPM_UPSTREAM_REGISTRY);
	}

	hw_tui_ctx tui, etui;
	hw_tui_init(&tui, stdout);
	hw_tui_init(&etui, stderr);

	char pkg_json_path[1024];
	snprintf(pkg_json_path, sizeof(pkg_json_path), "%s/package.json", dir);
	size_t pkg_len = 0;
	uint8_t *pkg_raw = slurp_file(pkg_json_path, &pkg_len);
	if (!pkg_raw) {
		char emsg[1100];
		snprintf(emsg, sizeof(emsg), "cannot read %s", pkg_json_path);
		hw_tui_error(&etui, "holywisp pm publish", emsg,
		             "pass a package directory or run from a directory containing package.json");
		return 1;
	}

	char name[256] = "";
	char ver[128] = "";
	int pkg_private = 0;
	if (json_extract_str_field((const char *)pkg_raw, "name", name, sizeof(name)) != 0 || !name[0]) {
		free(pkg_raw);
		hw_tui_error(&etui, "holywisp pm publish", "missing \"name\" in package.json",
		             "add a valid \"name\" field to package.json");
		return 1;
	}
	if (json_extract_str_field((const char *)pkg_raw, "version", ver, sizeof(ver)) != 0 || !ver[0]) {
		free(pkg_raw);
		hw_tui_error(&etui, "holywisp pm publish", "missing \"version\" in package.json",
		             "add a semver \"version\" field to package.json");
		return 1;
	}
	if (nightly) {
		if (!tag_explicit) tag = "nightly";
		char short_sha[32] = "0000000";
		(void)publish_git_short_sha(dir, short_sha, sizeof(short_sha));
		char nightly_ver[128];
		if (hw_hnpm_format_nightly_version(ver, time(NULL), short_sha, nightly_ver, sizeof(nightly_ver)) != 0) {
			free(pkg_raw);
			hw_tui_error(&etui, "holywisp pm publish", "failed to compute nightly version",
			             "check package.json \"version\" length");
			return 1;
		}
		snprintf(ver, sizeof(ver), "%s", nightly_ver);
	}
	(void)json_extract_bool_field((const char *)pkg_raw, "private", &pkg_private);

	pack_files_filter pfilter;
	memset(&pfilter, 0, sizeof(pfilter));
	if (pack_parse_files_filter((const char *)pkg_raw, &pfilter) != 0) {
		free(pkg_raw);
		hw_tui_error(&etui, "holywisp pm publish", "failed to parse \"files\" in package.json",
		             "ensure \"files\" is an array of strings");
		return 1;
	}

	static const char *const meta_keys[] = {
	    "dependencies", "devDependencies", "peerDependencies", "optionalDependencies", "bin", "exports", "main",
	    "module",       "types",
	};
	char *extra_json = NULL;
	size_t extra_len = 0;
	size_t extra_cap = 0;
	for (size_t i = 0; i < sizeof(meta_keys) / sizeof(meta_keys[0]); i++) {
		char *val = NULL;
		size_t vlen = 0;
		if (json_extract_raw_field((const char *)pkg_raw, meta_keys[i], &val, &vlen) == 0 && val && vlen > 0) {
			size_t klen = strlen(meta_keys[i]);
			if (buf_append_bytes(&extra_json, &extra_len, &extra_cap, ",\"", 2) != 0 ||
			    buf_append_bytes(&extra_json, &extra_len, &extra_cap, meta_keys[i], klen) != 0 ||
			    buf_append_bytes(&extra_json, &extra_len, &extra_cap, "\":", 2) != 0 ||
			    buf_append_bytes(&extra_json, &extra_len, &extra_cap, val, vlen) != 0) {
				free(val);
				free(extra_json);
				free(pkg_raw);
				return 1;
			}
		}
		free(val);
	}
	free(pkg_raw);

	int is_public = force_private ? 0 : (force_public ? 1 : !pkg_private);

	pack_list pl;
	memset(&pl, 0, sizeof(pl));
	int wrc = pack_walk_filtered(dir, "", pfilter.has_files ? &pfilter : NULL, &pl);
	pack_files_filter_free(&pfilter);
	if (wrc != 0 || pl.count == 0) {
		free(extra_json);
		pack_list_free(&pl);
		fprintf(stderr, "holywisp publish: no files found in %s\n", dir);
		return 1;
	}

	/* For --nightly, rewrite package/package.json inside the in-memory tarball only
	 * so registry.npmjs.org accepts the publish without mutating the repo checkout. */
	if (nightly) {
		for (size_t i = 0; i < pl.count; i++) {
			if (strcmp(pl.paths[i], "package/package.json") != 0) continue;
			uint8_t *rewritten_pkg = NULL;
			size_t rewritten_len = 0;
			if (hw_hnpm_rewrite_pkg_json_version((const char *)pl.contents[i], pl.sizes[i], ver, &rewritten_pkg,
			                                     &rewritten_len) != 0) {
				free(extra_json);
				pack_list_free(&pl);
				fprintf(stderr, "holywisp publish: failed to rewrite package/package.json version for --nightly\n");
				return 1;
			}
			free(pl.contents[i]);
			pl.contents[i] = rewritten_pkg;
			pl.sizes[i] = rewritten_len;
			pl.tree[i].size = (uint64_t)rewritten_len;
			hw_sha512(rewritten_pkg, rewritten_len, pl.tree[i].sha512);
			break;
		}
	}

	/* Build npmjs tarball BEFORE appending package/.holywisp-attest.json so the
	 * public npmjs.org artifact does not carry internal attestation metadata. */
	int need_npmjs = 0;
	int need_pm = 0;
	for (size_t i = 0; i < ntargets; i++) {
		if (is_npmjs_registry(targets[i]))
			need_npmjs = 1;
		else
			need_pm = 1;
	}

	uint8_t *npm_tgz = NULL;
	size_t npm_tgz_len = 0;
	char npm_sri[HW_SRI_MAX_LEN] = "";
	char npm_sha1[HW_SHA1_LEN * 2 + 1] = "";
	char *npm_b64 = NULL;
	size_t npm_b64_len = 0;
	if (need_npmjs) {
		if (build_tgz_payload(&pl, &npm_tgz, &npm_tgz_len, npm_sri, npm_sha1, &npm_b64, &npm_b64_len) != 0) {
			free(extra_json);
			pack_list_free(&pl);
			fprintf(stderr, "holywisp publish: eStargz build failed (npmjs)\n");
			return 1;
		}
	}

	uint8_t *pm_tgz = NULL;
	size_t pm_tgz_len = 0;
	char pm_sri[HW_SRI_MAX_LEN] = "";
	char pm_sha1[HW_SHA1_LEN * 2 + 1] = "";
	char *pm_b64 = NULL;
	size_t pm_b64_len = 0;
	char tree_hex[HW_CAS_HEX_LEN] = "";
	if (need_pm) {
		uint8_t tree_sha512[HW_SHA512_LEN];
		if (hw_npm_tree_hash(pl.tree, pl.count, tree_sha512) != 0) {
			free(npm_b64);
			free(npm_tgz);
			free(extra_json);
			pack_list_free(&pl);
			fprintf(stderr, "holywisp publish: tree hash failed\n");
			return 1;
		}
		hw_cas_hex_sha512(tree_sha512, tree_hex);
		char attest_buf[512];
		int alen = snprintf(attest_buf, sizeof(attest_buf),
		                    "{\"schema\":\"holywisp-attest-v1\",\"filesTreeSha512\":\"%s\"}\n", tree_hex);
		uint8_t *attest_copy = malloc((size_t)alen + 1);
		if (!attest_copy ||
		    (memcpy(attest_copy, attest_buf, (size_t)alen + 1),
		     pack_list_push(&pl, "package/.holywisp-attest.json", attest_copy, (size_t)alen, 0644) != 0)) {
			free(attest_copy);
			free(npm_b64);
			free(npm_tgz);
			free(extra_json);
			pack_list_free(&pl);
			return 1;
		}
		if (build_tgz_payload(&pl, &pm_tgz, &pm_tgz_len, pm_sri, pm_sha1, &pm_b64, &pm_b64_len) != 0) {
			free(npm_b64);
			free(npm_tgz);
			free(extra_json);
			pack_list_free(&pl);
			fprintf(stderr, "holywisp publish: eStargz build failed\n");
			return 1;
		}
	}
	pack_list_free(&pl);

	char sz_s[32], vis_pill[64], st_pill[64], pkg_at[400], maint[160];
	size_t disp_len = need_pm ? pm_tgz_len : npm_tgz_len;
	const char *disp_sri = need_pm ? pm_sri : npm_sri;
	hw_tui_fmt_bytes((uint64_t)disp_len, sz_s, sizeof(sz_s));
	hw_tui_fmt_pill(&tui, is_public ? HW_TUI_PILL_PUBLIC : HW_TUI_PILL_PRIVATE, is_public ? "public" : "private",
	                vis_pill, sizeof(vis_pill));
	snprintf(pkg_at, sizeof(pkg_at), "%s%s@%s%s", hw_tui_cyan(&tui), name, ver, hw_tui_reset(&tui));
	hw_tui_fmt_maintainer(&tui, 1, maint, sizeof(maint));

	int all_ok = 1;
	char *results_json = NULL;
	size_t rj_len = 0, rj_cap = 0;
	if (as_json) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, "[", 1);

	if (!as_json) {
		hw_tui_fmt_pill(&tui, dry_run ? HW_TUI_PILL_INFO : HW_TUI_PILL_VERIFIED, dry_run ? "DRY-RUN" : "PUBLISH",
		                st_pill, sizeof(st_pill));
		hw_tui_section(&tui, "pm publish", st_pill);
		hw_tui_rule(&tui, 72);
		hw_tui_kv(&tui, "package", pkg_at);
		hw_tui_kv(&tui, "visibility", vis_pill);
		hw_tui_kv(&tui, "tag", tag);
		hw_tui_kv(&tui, "size", sz_s);
		hw_tui_kv(&tui, "integrity", disp_sri);
		hw_tui_kv(&tui, "maintainer", maint);
	}

	for (size_t i = 0; i < ntargets; i++) {
		const char *treg = targets[i];
		int for_npmjs = is_npmjs_registry(treg);
		char url[512] = "";
		if (hw_hnpm_build_packument_url(treg, name, url, sizeof(url)) != 0) {
			all_ok = 0;
			if (as_json) {
				char row[768];
				int rn = snprintf(
				    row, sizeof(row),
				    "%s{\"ok\":false,\"registry\":\"%s\",\"status\":0,\"error\":\"invalid package name\"}",
				    i > 0 ? "," : "", treg);
				if (rn > 0) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, row, (size_t)rn);
			} else {
				fprintf(stderr, "  [FAIL] %s: invalid package name '%s'\n", treg, name);
			}
			continue;
		}

		hw_hnpm_auth auth;
		(void)hw_hnpm_resolve_auth(treg, name, &auth);

		if (dry_run) {
			if (as_json) {
				char row[1024];
				int rn = snprintf(row, sizeof(row),
				                  "%s{\"ok\":true,\"dryRun\":true,\"registry\":\"%s\",\"url\":\"%s\","
				                  "\"authType\":\"%s\",\"authSource\":\"%s\"}",
				                  i > 0 ? "," : "", treg, url, auth.auth_type, auth.source);
				if (rn > 0) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, row, (size_t)rn);
			} else {
				char tgt_s[704];
				snprintf(tgt_s, sizeof(tgt_s), "%s (auth=%s%s%s)", url, auth.auth_type, auth.source[0] ? ":" : "",
				         auth.source);
				hw_tui_kv(&tui, "target", tgt_s);
			}
			continue;
		}

		if (strcmp(auth.auth_type, "oidc") == 0) {
			all_ok = 0;
			const char *emsg = "OIDC trusted publishing detected (ACTIONS_ID_TOKEN_REQUEST_URL); run via GitHub "
			                   "Actions npm publish --provenance or supply a token";
			if (as_json) {
				char row[1024];
				int rn = snprintf(row, sizeof(row),
				                  "%s{\"ok\":false,\"registry\":\"%s\",\"url\":\"%s\",\"authType\":\"oidc\","
				                  "\"authSource\":\"%s\",\"status\":0,\"error\":\"%s\"}",
				                  i > 0 ? "," : "", treg, url, auth.source, emsg);
				if (rn > 0) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, row, (size_t)rn);
			} else {
				fprintf(stderr, "  [OIDC] %s: %s\n", treg, emsg);
			}
			continue;
		}

		if (!auth.header_value[0]) {
			if (!for_npmjs && is_public) {
				int prc =
				    hw_hnpm_pm_publish_static(name, ver, tag, is_public, pm_tgz, pm_tgz_len, pm_sri, pm_sha1, 0);
				if (prc == 0) {
					if (as_json) {
						char row[1024];
						int rn = snprintf(row, sizeof(row),
						                  "%s{\"ok\":true,\"registry\":\"%s\",\"url\":\"%s\",\"authType\":\"cf-pages\","
						                  "\"authSource\":\"direct-pages\",\"status\":200}",
						                  i > 0 ? "," : "", treg, url);
						if (rn > 0) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, row, (size_t)rn);
					} else {
						char ok_s[704];
						snprintf(ok_s, sizeof(ok_s), "%s (direct Cloudflare Pages deploy)", url);
						hw_tui_kv(&tui, "published", ok_s);
					}
				} else {
					all_ok = 0;
					const char *emsg =
					    "direct static Cloudflare Pages deploy failed (check pm-build/pm-verify output on stderr)";
					if (as_json) {
						char row[1408];
						int rn = snprintf(row, sizeof(row),
						                  "%s{\"ok\":false,\"registry\":\"%s\",\"url\":\"%s\",\"authType\":\"cf-pages\","
						                  "\"status\":0,\"error\":\"%s\"}",
						                  i > 0 ? "," : "", treg, url, emsg);
						if (rn > 0) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, row, (size_t)rn);
					} else {
						fprintf(stderr, "  [FAIL] %s: %s\n", treg, emsg);
					}
				}
				continue;
			}
			all_ok = 0;
			const char *hint_env = for_npmjs ? "NPM_TOKEN" : "HW_NPM_TOKEN";
			char emsg[384];
			snprintf(emsg, sizeof(emsg), "missing auth token for %.280s (set %s or scoped entry in ~/.npmrc)", treg,
			         hint_env);
			if (as_json) {
				char row[1408];
				int rn = snprintf(row, sizeof(row),
				                  "%s{\"ok\":false,\"registry\":\"%s\",\"url\":\"%s\",\"authType\":\"none\","
				                  "\"status\":401,\"error\":\"%s\"}",
				                  i > 0 ? "," : "", treg, url, emsg);
				if (rn > 0) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, row, (size_t)rn);
			} else {
				fprintf(stderr, "  [FAIL] %s (HTTP 401): %s\n", treg, emsg);
			}
			continue;
		}

		char *body = NULL;
		size_t body_len = 0;
		const char *use_sri = for_npmjs ? npm_sri : pm_sri;
		const char *use_sha1 = for_npmjs ? npm_sha1 : pm_sha1;
		const char *use_b64 = for_npmjs ? npm_b64 : pm_b64;
		size_t use_b64_len = for_npmjs ? npm_b64_len : pm_b64_len;
		size_t use_tgz_len = for_npmjs ? npm_tgz_len : pm_tgz_len;
		if (hw_hnpm_format_publish_json(treg, name, ver, tag, is_public, use_sri, use_sha1, for_npmjs ? NULL : tree_hex,
		                                extra_json, extra_len, use_b64, use_b64_len, use_tgz_len, for_npmjs, &body,
		                                &body_len) != 0) {
			all_ok = 0;
			if (as_json) {
				char row[768];
				int rn = snprintf(row, sizeof(row),
				                  "%s{\"ok\":false,\"registry\":\"%s\",\"url\":\"%s\",\"status\":0,"
				                  "\"error\":\"failed to build request payload\"}",
				                  i > 0 ? "," : "", treg, url);
				if (rn > 0) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, row, (size_t)rn);
			} else {
				fprintf(stderr, "  [FAIL] %s: failed to build request payload\n", treg);
			}
			continue;
		}

		uint8_t *resp = NULL;
		size_t resp_len = 0;
		long status = 0;
		hw_hnpm_http_meta meta;
		memset(&meta, 0, sizeof(meta));
		char auto_otp[16] = "";
		const char *send_otp = (otp && otp[0]) ? otp : NULL;
		int used_auto_otp = 0;
		if (!send_otp && for_npmjs && npm_totp_from_file(0, auto_otp) == 0) {
			send_otp = auto_otp;
			used_auto_otp = 1;
		}
		int hrc = hw_hnpm_http_request_ex("PUT", url, "application/json", "application/json", auth.header_value,
		                                  send_otp, (const uint8_t *)body, body_len, &resp, &resp_len, &status, &meta);
		/* Retry once with a fresh TOTP code if npmjs rejected the current 30 s step window. */
		if (for_npmjs && meta.otp_required && (hrc != 0 || status == 401) && !(otp && otp[0])) {
			char retry_otp[16] = "";
			int have_retry = (npm_totp_from_file(0, retry_otp) == 0);
			if (have_retry && used_auto_otp && strcmp(retry_otp, auto_otp) == 0) {
				have_retry = (npm_totp_from_file(1, retry_otp) == 0);
			}
			if (have_retry) {
				free(resp);
				resp = NULL;
				resp_len = 0;
				status = 0;
				memset(&meta, 0, sizeof(meta));
				hrc = hw_hnpm_http_request_ex("PUT", url, "application/json", "application/json", auth.header_value,
				                              retry_otp, (const uint8_t *)body, body_len, &resp, &resp_len, &status,
				                              &meta);
			}
			memset(retry_otp, 0, sizeof(retry_otp));
		}
		memset(auto_otp, 0, sizeof(auto_otp));
		free(body);

		if (hrc != 0 || status < 200 || status >= 300) {
			if (!for_npmjs && is_public && (hrc != 0 || status == 0 || status == 405 || status == 502 || status == 503) &&
			    hw_hnpm_pm_publish_static(name, ver, tag, is_public, pm_tgz, pm_tgz_len, pm_sri, pm_sha1, 0) == 0) {
				if (as_json) {
					char row[1024];
					int rn = snprintf(row, sizeof(row),
					                  "%s{\"ok\":true,\"registry\":\"%s\",\"url\":\"%s\",\"authType\":\"cf-pages\","
					                  "\"authSource\":\"direct-pages\",\"status\":200}",
					                  i > 0 ? "," : "", treg, url);
					if (rn > 0) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, row, (size_t)rn);
				} else {
					char ok_s[704];
					snprintf(ok_s, sizeof(ok_s), "%s (direct Cloudflare Pages deploy)", url);
					hw_tui_kv(&tui, "published", ok_s);
				}
				free(resp);
				continue;
			}
			all_ok = 0;
			char snippet[257] = "";
			if (resp && resp_len > 0) {
				size_t sl = resp_len > 220 ? 220 : resp_len;
				for (size_t j = 0; j < sl; j++) {
					unsigned char c = resp[j];
					snippet[j] = (c == '"' || c == '\\' || c < 0x20) ? ' ' : (char)c;
				}
				snippet[sl] = '\0';
			}
			if (as_json) {
				char row[1400];
				int rn = snprintf(row, sizeof(row),
				                  "%s{\"ok\":false,\"registry\":\"%s\",\"url\":\"%s\",\"authType\":\"%s\","
				                  "\"authSource\":\"%s\",\"status\":%ld,\"otpRequired\":%s,\"error\":\"%s\"}",
				                  i > 0 ? "," : "", treg, url, auth.auth_type, auth.source, status,
				                  meta.otp_required ? "true" : "false", snippet[0] ? snippet : "request failed");
				if (rn > 0) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, row, (size_t)rn);
			} else {
				fprintf(stderr, "  [FAIL] %s (HTTP %ld)%s%s\n", url, status, snippet[0] ? ": " : "", snippet);
				if (meta.otp_required) {
					fprintf(stderr, "         hint: registry requires 2FA OTP; retry with --otp <code>\n");
				}
			}
		} else {
			if (as_json) {
				char *esc_notice = NULL;
				size_t en_len = 0, en_cap = 0;
				if (meta.npm_notice[0]) {
					(void)cmd_json_append_escaped(&esc_notice, &en_len, &en_cap, meta.npm_notice);
				}
				char row[1024];
				int rn = snprintf(row, sizeof(row),
				                  "%s{\"ok\":true,\"registry\":\"%s\",\"url\":\"%s\",\"authType\":\"%s\","
				                  "\"authSource\":\"%s\",\"status\":%ld%s",
				                  i > 0 ? "," : "", treg, url, auth.auth_type, auth.source, status,
				                  status == 202 ? ",\"accepted\":true" : "");
				if (rn > 0) (void)buf_append_bytes(&results_json, &rj_len, &rj_cap, row, (size_t)rn);
				if (esc_notice) {
					(void)buf_append_bytes(&results_json, &rj_len, &rj_cap, ",\"notice\":\"", 11);
					(void)buf_append_bytes(&results_json, &rj_len, &rj_cap, esc_notice, en_len);
					(void)buf_append_bytes(&results_json, &rj_len, &rj_cap, "\"", 1);
					free(esc_notice);
				}
				(void)buf_append_bytes(&results_json, &rj_len, &rj_cap, "}", 1);
			} else {
				char ok_s[768];
				if (status == 202) {
					snprintf(ok_s, sizeof(ok_s), "%s (HTTP 202 Accepted, processing asynchronously, %s)", url,
					         auth.source);
				} else {
					snprintf(ok_s, sizeof(ok_s), "%s (HTTP %ld, %s)", url, status, auth.source);
				}
				hw_tui_kv(&tui, "published", ok_s);
				if (meta.npm_notice[0]) {
					hw_tui_kv(&tui, "notice", meta.npm_notice);
				}
			}
			if (!for_npmjs) {
				char ev[512];
				snprintf(ev, sizeof(ev), "%s@%s (%s, tag=%.64s)", name, ver, is_public ? "public" : "private", tag);
				hw_hnpm_notify_lil_xan("publish", ev);
			}
		}
		free(resp);
	}

	free(extra_json);
	free(npm_b64);
	free(npm_tgz);
	free(pm_b64);
	free(pm_tgz);

	if (as_json) {
		(void)buf_append_bytes(&results_json, &rj_len, &rj_cap, "]", 1);
		printf("{\"ok\":%s,\"dryRun\":%s,\"name\":\"%s\",\"version\":\"%s\",\"tag\":\"%s\",\"access\":\"%s\","
		       "\"results\":%s}\n",
		       all_ok ? "true" : "false", dry_run ? "true" : "false", name, ver, tag,
		       is_public ? "public" : "restricted", results_json ? results_json : "[]");
		free(results_json);
		return all_ok ? 0 : 1;
	}
	if (dry_run) hw_tui_hint(&tui, "re-run without --dry-run to publish to the listed registries");
	return all_ok ? 0 : 1;
}

static int cmd_whoami(int argc, char **argv) {
	const char *reg = HW_NPM_UPSTREAM_REGISTRY;
	int as_json = 0;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--registry") == 0 && i + 1 < argc) {
			reg = argv[++i];
		} else if (strncmp(argv[i], "--registry=", 11) == 0) {
			reg = argv[i] + 11;
		} else if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		}
	}
	char norm[256];
	if (hw_hnpm_normalize_registry_url(reg, norm, sizeof(norm)) != 0) {
		fprintf(stderr, "holywisp npm whoami: invalid registry '%s'\n", reg);
		return 2;
	}
	hw_hnpm_auth auth;
	(void)hw_hnpm_resolve_auth(norm, NULL, &auth);
	if (!auth.header_value[0]) {
		if (as_json) {
			printf("{\"ok\":false,\"registry\":\"%s\",\"authType\":\"%s\",\"status\":401,"
			       "\"error\":\"no credentials found\"}\n",
			       norm, auth.auth_type);
		} else {
			fprintf(stderr, "holywisp npm whoami: no credentials found for %s\n", norm);
		}
		return 1;
	}
	char url[512];
	snprintf(url, sizeof(url), "%s/-/whoami", norm);
	uint8_t *resp = NULL;
	size_t resp_len = 0;
	long status = 0;
	hw_hnpm_http_meta meta;
	int rc = hw_hnpm_http_request_ex("GET", url, NULL, "application/json", auth.header_value, NULL, NULL, 0, &resp,
	                                 &resp_len, &status, &meta);
	char user[256] = "";
	if (rc == 0 && status >= 200 && status < 300 && resp) {
		(void)extract_json_str((const char *)resp, "username", user, sizeof(user));
		if (as_json) {
			printf("{\"ok\":true,\"registry\":\"%s\",\"username\":\"%s\",\"authType\":\"%s\","
			       "\"authSource\":\"%s\",\"status\":%ld}\n",
			       norm, user, auth.auth_type, auth.source, status);
		} else {
			printf("%s\n", user[0] ? user : "(authenticated)");
		}
		free(resp);
		return 0;
	}
	if (as_json) {
		printf("{\"ok\":false,\"registry\":\"%s\",\"authType\":\"%s\",\"authSource\":\"%s\","
		       "\"status\":%ld,\"otpRequired\":%s}\n",
		       norm, auth.auth_type, auth.source, status, meta.otp_required ? "true" : "false");
	} else {
		fprintf(stderr, "holywisp npm whoami: %s returned HTTP %ld\n", url, status);
	}
	free(resp);
	return 1;
}

static int cmd_login(int argc, char **argv) {
	const char *reg = HW_NPM_UPSTREAM_REGISTRY;
	const char *token = NULL;
	const char *username = NULL;
	const char *password = NULL;
	const char *otp = getenv("NPM_CONFIG_OTP");
	if (!otp || !otp[0]) otp = getenv("npm_config_otp");
	int token_stdin = 0;
	int save = 1;
	int as_json = 0;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--registry") == 0 && i + 1 < argc) {
			reg = argv[++i];
		} else if (strncmp(argv[i], "--registry=", 11) == 0) {
			reg = argv[i] + 11;
		} else if (strcmp(argv[i], "--token") == 0 && i + 1 < argc) {
			token = argv[++i];
		} else if (strncmp(argv[i], "--token=", 8) == 0) {
			token = argv[i] + 8;
		} else if (strcmp(argv[i], "--token-stdin") == 0) {
			token_stdin = 1;
		} else if (strcmp(argv[i], "--username") == 0 && i + 1 < argc) {
			username = argv[++i];
		} else if (strncmp(argv[i], "--username=", 11) == 0) {
			username = argv[i] + 11;
		} else if (strcmp(argv[i], "--password") == 0 && i + 1 < argc) {
			password = argv[++i];
		} else if (strncmp(argv[i], "--password=", 11) == 0) {
			password = argv[i] + 11;
		} else if (strcmp(argv[i], "--otp") == 0 && i + 1 < argc) {
			otp = argv[++i];
		} else if (strncmp(argv[i], "--otp=", 6) == 0) {
			otp = argv[i] + 6;
		} else if (strcmp(argv[i], "--no-save") == 0) {
			save = 0;
		} else if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
		}
	}

	char norm[256];
	if (hw_hnpm_normalize_registry_url(reg, norm, sizeof(norm)) != 0) {
		fprintf(stderr, "holywisp npm login: invalid registry '%s'\n", reg);
		return 2;
	}

	char stdin_tok[512] = "";
	if (token_stdin) {
		if (!fgets(stdin_tok, sizeof(stdin_tok), stdin)) {
			fprintf(stderr, "holywisp npm login: no token read from stdin\n");
			return 1;
		}
		npmrc_trim(stdin_tok);
		token = stdin_tok;
	}

	/* 1. Token path (first-class, verified via /-/whoami, never echoed). */
	if (token && token[0]) {
		char auth_hdr[600];
		snprintf(auth_hdr, sizeof(auth_hdr), "Bearer %s", token);
		char url[512];
		snprintf(url, sizeof(url), "%s/-/whoami", norm);
		uint8_t *resp = NULL;
		size_t resp_len = 0;
		long status = 0;
		hw_hnpm_http_meta meta;
		int rc = hw_hnpm_http_request_ex("GET", url, NULL, "application/json", auth_hdr, NULL, NULL, 0, &resp,
		                                 &resp_len, &status, &meta);
		char user[256] = "";
		if (rc != 0 || status < 200 || status >= 300) {
			if (as_json) {
				printf("{\"ok\":false,\"mode\":\"token\",\"registry\":\"%s\",\"status\":%ld,"
				       "\"error\":\"token verification failed\"}\n",
				       norm, status);
			} else {
				fprintf(stderr, "holywisp npm login: token rejected by %s (HTTP %ld)\n", url, status);
			}
			free(resp);
			return 1;
		}
		if (resp) (void)extract_json_str((const char *)resp, "username", user, sizeof(user));
		free(resp);
		if (save && hw_hnpm_write_npmrc_auth(norm, token) != 0) {
			fprintf(stderr, "holywisp npm login: failed to write credentials to userconfig\n");
			return 1;
		}
		if (as_json) {
			printf("{\"ok\":true,\"mode\":\"token\",\"registry\":\"%s\",\"username\":\"%s\",\"persisted\":%s}\n", norm,
			       user, save ? "true" : "false");
		} else {
			printf("Logged in to %s as %s%s\n", norm, user[0] ? user : "(authenticated)",
			       save ? " (saved to userconfig, mode 0600)" : "");
		}
		return 0;
	}

	/* 2. CouchDB username/password + optional npm-otp header. */
	if (username && username[0] && password && password[0]) {
		char url[512];
		snprintf(url, sizeof(url), "%s/-/user/org.couchdb.user:%s", norm, username);
		char body[1024];
		int blen = snprintf(body, sizeof(body),
		                    "{\"_id\":\"org.couchdb.user:%s\",\"name\":\"%s\",\"password\":\"%s\","
		                    "\"type\":\"user\",\"roles\":[]}",
		                    username, username, password);
		if (blen <= 0 || (size_t)blen >= sizeof(body)) return 1;
		uint8_t *resp = NULL;
		size_t resp_len = 0;
		long status = 0;
		hw_hnpm_http_meta meta;
		int rc = hw_hnpm_http_request_ex("PUT", url, "application/json", "application/json", NULL,
		                                 (otp && otp[0]) ? otp : NULL, (const uint8_t *)body, (size_t)blen, &resp,
		                                 &resp_len, &status, &meta);
		char ret_tok[512] = "";
		if (rc == 0 && status >= 200 && status < 300 && resp) {
			(void)extract_json_str((const char *)resp, "token", ret_tok, sizeof(ret_tok));
		}
		free(resp);
		if (!ret_tok[0]) {
			if (as_json) {
				printf("{\"ok\":false,\"mode\":\"couchdb\",\"registry\":\"%s\",\"status\":%ld,"
				       "\"otpRequired\":%s}\n",
				       norm, status, meta.otp_required ? "true" : "false");
			} else {
				fprintf(stderr, "holywisp npm login: CouchDB login to %s failed (HTTP %ld)%s\n", norm, status,
				        meta.otp_required ? " (OTP required: retry with --otp <code>)" : "");
			}
			return 1;
		}
		if (save && hw_hnpm_write_npmrc_auth(norm, ret_tok) != 0) {
			memset(ret_tok, 0, sizeof(ret_tok));
			fprintf(stderr, "holywisp npm login: failed to write credentials to userconfig\n");
			return 1;
		}
		memset(ret_tok, 0, sizeof(ret_tok));
		if (as_json) {
			printf("{\"ok\":true,\"mode\":\"couchdb\",\"registry\":\"%s\",\"username\":\"%s\",\"persisted\":%s}\n",
			       norm, username, save ? "true" : "false");
		} else {
			printf("Logged in to %s as %s%s\n", norm, username, save ? " (saved to userconfig, mode 0600)" : "");
		}
		return 0;
	}

	/* 3. Official web-login session initiation (POST /-/v1/login).
	 * Note: https://www.npmjs.com/login is behind Cloudflare challenge (HTTP 403
	 * cf-mitigated: challenge), so headless form POST is not supported here. */
	char host[128] = "devbox";
	(void)gethostname(host, sizeof(host) - 1);
	char url[512];
	snprintf(url, sizeof(url), "%s/-/v1/login", norm);
	char body[256];
	int blen = snprintf(body, sizeof(body), "{\"hostname\":\"%s\"}", host);
	uint8_t *resp = NULL;
	size_t resp_len = 0;
	long status = 0;
	hw_hnpm_http_meta meta;
	int rc = hw_hnpm_http_request_ex("POST", url, "application/json", "application/json", NULL, NULL,
	                                 (const uint8_t *)body, (size_t)blen, &resp, &resp_len, &status, &meta);
	char login_url[512] = "";
	char done_url[512] = "";
	if (rc == 0 && status >= 200 && status < 300 && resp) {
		(void)extract_json_str((const char *)resp, "loginUrl", login_url, sizeof(login_url));
		(void)extract_json_str((const char *)resp, "doneUrl", done_url, sizeof(done_url));
	}
	free(resp);
	if (login_url[0]) {
		if (as_json) {
			printf("{\"ok\":true,\"mode\":\"web\",\"registry\":\"%s\",\"loginUrl\":\"%s\",\"doneUrl\":\"%s\"}\n", norm,
			       login_url, done_url);
		} else {
			printf("Open %s in a browser to complete login.\n", login_url);
			if (done_url[0]) printf("doneUrl: %s\n", done_url);
		}
		return 0;
	}
	if (as_json) {
		printf("{\"ok\":false,\"mode\":\"web\",\"registry\":\"%s\",\"status\":%ld,"
		       "\"error\":\"web login unavailable; pass --token or --token-stdin\"}\n",
		       norm, status);
	} else {
		fprintf(stderr,
		        "holywisp npm login: %s returned HTTP %ld; https://www.npmjs.com/login is gated by Cloudflare "
		        "challenge. Use --token <tok> or --token-stdin.\n",
		        url, status);
	}
	return 1;
}

static int cmd_logout(int argc, char **argv) {
	const char *reg = HW_NPM_UPSTREAM_REGISTRY;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--registry") == 0 && i + 1 < argc) {
			reg = argv[++i];
		} else if (strncmp(argv[i], "--registry=", 11) == 0) {
			reg = argv[i] + 11;
		}
	}
	char norm[256];
	if (hw_hnpm_normalize_registry_url(reg, norm, sizeof(norm)) != 0) {
		fprintf(stderr, "holywisp npm logout: invalid registry '%s'\n", reg);
		return 2;
	}
	hw_hnpm_auth auth;
	if (hw_hnpm_resolve_auth(norm, NULL, &auth) == 0 && strcmp(auth.auth_type, "bearer") == 0 && auth.token[0]) {
		char url[800];
		snprintf(url, sizeof(url), "%s/-/user/token/%s", norm, auth.token);
		uint8_t *resp = NULL;
		size_t resp_len = 0;
		long status = 0;
		(void)hw_hnpm_http_request_ex("DELETE", url, NULL, "application/json", auth.header_value, NULL, NULL, 0, &resp,
		                              &resp_len, &status, NULL);
		free(resp);
	}
	if (hw_hnpm_remove_npmrc_auth(norm) != 0) {
		fprintf(stderr, "holywisp npm logout: failed to update userconfig\n");
		return 1;
	}
	printf("Logged out from %s\n", norm);
	return 0;
}

static int cmd_pkg(int argc, char **argv) {
	const char *sub = (argc >= 2) ? argv[1] : "browse";
	const char *reg = getenv("HW_NPM_REGISTRY");
	if (!reg || !reg[0]) reg = HW_NPM_DEFAULT_REGISTRY;
	size_t rlen = strlen(reg);
	const char *slash = (rlen > 0 && reg[rlen - 1] == '/') ? "" : "/";
	char tok[256] = "";
	(void)hw_hnpm_load_token(tok, sizeof(tok));

	if (strcmp(sub, "prune") == 0) {
		char cas_dir[512] = "";
		if (hw_hnpm_cas_root(cas_dir, sizeof(cas_dir)) != 0) {
			fprintf(stderr, "holywisp pkg prune: HOME not set\n");
			return 1;
		}
		printf("holywisp pkg prune: CAS root %s checked\n", cas_dir);
		return 0;
	}

	char url[512];
	if (strcmp(sub, "info") == 0 && argc >= 3) {
		uint8_t *resp = NULL;
		size_t resp_len = 0;
		long status = 0;
		int from_catalog = 0;
		if (hw_hnpm_fetch_packument_catalog_first(argv[2], tok[0] ? tok : NULL, &resp, &resp_len, &status,
		                                          &from_catalog) != 0 ||
		    status < 200 || status >= 300) {
			fprintf(stderr, "holywisp pkg info: %s not found in catalog (%s) or npmjs (HTTP %ld)\n", argv[2], reg,
			        status);
			free(resp);
			return 1;
		}
		if (resp && resp_len > 0) {
			fwrite(resp, 1, resp_len, stdout);
			if (resp[resp_len - 1] != '\n') putchar('\n');
		}
		free(resp);
		return 0;
	} else if (strcmp(sub, "search") == 0 && argc >= 3) {
		if (hw_hnpm_build_search_url(reg, argv[2], url, sizeof(url)) != 0) {
			fprintf(stderr, "holywisp pkg search: invalid query or registry URL\n");
			return 2;
		}
	} else if (strcmp(sub, "browse") == 0) {
		snprintf(url, sizeof(url), "%s%s-/v1/catalog", reg, slash);
	} else {
		fprintf(stderr, "usage: holywisp pkg <browse|info <pkg>|search <query>|prune>\n");
		return 2;
	}

	uint8_t *resp = NULL;
	size_t resp_len = 0;
	long status = 0;
	if (hw_hnpm_http_get_accept(url, "application/json", tok[0] ? tok : NULL, &resp, &resp_len, &status) != 0 ||
	    status < 200 || status >= 300) {
		fprintf(stderr, "holywisp pkg %s: %s returned HTTP %ld\n", sub, url, status);
		free(resp);
		return 1;
	}
	if (resp && resp_len > 0) {
		fwrite(resp, 1, resp_len, stdout);
		if (resp[resp_len - 1] != '\n') putchar('\n');
	}
	free(resp);
	return 0;
}

static int hnpm_mkdir_p(const char *path) {
	if (!path || !path[0]) return -1;
	char tmp[1024];
	int n = snprintf(tmp, sizeof(tmp), "%s", path);
	if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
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

static int hnpm_rm_rf(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return (errno == ENOENT) ? 0 : -1;
	if (!S_ISDIR(st.st_mode)) return unlink(path);
	DIR *d = opendir(path);
	if (!d) return -1;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
		char child[1024];
		int n = snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
		if (n > 0 && (size_t)n < sizeof(child)) (void)hnpm_rm_rf(child);
	}
	closedir(d);
	return rmdir(path);
}

static void hnpm_split_spec(const char *spec, char *name, size_t name_cap, char *range, size_t range_cap) {
	name[0] = '\0';
	snprintf(range, range_cap, "latest");
	if (!spec || !spec[0]) return;
	const char *at = (spec[0] == '@') ? strchr(spec + 1, '@') : strchr(spec, '@');
	if (at) {
		size_t nl = (size_t)(at - spec);
		if (nl >= name_cap) nl = name_cap - 1;
		memcpy(name, spec, nl);
		name[nl] = '\0';
		if (at[1]) snprintf(range, range_cap, "%s", at + 1);
	} else {
		snprintf(name, name_cap, "%s", spec);
	}
}

static int hnpm_is_safe_pkg_rel(const char *p) {
	if (!p || !p[0] || p[0] == '/' || strstr(p, "..") != NULL) return 0;
	for (const char *s = p; *s; s++) {
		if (*s == '\\' || *s == '\r' || *s == '\n') return 0;
	}
	return 1;
}

static int hnpm_dir_in_path(const char *dir) {
	if (!dir || !dir[0]) return 0;
	const char *path_env = getenv("PATH");
	if (!path_env || !path_env[0]) return 0;
	size_t dlen = strlen(dir);
	while (dlen > 1 && dir[dlen - 1] == '/') dlen--;
	const char *p = path_env;
	while (*p) {
		const char *sep = strchr(p, ':');
		size_t elen = sep ? (size_t)(sep - p) : strlen(p);
		while (elen > 1 && p[elen - 1] == '/') elen--;
		if (elen == dlen && memcmp(p, dir, dlen) == 0) return 1;
		if (!sep) break;
		p = sep + 1;
	}
	return 0;
}

static int hnpm_resolve_global_dirs(char *base_nm, size_t base_nm_cap, char *bin_dir, size_t bin_dir_cap) {
	const char *hw_home = getenv("HOLYWISP_HOME");
	const char *hw_bin = getenv("HOLYWISP_BIN_DIR");
	const char *home = getenv("HOME");
	int is_root = (geteuid() == 0);

	if (hw_home && hw_home[0]) {
		snprintf(base_nm, base_nm_cap, "%s/global/node_modules", hw_home);
	} else if (is_root && (!home || !home[0])) {
		snprintf(base_nm, base_nm_cap, "/usr/local/lib/holywisp/node_modules");
	} else if (home && home[0]) {
		snprintf(base_nm, base_nm_cap, "%s/.holywisp/global/node_modules", home);
	} else {
		return -1;
	}

	if (hw_bin && hw_bin[0]) {
		snprintf(bin_dir, bin_dir_cap, "%s", hw_bin);
	} else if (is_root) {
		snprintf(bin_dir, bin_dir_cap, "/usr/local/bin");
	} else if (home && home[0]) {
		snprintf(bin_dir, bin_dir_cap, "%s/.local/bin", home);
	} else {
		return -1;
	}
	return 0;
}

static int hnpm_verify_installed_bin(const char *link_path, char *diag, size_t diag_cap) {
	struct stat st;
	if (stat(link_path, &st) != 0 || !S_ISREG(st.st_mode)) {
		if (diag && diag_cap) snprintf(diag, diag_cap, "target missing or not a regular file");
		return -1;
	}
	if (access(link_path, X_OK) != 0) {
		if (diag && diag_cap) snprintf(diag, diag_cap, "target is not executable");
		return -1;
	}
	FILE *f = fopen(link_path, "rb");
	if (!f) {
		if (diag && diag_cap) snprintf(diag, diag_cap, "could not open installed binary");
		return -1;
	}
	unsigned char hdr[256];
	size_t n = fread(hdr, 1, sizeof(hdr), f);
	fclose(f);
	if (n < 2) {
		if (diag && diag_cap) snprintf(diag, diag_cap, "installed binary is empty");
		return -1;
	}
	if (n >= 4 && hdr[0] == 0x7f && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F') return 0;
	if (n >= 4 && ((hdr[0] == 0xfe && hdr[1] == 0xed && hdr[2] == 0xfa && (hdr[3] == 0xce || hdr[3] == 0xcf)) ||
	               ((hdr[0] == 0xce || hdr[0] == 0xcf) && hdr[1] == 0xfa && hdr[2] == 0xed && hdr[3] == 0xfe) ||
	               (hdr[0] == 0xca && hdr[1] == 0xfe && hdr[2] == 0xba && hdr[3] == 0xbe))) {
		return 0;
	}
	if (hdr[0] == 'M' && hdr[1] == 'Z') return 0;
	if (hdr[0] == '#' && hdr[1] == '!') {
		size_t line_end = 2;
		while (line_end < n && hdr[line_end] != '\n') line_end++;
		if (line_end > 2 && hdr[line_end - 1] == '\r') {
			if (diag && diag_cap) snprintf(diag, diag_cap, "shebang has CRLF line ending");
			return -1;
		}
		size_t pos = 2;
		while (pos < line_end && (hdr[pos] == ' ' || hdr[pos] == '\t')) pos++;
		char interp[256];
		size_t ii = 0;
		while (pos < line_end && hdr[pos] != ' ' && hdr[pos] != '\t' && ii + 1 < sizeof(interp)) {
			interp[ii++] = (char)hdr[pos++];
		}
		interp[ii] = '\0';
		if (!interp[0]) {
			if (diag && diag_cap) snprintf(diag, diag_cap, "empty shebang interpreter");
			return -1;
		}
		if (interp[0] == '/' && access(interp, X_OK) != 0) {
			if (diag && diag_cap) snprintf(diag, diag_cap, "shebang interpreter '%.180s' not executable", interp);
			return -1;
		}
		return 0;
	}
	if (diag && diag_cap) snprintf(diag, diag_cap, "unrecognized executable format (not ELF or #! script)");
	return -1;
}

static int hnpm_count_bins_in_json(const char *json) {
	if (!json) return 0;
	char *bin_raw = NULL;
	size_t bin_len = 0;
	if (json_extract_raw_field(json, "bin", &bin_raw, &bin_len) != 0 || !bin_raw || bin_len == 0) {
		free(bin_raw);
		return 0;
	}
	int count = 0;
	const char *p = bin_raw;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p == '"') {
		p++;
		size_t oi = 0;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1]) p++;
			oi++;
			p++;
		}
		if (oi > 0) count = 1;
	} else if (*p == '{') {
		p++;
		while (*p) {
			while (*p && *p != '"' && *p != '}') p++;
			if (*p != '"') break;
			p++;
			size_t ki = 0;
			while (*p && *p != '"') {
				if (*p == '\\' && p[1]) p++;
				ki++;
				p++;
			}
			if (*p == '"') p++;
			while (*p && *p != ':' && *p != '}') p++;
			if (*p != ':') break;
			p++;
			while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
			if (*p != '"') break;
			p++;
			size_t vi = 0;
			while (*p && *p != '"') {
				if (*p == '\\' && p[1]) p++;
				vi++;
				p++;
			}
			if (*p == '"') p++;
			if (ki > 0 && vi > 0) count++;
		}
	}
	free(bin_raw);
	return count;
}

static int hnpm_count_bins_in_pkg_dir(const char *pkg_dir) {
	if (!pkg_dir || !pkg_dir[0]) return 0;
	char pj_path[1024];
	int n = snprintf(pj_path, sizeof(pj_path), "%s/package.json", pkg_dir);
	if (n <= 0 || (size_t)n >= sizeof(pj_path)) return 0;
	size_t pjl = 0;
	uint8_t *pj = slurp_file(pj_path, &pjl);
	if (!pj) return 0;
	int count = hnpm_count_bins_in_json((const char *)pj);
	free(pj);
	return count;
}

static void hnpm_link_one_bin(const char *pkg_dir, const char *bin_dir, const char *bname, const char *brel,
                              char *summary, size_t summary_cap, int *replaced_out, char *verify_err,
                              size_t verify_err_cap) {
	if (!bname || !bname[0] || !brel || !brel[0]) return;
	const char *rel = brel;
	while (strncmp(rel, "./", 2) == 0) rel += 2;
	if (!hnpm_is_safe_pkg_rel(rel)) return;
	const char *slash = strrchr(bname, '/');
	const char *safe_bin = slash ? slash + 1 : bname;
	if (!safe_bin[0] || strcmp(safe_bin, ".") == 0 || strcmp(safe_bin, "..") == 0) return;

	char target_rel[1024];
	int tn = snprintf(target_rel, sizeof(target_rel), "%s/%s", pkg_dir, rel);
	if (tn <= 0 || (size_t)tn >= sizeof(target_rel)) return;
	char target_abs[PATH_MAX];
	if (!realpath(target_rel, target_abs)) return;
	char pkg_abs[PATH_MAX];
	if (!realpath(pkg_dir, pkg_abs)) return;
	size_t plen = strlen(pkg_abs);
	if (strncmp(target_abs, pkg_abs, plen) != 0 || target_abs[plen] != '/') return;

	(void)chmod(target_abs, 0755);
	if (hnpm_mkdir_p(bin_dir) != 0) return;
	char link_path[1024];
	int ln = snprintf(link_path, sizeof(link_path), "%s/%s", bin_dir, safe_bin);
	if (ln <= 0 || (size_t)ln >= sizeof(link_path)) return;
	struct stat existing_st;
	int existed = (lstat(link_path, &existing_st) == 0);
	(void)unlink(link_path);
	if (symlink(target_abs, link_path) == 0) {
		if (existed && replaced_out) *replaced_out = 1;
		char vdiag[256] = "";
		if (hnpm_verify_installed_bin(link_path, vdiag, sizeof(vdiag)) != 0 && verify_err && verify_err_cap > 0 &&
		    !verify_err[0]) {
			snprintf(verify_err, verify_err_cap, "%.240s: %.240s", link_path, vdiag);
		}
		if (summary && summary_cap > 0) {
			size_t cur = strlen(summary);
			if (cur + strlen(link_path) + 4 < summary_cap) {
				snprintf(summary + cur, summary_cap - cur, "%s%s", cur ? ", " : "", link_path);
			}
		}
	}
}

static void hnpm_link_pkg_bins(const char *pkg_dir, const char *pkg_name, const char *bin_dir, const char *ver_json,
                               char *summary, size_t summary_cap, int *replaced_out, char *verify_err,
                               size_t verify_err_cap) {
	if (summary && summary_cap > 0) summary[0] = '\0';
	if (replaced_out) *replaced_out = 0;
	if (verify_err && verify_err_cap > 0) verify_err[0] = '\0';
	char *bin_raw = NULL;
	size_t bin_len = 0;
	if (ver_json) (void)json_extract_raw_field(ver_json, "bin", &bin_raw, &bin_len);
	if (!bin_raw) {
		char pj_path[1024];
		int n = snprintf(pj_path, sizeof(pj_path), "%s/package.json", pkg_dir);
		if (n > 0 && (size_t)n < sizeof(pj_path)) {
			size_t pjl = 0;
			uint8_t *pj = slurp_file(pj_path, &pjl);
			if (pj) {
				(void)json_extract_raw_field((const char *)pj, "bin", &bin_raw, &bin_len);
				free(pj);
			}
		}
	}
	if (!bin_raw || bin_len == 0) {
		free(bin_raw);
		return;
	}
	const char *p = bin_raw;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p == '"') {
		p++;
		char brel[512];
		size_t oi = 0;
		while (*p && *p != '"' && oi + 1 < sizeof(brel)) {
			if (*p == '\\' && p[1]) p++;
			brel[oi++] = *p++;
		}
		brel[oi] = '\0';
		const char *unscoped = strrchr(pkg_name, '/');
		hnpm_link_one_bin(pkg_dir, bin_dir, unscoped ? unscoped + 1 : pkg_name, brel, summary, summary_cap,
		                  replaced_out, verify_err, verify_err_cap);
	} else if (*p == '{') {
		p++;
		while (*p) {
			while (*p && *p != '"' && *p != '}') p++;
			if (*p != '"') break;
			p++;
			char k[128];
			size_t ki = 0;
			while (*p && *p != '"' && ki + 1 < sizeof(k)) {
				if (*p == '\\' && p[1]) p++;
				k[ki++] = *p++;
			}
			k[ki] = '\0';
			if (*p == '"') p++;
			while (*p && *p != ':' && *p != '}') p++;
			if (*p != ':') break;
			p++;
			while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
			if (*p != '"') break;
			p++;
			char v[512];
			size_t vi = 0;
			while (*p && *p != '"' && vi + 1 < sizeof(v)) {
				if (*p == '\\' && p[1]) p++;
				v[vi++] = *p++;
			}
			v[vi] = '\0';
			if (*p == '"') p++;
			hnpm_link_one_bin(pkg_dir, bin_dir, k, v, summary, summary_cap, replaced_out, verify_err, verify_err_cap);
		}
	}
	free(bin_raw);
}

typedef struct hnpm_add_item {
	char name[256];
	char range[128];
	int direct;
	int global;
} hnpm_add_item;

static void hnpm_enqueue_deps(const char *ver_json, hnpm_add_item *q, size_t *q_count, size_t q_cap, int global) {
	if (!ver_json) return;
	char *deps_raw = NULL;
	size_t deps_len = 0;
	if (json_extract_raw_field(ver_json, "dependencies", &deps_raw, &deps_len) != 0 || !deps_raw) return;
	const char *p = deps_raw;
	while (*p && *p != '{') p++;
	if (*p == '{') {
		p++;
		while (*p && *q_count < q_cap) {
			while (*p && *p != '"' && *p != '}') p++;
			if (*p != '"') break;
			p++;
			char k[256];
			size_t ki = 0;
			while (*p && *p != '"' && ki + 1 < sizeof(k)) {
				if (*p == '\\' && p[1]) p++;
				k[ki++] = *p++;
			}
			k[ki] = '\0';
			if (*p == '"') p++;
			while (*p && *p != ':' && *p != '}') p++;
			if (*p != ':') break;
			p++;
			while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
			if (*p != '"') break;
			p++;
			char v[128];
			size_t vi = 0;
			while (*p && *p != '"' && vi + 1 < sizeof(v)) {
				if (*p == '\\' && p[1]) p++;
				v[vi++] = *p++;
			}
			v[vi] = '\0';
			if (*p == '"') p++;
			if (!k[0]) continue;
			int seen = 0;
			for (size_t i = 0; i < *q_count; i++) {
				if (strcmp(q[i].name, k) == 0) {
					seen = 1;
					break;
				}
			}
			if (!seen) {
				snprintf(q[*q_count].name, sizeof(q[*q_count].name), "%s", k);
				snprintf(q[*q_count].range, sizeof(q[*q_count].range), "%s", v[0] ? v : "latest");
				q[*q_count].direct = 0;
				q[*q_count].global = global;
				(*q_count)++;
			}
		}
	}
	free(deps_raw);
}

int hw_hnpm_update_pkg_json(const char *pkg_name, const char *ver, int is_dev) {
	size_t len = 0;
	uint8_t *raw = slurp_file("package.json", &len);
	if (!raw || len == 0) {
		free(raw);
		return -1;
	}
	const char *s = (const char *)raw;
	const char *section = is_dev ? "\"devDependencies\"" : "\"dependencies\"";
	if (!pkg_name || !ver || strlen(ver) >= 159) { /* match repl[160] cap across insert and update paths */
		free(raw);
		return -1;
	}
	char key_pat[300];
	size_t pk_len = strlen(pkg_name);
	if (pk_len + 3 > sizeof(key_pat)) { /* a truncated key would match the wrong entry */
		free(raw);
		return -1;
	}
	key_pat[0] = '"';
	memcpy(key_pat + 1, pkg_name, pk_len);
	key_pat[1 + pk_len] = '"';
	key_pat[2 + pk_len] = '\0';
	const char *sec = strstr(s, section);
	char *out = NULL;
	int bad = 0, rc = -1;
	size_t out_len = 0, out_cap = 0;

	if (sec) {
		const char *brace = strchr(sec, '{');
		const char *close = brace ? strchr(brace, '}') : NULL;
		if (brace && close) {
			const char *existing = strstr(brace, key_pat);
			if (existing && existing < close) {
				const char *colon = strchr(existing + strlen(key_pat), ':');
				const char *q1 = colon ? strchr(colon, '"') : NULL;
				const char *q2 = (q1 && q1 < close) ? strchr(q1 + 1, '"') : NULL;
				if (q1 && q2 && q2 < close) {
					char repl[160];
					int rn = snprintf(repl, sizeof(repl), "^%s", ver);
					if (rn > 0 && (size_t)rn < sizeof(repl)) {
						bad |= buf_append_bytes(&out, &out_len, &out_cap, s, (size_t)(q1 + 1 - s));
						bad |= buf_append_bytes(&out, &out_len, &out_cap, repl, (size_t)rn);
						bad |= buf_append_bytes(&out, &out_len, &out_cap, q2, len - (size_t)(q2 - s));
					}
				}
			} else {
				int empty = 1;
				for (const char *c = brace + 1; c < close; c++) {
					if (*c != ' ' && *c != '\t' && *c != '\r' && *c != '\n') {
						empty = 0;
						break;
					}
				}
				char ins[512];
				int in = snprintf(ins, sizeof(ins), "%s\"%s\": \"^%s\"", empty ? "\n    " : ",\n    ", pkg_name, ver);
				const char *ins_at = close;
				while (ins_at > brace + 1 &&
				       (ins_at[-1] == ' ' || ins_at[-1] == '\t' || ins_at[-1] == '\n' || ins_at[-1] == '\r')) {
					ins_at--;
				}
				if (in > 0 && (size_t)in < sizeof(ins)) {
					bad |= buf_append_bytes(&out, &out_len, &out_cap, s, (size_t)(ins_at - s));
					bad |= buf_append_bytes(&out, &out_len, &out_cap, ins, (size_t)in);
					bad |= buf_append_bytes(&out, &out_len, &out_cap, ins_at, len - (size_t)(ins_at - s));
				}
			}
		}
	} else {
		const char *last_brace = strrchr(s, '}');
		if (last_brace) {
			const char *ins_at = last_brace;
			while (ins_at > s &&
			       (ins_at[-1] == ' ' || ins_at[-1] == '\t' || ins_at[-1] == '\n' || ins_at[-1] == '\r')) {
				ins_at--;
			}
			char ins[512];
			int in = snprintf(ins, sizeof(ins), ",\n  %s: {\n    \"%s\": \"^%s\"\n  }\n", section, pkg_name, ver);
			if (in > 0 && (size_t)in < sizeof(ins)) {
				bad |= buf_append_bytes(&out, &out_len, &out_cap, s, (size_t)(ins_at - s));
				bad |= buf_append_bytes(&out, &out_len, &out_cap, ins, (size_t)in);
				bad |= buf_append_bytes(&out, &out_len, &out_cap, last_brace, len - (size_t)(last_brace - s));
			}
		}
	}

	/* A failed append leaves a partial document: write nothing. */
	if (!bad && out && out_len > 0) {
		char tmp[128];
		snprintf(tmp, sizeof(tmp), "package.json.tmp.%ld", (long)getpid());
		FILE *f = fopen(tmp, "wb");
		if (f) {
			if (fwrite(out, 1, out_len, f) == out_len && fclose(f) == 0) {
				if (rename(tmp, "package.json") == 0)
					rc = 0;
				else
					(void)unlink(tmp);
			} else {
				fclose(f);
				(void)unlink(tmp);
			}
		}
	}
	free(out);
	free(raw);
	return rc;
}

static void hnpm_update_pkg_json(const char *pkg_name, const char *ver, int is_dev) {
	if (access("package.json", F_OK) != 0) return;
	if (hw_hnpm_update_pkg_json(pkg_name, ver, is_dev) != 0)
		fprintf(stderr, "warning: could not update package.json\n");
}

static int cmd_add_remove_update(int argc, char **argv) {
	const char *cmd = argv[0];
	int is_remove = (strcmp(cmd, "remove") == 0);
	int is_dev = 0;
	int scope_mode = 0; /* 0 = auto (global for CLI bins, local for libs), 1 = --global, -1 = --local */
	int as_json = 0;
	const char *reg_arg = NULL;
	const char *specs[64];
	size_t nspecs = 0;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf(
			    "usage: holywisp [pm|npm] %s <pkg...> [--registry URL] [-D|--save-dev] [-g|--global] [--local] [--json]\n",
			    cmd);
			return 0;
		}
		if (strcmp(argv[i], "--registry") == 0 && i + 1 < argc) {
			reg_arg = argv[++i];
			continue;
		}
		if (strncmp(argv[i], "--registry=", 11) == 0) {
			reg_arg = argv[i] + 11;
			continue;
		}
		if (strcmp(argv[i], "-D") == 0 || strcmp(argv[i], "--save-dev") == 0) {
			is_dev = 1;
			continue;
		}
		if (strcmp(argv[i], "-g") == 0 || strcmp(argv[i], "--global") == 0) {
			scope_mode = 1;
			continue;
		}
		if (strcmp(argv[i], "--local") == 0) {
			scope_mode = -1;
			continue;
		}
		if (strcmp(argv[i], "--json") == 0) {
			as_json = 1;
			continue;
		}
		if (argv[i][0] == '-') {
			fprintf(stderr, "holywisp %s: unknown flag '%s' (try 'holywisp %s --help')\n", cmd, argv[i], cmd);
			return 2;
		}
		if (strncmp(argv[i], "github:", 7) == 0 || strncmp(argv[i], "git+https://", 12) == 0) {
			char url[512];
			if (hw_hnpm_resolve_github_spec(argv[i], url, sizeof(url)) != 0) {
				fprintf(stderr, "holywisp %s: invalid github spec '%s'\n", cmd, argv[i]);
				return 2;
			}
			printf("holywisp %s: resolved %s -> %s\n", cmd, argv[i], url);
			continue;
		}
		if (nspecs < 64) specs[nspecs++] = argv[i];
	}

	if (nspecs == 0) {
		fprintf(stderr, "holywisp %s: at least one package name is required (try 'holywisp %s --help')\n", cmd, cmd);
		return 2;
	}

	char global_base_nm[1024] = "";
	char global_bin_dir[1024] = "";
	int have_global_dirs =
	    (hnpm_resolve_global_dirs(global_base_nm, sizeof(global_base_nm), global_bin_dir, sizeof(global_bin_dir)) == 0);
	if (scope_mode == 1 && !have_global_dirs) {
		fprintf(stderr, "holywisp %s: HOME not set for --global\n", cmd);
		return 1;
	}

	if (is_remove) {
		const char *rm_base = (scope_mode == 1) ? global_base_nm : "node_modules";
		for (size_t i = 0; i < nspecs; i++) {
			char name[256], range[128];
			hnpm_split_spec(specs[i], name, sizeof(name), range, sizeof(range));
			if (!name[0] || !hnpm_is_safe_pkg_rel(name)) {
				fprintf(stderr, "holywisp remove: invalid package name '%s'\n", specs[i]);
				return 2;
			}
			char pkg_dir[1280];
			snprintf(pkg_dir, sizeof(pkg_dir), "%s/%s", rm_base, name);
			(void)hnpm_rm_rf(pkg_dir);
			if (!as_json) printf("removed: %s\n", name);
		}
		if (as_json) printf("{\"ok\":true,\"removed\":%zu}\n", nspecs);
		return 0;
	}

	char primary_reg[256];
	const char *reg_src = reg_arg ? reg_arg : getenv("HW_NPM_REGISTRY");
	if (!reg_src || !reg_src[0]) reg_src = HW_NPM_DEFAULT_REGISTRY;
	if (hw_hnpm_normalize_registry_url(reg_src, primary_reg, sizeof(primary_reg)) != 0) {
		snprintf(primary_reg, sizeof(primary_reg), "%s", HW_NPM_DEFAULT_REGISTRY);
	}

	hnpm_add_item *queue = calloc(128, sizeof(*queue));
	if (!queue) return 1;
	size_t q_count = 0;
	for (size_t i = 0; i < nspecs && q_count < 128; i++) {
		hnpm_split_spec(specs[i], queue[q_count].name, sizeof(queue[q_count].name), queue[q_count].range,
		                sizeof(queue[q_count].range));
		if (strcmp(queue[q_count].name, "vibebox") == 0 || strcmp(queue[q_count].name, "vibedos") == 0 ||
		    strcmp(queue[q_count].name, "vibeos") == 0) {
			snprintf(queue[q_count].name, sizeof(queue[q_count].name), "@sysce/vibebox");
		}
		queue[q_count].direct = 1;
		queue[q_count].global = (scope_mode == 1) ? 1 : (scope_mode == -1 ? 0 : -1);
		if (queue[q_count].name[0]) q_count++;
	}

	int path_note_printed = 0;

	size_t installed_count = 0;
	for (size_t qi = 0; qi < q_count; qi++) {
		const char *pkg = queue[qi].name;
		const char *range = queue[qi].range;
		if (!hnpm_is_safe_pkg_rel(pkg)) {
			fprintf(stderr, "holywisp %s: invalid package name '%s'\n", cmd, pkg);
			free(queue);
			return 2;
		}

		const char *try_regs[2] = {primary_reg, NULL};
		size_t n_try = 1;
		if (!is_npmjs_registry(primary_reg)) try_regs[n_try++] = HW_NPM_UPSTREAM_REGISTRY;

		uint8_t *pack_raw = NULL;
		size_t pack_len = 0;
		long status = 0;
		const char *used_reg = primary_reg;
		char bearer[512] = "";

		for (size_t ri = 0; ri < n_try; ri++) {
			bearer[0] = '\0';
			(void)hw_hnpm_load_token_for_registry(try_regs[ri], bearer, sizeof(bearer));
			char pack_url[1024];
			if (hw_hnpm_build_packument_url(try_regs[ri], pkg, pack_url, sizeof(pack_url)) != 0) continue;
			if (hw_hnpm_http_get_accept(pack_url, "application/json", bearer[0] ? bearer : NULL, &pack_raw, &pack_len,
			                            &status) == 0 &&
			    status >= 200 && status < 300 && pack_raw && pack_len > 0) {
				used_reg = try_regs[ri];
				break;
			}
			free(pack_raw);
			pack_raw = NULL;
			if (status != 404 && status != 0) break;
		}
		if (!pack_raw) {
			fprintf(stderr, "holywisp %s: package '%s' not found on %s (HTTP %ld)\n", cmd, pkg, primary_reg, status);
			free(queue);
			return 1;
		}

		char resolved_ver[128] = "";
		char *ver_json = NULL;
		size_t ver_len = 0;
		if (hw_hnpm_resolve_packument_version((const char *)pack_raw, range, resolved_ver, sizeof(resolved_ver),
		                                      &ver_json, &ver_len) != 0 ||
		    !ver_json) {
			fprintf(stderr, "holywisp %s: no matching version for %s@%s\n", cmd, pkg, range);
			free(pack_raw);
			free(queue);
			return 1;
		}
		free(pack_raw);

		char *dist_json = NULL;
		size_t dist_len = 0;
		char tarball_url[1024] = "";
		char integrity[HW_SRI_MAX_LEN] = "";
		if (json_extract_raw_field(ver_json, "dist", &dist_json, &dist_len) == 0 && dist_json) {
			(void)json_extract_str_field(dist_json, "tarball", tarball_url, sizeof(tarball_url));
			(void)json_extract_str_field(dist_json, "integrity", integrity, sizeof(integrity));
			free(dist_json);
		}
		if (!tarball_url[0]) {
			fprintf(stderr, "holywisp %s: missing dist.tarball for %s@%s\n", cmd, pkg, resolved_ver);
			free(ver_json);
			free(queue);
			return 1;
		}

		uint8_t *tgz = NULL;
		size_t tgz_len = 0;
		long tb_status = 0;
		if (hw_hnpm_http_get_accept(tarball_url, "application/octet-stream", bearer[0] ? bearer : NULL, &tgz, &tgz_len,
		                            &tb_status) != 0 ||
		    tb_status < 200 || tb_status >= 300 || !tgz || tgz_len == 0) {
			fprintf(stderr, "holywisp %s: failed to download %s (HTTP %ld)\n", cmd, tarball_url, tb_status);
			free(tgz);
			free(ver_json);
			free(queue);
			return 1;
		}

		if (strncmp(integrity, "sha512-", 7) == 0 && hw_sri_verify_sha512(integrity, tgz, tgz_len) != 0) {
			fprintf(stderr, "holywisp %s: SHA-512 integrity mismatch for %s@%s\n", cmd, pkg, resolved_ver);
			free(tgz);
			free(ver_json);
			free(queue);
			return 1;
		}

		int pkg_is_global = 0;
		if (scope_mode == 1) {
			pkg_is_global = 1;
		} else if (scope_mode == -1) {
			pkg_is_global = 0;
		} else if (!queue[qi].direct) {
			pkg_is_global = (queue[qi].global > 0) ? 1 : 0;
		} else {
			pkg_is_global = (hnpm_count_bins_in_json(ver_json) >= 1 && have_global_dirs) ? 1 : 0;
		}

		const char *pkg_base_nm = pkg_is_global ? global_base_nm : "node_modules";
		const char *pkg_bin_dir = pkg_is_global ? global_bin_dir : "node_modules/.bin";

		char pkg_dir[1280];
		snprintf(pkg_dir, sizeof(pkg_dir), "%s/%s", pkg_base_nm, pkg);
		(void)hnpm_rm_rf(pkg_dir);
		if (hnpm_mkdir_p(pkg_dir) != 0 || hw_hnpm_extract_tar_gz(tgz, tgz_len, pkg_dir, 0) != 0) {
			fprintf(stderr, "holywisp %s: failed to extract %s@%s into %s\n", cmd, pkg, resolved_ver, pkg_dir);
			free(tgz);
			free(ver_json);
			free(queue);
			return 1;
		}

		/* Some registries omit "bin" from the packument and only ship it inside the tarball's package.json.
		 * In auto mode for a direct package, promote a CLI package to global install once detected. */
		if (scope_mode == 0 && queue[qi].direct && !pkg_is_global && have_global_dirs &&
		    hnpm_count_bins_in_pkg_dir(pkg_dir) >= 1) {
			(void)hnpm_rm_rf(pkg_dir);
			(void)rmdir("node_modules");
			pkg_is_global = 1;
			pkg_base_nm = global_base_nm;
			pkg_bin_dir = global_bin_dir;
			snprintf(pkg_dir, sizeof(pkg_dir), "%s/%s", pkg_base_nm, pkg);
			(void)hnpm_rm_rf(pkg_dir);
			if (hnpm_mkdir_p(pkg_dir) != 0 || hw_hnpm_extract_tar_gz(tgz, tgz_len, pkg_dir, 0) != 0) {
				fprintf(stderr, "holywisp %s: failed to extract %s@%s into %s\n", cmd, pkg, resolved_ver, pkg_dir);
				free(tgz);
				free(ver_json);
				free(queue);
				return 1;
			}
		}

		char bin_summary[1024] = "";
		char bin_verify_err[512] = "";
		int bin_replaced = 0;
		hnpm_link_pkg_bins(pkg_dir, pkg, pkg_bin_dir, ver_json, bin_summary, sizeof(bin_summary), &bin_replaced,
		                   bin_verify_err, sizeof(bin_verify_err));
		hnpm_enqueue_deps(ver_json, queue, &q_count, 128, pkg_is_global);
		if (queue[qi].direct && !pkg_is_global) {
			hnpm_update_pkg_json(pkg, resolved_ver, is_dev);
		}
		if (!as_json) {
			if (bin_summary[0]) {
				printf("+ %s@%s (%zu B) from %s (bin: %s%s)\n", pkg, resolved_ver, tgz_len, used_reg, bin_summary,
				       bin_replaced ? ", replaced" : "");
			} else {
				printf("+ %s@%s (%zu B) from %s\n", pkg, resolved_ver, tgz_len, used_reg);
			}
			if (bin_verify_err[0]) {
				fprintf(stderr, "warning: installed bin sanity check failed: %s\n", bin_verify_err);
			}
			if (pkg_is_global && bin_summary[0] && !path_note_printed && !hnpm_dir_in_path(pkg_bin_dir)) {
				printf("note: %s is not on your PATH; add it with:\n  export PATH=\"%s:$PATH\"\n", pkg_bin_dir,
				       pkg_bin_dir);
				path_note_printed = 1;
			}
		}
		installed_count++;
		free(tgz);
		free(ver_json);
	}

	if (as_json) printf("{\"ok\":true,\"installed\":%zu}\n", installed_count);
	free(queue);
	return 0;
}

static void build_augmented_path(const char *cwd, char *out, size_t cap) {
	const char *orig = getenv("PATH");
	if (!orig) orig = "/usr/local/bin:/usr/bin:/bin";
	char bins[2048];
	size_t bo = 0;
	bins[0] = '\0';
	char cur[PATH_MAX];
	if (cwd && cwd[0]) {
		if (realpath(cwd, cur) == NULL) snprintf(cur, sizeof(cur), "%s", cwd);
	} else if (getcwd(cur, sizeof(cur)) == NULL) {
		snprintf(cur, sizeof(cur), ".");
	}
	for (int depth = 0; depth < 8 && cur[0]; depth++) {
		char cand[PATH_MAX + 32];
		snprintf(cand, sizeof(cand), "%s/node_modules/.bin", strcmp(cur, "/") == 0 ? "" : cur);
		struct stat st;
		if (stat(cand, &st) == 0 && S_ISDIR(st.st_mode)) {
			int n = snprintf(bins + bo, sizeof(bins) - bo, "%s%s", bo > 0 ? ":" : "", cand);
			if (n > 0 && bo + (size_t)n < sizeof(bins)) bo += (size_t)n;
		}
		if (strcmp(cur, "/") == 0) break;
		char *sl = strrchr(cur, '/');
		if (!sl) break;
		if (sl == cur)
			cur[1] = '\0';
		else
			*sl = '\0';
	}
	if (bo > 0)
		snprintf(out, cap, "%s:%s", bins, orig);
	else
		snprintf(out, cap, "%s", orig);
}

static int run_shell_in_dir(const char *dir, const char *cmd, char *const *extra_args, int extra_argc) {
	/* Append extra args safely (single-quoted) when provided. */
	char *full_cmd = NULL;
	const char *exec_cmd = cmd;
	if (extra_argc > 0 && extra_args) {
		size_t cap = strlen(cmd) + 1;
		for (int i = 0; i < extra_argc; i++) cap += strlen(extra_args[i]) * 4 + 4;
		full_cmd = malloc(cap);
		if (!full_cmd) return 1;
		size_t o = strlen(cmd);
		memcpy(full_cmd, cmd, o);
		for (int i = 0; i < extra_argc; i++) {
			full_cmd[o++] = ' ';
			full_cmd[o++] = '\'';
			for (const char *p = extra_args[i]; *p; p++) {
				if (*p == '\'') {
					memcpy(full_cmd + o, "'\\''", 4);
					o += 4;
				} else {
					full_cmd[o++] = *p;
				}
			}
			full_cmd[o++] = '\'';
		}
		full_cmd[o] = '\0';
		exec_cmd = full_cmd;
	}
	pid_t pid = fork();
	if (pid < 0) {
		free(full_cmd);
		return 1;
	}
	if (pid == 0) {
		if (dir && dir[0] && chdir(dir) != 0) _exit(126);
		char path_env[4096];
		build_augmented_path(".", path_env, sizeof(path_env));
		setenv("PATH", path_env, 1);
		char sh_bin[] = "/bin/sh";
		char sh_flag[] = "-c";
		char *const sh_argv[] = {sh_bin, sh_flag, (char *)exec_cmd, NULL};
		execv("/bin/sh", sh_argv);
		_exit(127);
	}
	free(full_cmd);
	int status = 0;
	pid_t w;
	do {
		w = waitpid(pid, &status, 0);
	} while (w < 0 && errno == EINTR);
	if (w < 0) return 1;
	return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : 1;
}

static int run_script_in_dir(const char *dir, const char *script, char *const *extra_args, int extra_argc,
                             int quiet_missing) {
	char pkg_path[PATH_MAX];
	snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", (dir && dir[0]) ? dir : ".");
	size_t len = 0;
	uint8_t *pkg = slurp_file(pkg_path, &len);
	if (!pkg) {
		if (!quiet_missing) fprintf(stderr, "holywisp run: cannot read %s\n", pkg_path);
		return quiet_missing ? 0 : 1;
	}
	const char *scripts = strstr((const char *)pkg, "\"scripts\"");
	char cmd[2048] = "";
	if (!scripts || extract_json_str(scripts, script, cmd, sizeof(cmd)) != 0 || !cmd[0]) {
		free(pkg);
		if (!quiet_missing) fprintf(stderr, "holywisp run: script '%s' not found in %s\n", script, pkg_path);
		return quiet_missing ? 0 : 1;
	}
	free(pkg);
	return run_shell_in_dir(dir, cmd, extra_args, extra_argc);
}

static int cmd_run(int argc, char **argv) {
	if (argc < 2) {
		fprintf(
		    stderr,
		    "usage: holywisp run [--filter <pkg>|-F <pkg>|-r|--recursive|--workspaces] [--parallel] <script> [-- args...]\n");
		return 2;
	}
	const char *filter = NULL;
	int recursive = 0;
	int parallel = 0;
	const char *script = NULL;
	int extra_idx = argc;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--") == 0) {
			extra_idx = i + 1;
			break;
		}
		if (!script) {
			if ((strcmp(argv[i], "--filter") == 0 || strcmp(argv[i], "-F") == 0 || strcmp(argv[i], "-w") == 0 ||
			     strcmp(argv[i], "--workspace") == 0) &&
			    i + 1 < argc) {
				filter = argv[++i];
				continue;
			}
			if (strncmp(argv[i], "--filter=", 9) == 0) {
				filter = argv[i] + 9;
				continue;
			}
			if (strncmp(argv[i], "--workspace=", 12) == 0) {
				filter = argv[i] + 12;
				continue;
			}
			if (strcmp(argv[i], "-r") == 0 || strcmp(argv[i], "--recursive") == 0 ||
			    strcmp(argv[i], "--workspaces") == 0) {
				recursive = 1;
				continue;
			}
			if (strcmp(argv[i], "--parallel") == 0) {
				parallel = 1;
				continue;
			}
			if (strcmp(argv[i], "--if-present") == 0) {
				continue;
			}
			if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
				printf(
				    "usage: holywisp run [--filter <pkg>|-F <pkg>|-r|--recursive|--workspaces] [--parallel] <script> [-- args...]\n");
				return 0;
			}
			script = argv[i];
		} else {
			extra_idx = i;
			break;
		}
	}
	if (!script || !script[0]) {
		fprintf(stderr, "holywisp run: missing script name\n");
		return 2;
	}
	int extra_argc = argc - extra_idx;
	char *const *extra_args = extra_argc > 0 ? argv + extra_idx : NULL;

	if (!filter && !recursive) {
		return run_script_in_dir(".", script, extra_args, extra_argc, 0);
	}

	hw_ws_graph g;
	if (hw_ws_discover(".", &g) != 0 || g.pkg_count == 0) {
		hw_ws_free(&g);
		fprintf(stderr, "holywisp run: no workspace packages found\n");
		return 1;
	}

	size_t matched = 0;
	int failed = 0;
	if (parallel) {
		pid_t *pids = calloc(g.pkg_count, sizeof(*pids));
		if (!pids) {
			hw_ws_free(&g);
			return 1;
		}
		for (size_t i = 0; i < g.pkg_count; i++) {
			const hw_ws_pkg *p = &g.pkgs[i];
			if (filter && !hw_ws_filter_match(p, filter)) continue;
			if (!hw_ws_pkg_has_script(p, script)) continue;
			matched++;
			fprintf(stdout, "[holywisp] %s %s (%s)\n", p->name, script, p->rel_dir);
			fflush(stdout);
			pid_t pid = fork();
			if (pid == 0) {
				int rc = run_script_in_dir(p->dir, script, extra_args, extra_argc, 0);
				_exit(rc);
			}
			pids[i] = pid;
		}
		for (size_t i = 0; i < g.pkg_count; i++) {
			if (pids[i] <= 0) continue;
			int st = 0;
			while (waitpid(pids[i], &st, 0) < 0 && errno == EINTR) {
			}
			if (!(WIFEXITED(st) && WEXITSTATUS(st) == 0)) failed = 1;
		}
		free(pids);
	} else {
		for (size_t i = 0; i < g.pkg_count; i++) {
			const hw_ws_pkg *p = &g.pkgs[i];
			if (filter && !hw_ws_filter_match(p, filter)) continue;
			if (!hw_ws_pkg_has_script(p, script)) continue;
			matched++;
			fprintf(stdout, "[holywisp] %s %s (%s)\n", p->name, script, p->rel_dir);
			fflush(stdout);
			if (run_script_in_dir(p->dir, script, extra_args, extra_argc, 0) != 0) failed = 1;
		}
	}
	hw_ws_free(&g);
	if (matched == 0) {
		fprintf(stderr, "holywisp run: no matching workspace package defines script '%s'\n", script);
		return 1;
	}
	return failed ? 1 : 0;
}

static int find_executable_in_path(const char *name, const char *path_env, char *out, size_t cap) {
	if (!name || !name[0]) return 0;
	if (strchr(name, '/') != NULL) {
		if (access(name, X_OK) == 0) {
			snprintf(out, cap, "%s", name);
			return 1;
		}
		return 0;
	}
	const char *p = path_env ? path_env : "";
	while (*p) {
		const char *colon = strchr(p, ':');
		size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
		if (dlen > 0 && dlen + strlen(name) + 2 < cap) {
			memcpy(out, p, dlen);
			out[dlen] = '/';
			snprintf(out + dlen + 1, cap - dlen - 1, "%s", name);
			if (access(out, X_OK) == 0) return 1;
		}
		if (!colon) break;
		p = colon + 1;
	}
	return 0;
}

static int dlx_install_and_exec(const char *spec, int cmd_argc, char **cmd_argv) {
	char pkg_name[256] = "", ver[128] = "", reg[256] = "";
	int explicit_reg = 0;
	if (hw_hnpm_parse_pkg_spec(spec, HW_NPM_UPSTREAM_REGISTRY, pkg_name, sizeof(pkg_name), ver, sizeof(ver), reg,
	                           sizeof(reg), &explicit_reg) != 0 ||
	    !pkg_name[0]) {
		fprintf(stderr, "holywisp dlx: invalid package spec '%s'\n", spec);
		return 2;
	}
	const char *home = getenv("HOME");
	if (!home || !home[0]) {
		fprintf(stderr, "holywisp dlx: HOME not set\n");
		return 1;
	}
	char safe[256];
	size_t si = 0;
	for (const char *p = spec; *p && si + 1 < sizeof(safe); p++) {
		char c = *p;
		safe[si++] = (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.') ? c : '_';
	}
	safe[si] = '\0';
	char cache_dir[PATH_MAX], pkg_dir[PATH_MAX + 16];
	snprintf(cache_dir, sizeof(cache_dir), "%s/.cache/holywisp/dlx/%s", home, safe);
	snprintf(pkg_dir, sizeof(pkg_dir), "%s/package", cache_dir);

	char pkg_json_path[PATH_MAX + 32];
	snprintf(pkg_json_path, sizeof(pkg_json_path), "%s/package.json", pkg_dir);
	if (access(pkg_json_path, R_OK) != 0) {
		char purl[640];
		if (hw_hnpm_build_packument_url(reg, pkg_name, purl, sizeof(purl)) != 0) return 1;
		uint8_t *pbody = NULL;
		size_t plen = 0;
		long status = 0;
		int from_cat = 0;
		if (!explicit_reg) {
			(void)hw_hnpm_fetch_packument_catalog_first(pkg_name, NULL, &pbody, &plen, &status, &from_cat);
		}
		if (!pbody || status != 200) {
			free(pbody);
			pbody = NULL;
			if (hw_hnpm_http_get_accept(purl, "application/json", NULL, &pbody, &plen, &status) != 0 || status != 200 ||
			    !pbody) {
				free(pbody);
				fprintf(stderr, "holywisp dlx: failed to fetch %s (HTTP %ld)\n", spec, status);
				return 1;
			}
		}
		char resolved_ver[128] = "";
		if (ver[0] && strcmp(ver, "latest") != 0) {
			snprintf(resolved_ver, sizeof(resolved_ver), "%s", ver);
		} else {
			const char *dt = strstr((const char *)pbody, "\"dist-tags\"");
			if (dt) (void)extract_json_str(dt, "latest", resolved_ver, sizeof(resolved_ver));
		}
		if (!resolved_ver[0]) {
			free(pbody);
			fprintf(stderr, "holywisp dlx: could not resolve version for %s\n", spec);
			return 1;
		}
		char vkey[140];
		size_t vlen = strlen(resolved_ver);
		if (vlen + 3 > sizeof(vkey)) vlen = sizeof(vkey) - 3;
		vkey[0] = '"';
		memcpy(vkey + 1, resolved_ver, vlen);
		vkey[1 + vlen] = '"';
		vkey[2 + vlen] = '\0';
		const char *vs = strstr((const char *)pbody, vkey);
		char tarball_url[640] = "";
		if (vs) (void)extract_json_str(vs, "tarball", tarball_url, sizeof(tarball_url));
		free(pbody);
		if (!tarball_url[0]) {
			fprintf(stderr, "holywisp dlx: no tarball URL for %s@%s\n", pkg_name, resolved_ver);
			return 1;
		}
		uint8_t *tgz = NULL;
		size_t tgz_len = 0;
		long tstat = 0;
		if (hw_hnpm_http_get_accept(tarball_url, "application/octet-stream", NULL, &tgz, &tgz_len, &tstat) != 0 ||
		    tstat != 200 || !tgz) {
			free(tgz);
			fprintf(stderr, "holywisp dlx: tarball download failed (HTTP %ld)\n", tstat);
			return 1;
		}
		if (hw_hnpm_extract_tar_gz(tgz, tgz_len, cache_dir, 0) != 0) {
			free(tgz);
			fprintf(stderr, "holywisp dlx: failed to extract %s@%s\n", pkg_name, resolved_ver);
			return 1;
		}
		free(tgz);
	}

	size_t pjlen = 0;
	uint8_t *pj = slurp_file(pkg_json_path, &pjlen);
	if (!pj) {
		fprintf(stderr, "holywisp dlx: missing extracted package.json in %s\n", pkg_dir);
		return 1;
	}
	char bin_rel[512] = "";
	const char *binp = strstr((const char *)pj, "\"bin\"");
	if (binp) {
		const char *colon = strchr(binp + 5, ':');
		if (colon) {
			while (*colon == ':' || *colon == ' ' || *colon == '\t' || *colon == '\r' || *colon == '\n') colon++;
			if (*colon == '"') {
				(void)extract_json_str(binp, "bin", bin_rel, sizeof(bin_rel));
			} else if (*colon == '{') {
				const char *short_name = strrchr(pkg_name, '/');
				short_name = short_name ? short_name + 1 : pkg_name;
				if (extract_json_str(colon, short_name, bin_rel, sizeof(bin_rel)) != 0 || !bin_rel[0]) {
					/* Fallback to first quoted value in bin object */
					const char *q1 = strchr(colon + 1, '"');
					if (q1) {
						char ktmp[128] = "";
						size_t ki = 0;
						q1++;
						while (*q1 && *q1 != '"' && ki + 1 < sizeof(ktmp)) ktmp[ki++] = *q1++;
						ktmp[ki] = '\0';
						(void)extract_json_str(colon, ktmp, bin_rel, sizeof(bin_rel));
					}
				}
			}
		}
	}
	free(pj);
	if (!bin_rel[0]) {
		fprintf(stderr, "holywisp dlx: package '%s' does not declare a bin entry\n", pkg_name);
		return 1;
	}
	char bin_abs[PATH_MAX + 544];
	snprintf(bin_abs, sizeof(bin_abs), "%s/%s", pkg_dir,
	         (bin_rel[0] == '.' && bin_rel[1] == '/') ? bin_rel + 2 : bin_rel);
	pid_t pid = fork();
	if (pid < 0) return 1;
	if (pid == 0) {
		char path_env[4096];
		build_augmented_path(".", path_env, sizeof(path_env));
		setenv("PATH", path_env, 1);
		char **exec_argv = calloc((size_t)cmd_argc + 3, sizeof(*exec_argv));
		if (!exec_argv) _exit(1);
		int k = 0;
		exec_argv[k++] = (char *)"node";
		exec_argv[k++] = bin_abs;
		for (int i = 0; i < cmd_argc; i++) exec_argv[k++] = cmd_argv[i];
		exec_argv[k] = NULL;
		execvp("node", exec_argv);
		_exit(127);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

static int cmd_exec(int argc, char **argv, int allow_dlx) {
	int idx = 1;
	while (idx < argc) {
		if (strcmp(argv[idx], "--yes") == 0 || strcmp(argv[idx], "-y") == 0) {
			idx++;
			continue;
		}
		if (strcmp(argv[idx], "--help") == 0 || strcmp(argv[idx], "-h") == 0) {
			printf("usage: holywisp %s [-y|--yes] [--] <cmd|pkg[@ver]> [args...]\n", allow_dlx ? "dlx" : "exec");
			return 0;
		}
		if (strcmp(argv[idx], "--") == 0) {
			idx++;
			break;
		}
		if (argv[idx][0] == '-') {
			idx++;
			continue;
		}
		break;
	}
	if (idx >= argc) {
		fprintf(stderr, "usage: holywisp %s [-y|--yes] [--] <cmd|pkg[@ver]> [args...]\n", allow_dlx ? "dlx" : "exec");
		return 2;
	}
	const char *target = argv[idx];
	char **rest = argv + idx + 1;
	int rest_argc = argc - idx - 1;

	char path_env[4096];
	build_augmented_path(".", path_env, sizeof(path_env));
	char bin_path[PATH_MAX];
	if (find_executable_in_path(target, path_env, bin_path, sizeof(bin_path))) {
		pid_t pid = fork();
		if (pid < 0) return 1;
		if (pid == 0) {
			setenv("PATH", path_env, 1);
			char **e_argv = calloc((size_t)rest_argc + 2, sizeof(*e_argv));
			if (!e_argv) _exit(1);
			e_argv[0] = bin_path;
			for (int i = 0; i < rest_argc; i++) e_argv[i + 1] = rest[i];
			e_argv[rest_argc + 1] = NULL;
			execv(bin_path, e_argv);
			_exit(127);
		}
		int status = 0;
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
		}
		return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
	}
	if (allow_dlx) return dlx_install_and_exec(target, rest_argc, rest);
	fprintf(stderr, "holywisp exec: command '%s' not found in local node_modules/.bin or PATH\n", target);
	return 127;
}

static int cmd_workspace(int argc, char **argv) {
	const char *sub = (argc >= 2) ? argv[1] : "list";
	if (strcmp(sub, "--help") == 0 || strcmp(sub, "-h") == 0) {
		printf("usage: holywisp workspace <list|link|run> [args...]\n");
		return 0;
	}
	if (strcmp(sub, "run") == 0) {
		return cmd_run(argc - 1, argv + 1);
	}
	hw_ws_graph g;
	if (hw_ws_discover(".", &g) != 0) {
		fprintf(stderr, "holywisp workspace: discovery failed\n");
		return 1;
	}
	if (strcmp(sub, "list") == 0 || strcmp(sub, "ls") == 0) {
		int want_json = 0;
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--json") == 0) want_json = 1;
		}
		if (want_json)
			hw_ws_print_json(&g, stdout);
		else
			hw_ws_print_table(&g, stdout);
		hw_ws_free(&g);
		return 0;
	}
	if (strcmp(sub, "link") == 0) {
		int linked = 0;
		int rc = hw_ws_link(&g, &linked);
		printf("[holywisp] workspace link: %zu package(s), %d symlink(s) updated\n", g.pkg_count, linked);
		hw_ws_free(&g);
		return rc == 0 ? 0 : 1;
	}
	hw_ws_free(&g);
	fprintf(stderr, "holywisp workspace: unknown subcommand '%s' (expected list, link, or run)\n", sub);
	return 2;
}

static int pm_stristr(const char *hay, const char *needle) {
	if (!hay || !needle) return 0;
	if (!needle[0]) return 1;
	size_t nlen = strlen(needle);
	for (const char *h = hay; *h; h++) {
		size_t i = 0;
		while (i < nlen && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i])) i++;
		if (i == nlen) return 1;
	}
	return 0;
}

typedef struct {
	char name[128];
	char latest[64];
	char nightly[64];
	char vis[24];
	char deployed[64];
	long long size;
	int verified;
} pm_catalog_row;

static int pm_parse_catalog_row(const char *slice, pm_catalog_row *row) {
	memset(row, 0, sizeof(*row));
	if (extract_json_str(slice, "name", row->name, sizeof(row->name)) != 0 || !row->name[0]) return -1;
	(void)extract_json_str(slice, "latest", row->latest, sizeof(row->latest));
	if (!row->latest[0]) (void)extract_json_str(slice, "version", row->latest, sizeof(row->latest));
	(void)extract_json_str(slice, "nightly", row->nightly, sizeof(row->nightly));
	(void)extract_json_str(slice, "visibility", row->vis, sizeof(row->vis));
	if (!row->vis[0]) snprintf(row->vis, sizeof(row->vis), "public");
	if (extract_json_str(slice, "publishedAt", row->deployed, sizeof(row->deployed)) != 0 || !row->deployed[0]) {
		if (extract_json_str(slice, "updated", row->deployed, sizeof(row->deployed)) != 0 || !row->deployed[0]) {
			(void)extract_json_str(slice, "date", row->deployed, sizeof(row->deployed));
		}
	}
	const char *sp = strstr(slice, "\"size\":");
	if (sp) row->size = strtoll(sp + 7, NULL, 10);

	int vbool = -1;
	if (json_extract_bool_field(slice, "verified", &vbool) == 0) {
		row->verified = vbool;
	} else if (json_extract_bool_field(slice, "signed", &vbool) == 0) {
		row->verified = vbool;
	} else if (strstr(slice, "\"integrity\"") != NULL || strstr(slice, "\"filesTreeSha512\"") != NULL ||
	           (row->size > 0 && row->deployed[0])) {
		row->verified = 1;
	} else {
		row->verified = 0;
	}
	return 0;
}

static void pm_print_table_header(const hw_tui_ctx *ctx, int name_w) {
	FILE *out = ctx->out;
	if (ctx->color) fputs(hw_tui_dim(ctx), out);
	hw_tui_print_cell(out, "PACKAGE", name_w, 0);
	fputs("  ", out);
	hw_tui_print_cell(out, "VERSION", 14, 0);
	fputs("  ", out);
	hw_tui_print_cell(out, "SIZE", 9, 1);
	fputs("  ", out);
	hw_tui_print_cell(out, "STATUS", 10, 0);
	fputs("  ", out);
	hw_tui_print_cell(out, "BY", 5, 0);
	fputs("  ", out);
	fputs("DEPLOYED", out);
	if (ctx->color) fputs(hw_tui_reset(ctx), out);
	fputc('\n', out);
	hw_tui_rule(ctx, name_w + 68);
}

static void pm_print_table_row(const hw_tui_ctx *ctx, int name_w, const pm_catalog_row *row, time_t now) {
	FILE *out = ctx->out;
	char name_cell[200];
	char ver_cell[48];
	char sz_cell[32];
	char pill_cell[80];
	char by_cell[160];
	char age_s[64];
	char age_cell[128];

	if (ctx->color) {
		snprintf(name_cell, sizeof(name_cell), "%s%s%s%s", hw_tui_bold(ctx), hw_tui_cyan(ctx), row->name,
		         hw_tui_reset(ctx));
	} else {
		snprintf(name_cell, sizeof(name_cell), "%s", row->name);
	}
	snprintf(ver_cell, sizeof(ver_cell), "%.14s", row->latest[0] ? row->latest : "-");
	hw_tui_fmt_bytes_opt(row->size, sz_cell, sizeof(sz_cell));
	hw_tui_fmt_pill(ctx, row->verified ? HW_TUI_PILL_VERIFIED : HW_TUI_PILL_UNSIGNED,
	                row->verified ? "VERIFIED" : "UNSIGNED", pill_cell, sizeof(pill_cell));
	hw_tui_fmt_maintainer(ctx, 0, by_cell, sizeof(by_cell));
	hw_tui_fmt_iso_age(row->deployed, now, age_s, sizeof(age_s));
	if (ctx->color) {
		snprintf(age_cell, sizeof(age_cell), "%s%s%s", hw_tui_dim(ctx), age_s, hw_tui_reset(ctx));
	} else {
		snprintf(age_cell, sizeof(age_cell), "%s", age_s);
	}

	hw_tui_print_cell(out, name_cell, name_w, 0);
	fputs("  ", out);
	hw_tui_print_cell(out, ver_cell, 14, 0);
	fputs("  ", out);
	hw_tui_print_cell(out, sz_cell, 9, 1);
	fputs("  ", out);
	hw_tui_print_cell(out, pill_cell, 10, 0);
	fputs("  ", out);
	hw_tui_print_cell(out, by_cell, 5, 0);
	fputs("  ", out);
	fputs(age_cell, out);
	fputc('\n', out);
}

static int pm_measure_name_width(const char *json, const char *filter_q) {
	int w = 24;
	const char *p = json;
	while ((p = strstr(p, "{\"name\":\"")) != NULL) {
		const char *end = strchr(p, '}');
		if (!end) break;
		char slice[1024];
		size_t sl = (size_t)(end - p + 1);
		if (sl >= sizeof(slice)) sl = sizeof(slice) - 1;
		memcpy(slice, p, sl);
		slice[sl] = '\0';
		p = end + 1;
		char name[128] = "";
		if (extract_json_str(slice, "name", name, sizeof(name)) == 0) {
			if (filter_q && filter_q[0] && !pm_stristr(name, filter_q)) continue;
			int len = (int)strlen(name);
			if (len > w) w = len;
		}
	}
	if (w > 38) w = 38;
	return w;
}

int hw_hnpm_format_pm_list(const char *catalog_json, size_t len, const hw_tui_ctx *ctx, time_t now) {
	if (!catalog_json || !ctx || !ctx->out) return -1;
	(void)len;
	if (now <= 0) now = time(NULL);

	char site_dep[64] = "";
	(void)extract_json_str(catalog_json, "deployedAt", site_dep, sizeof(site_dep));
	char site_age[64] = "-";
	hw_tui_fmt_iso_age(site_dep, now, site_age, sizeof(site_age));

	hw_tui_section(ctx, "pm list", "pm.eli.gift catalog");
	int name_w = pm_measure_name_width(catalog_json, NULL);
	pm_print_table_header(ctx, name_w);

	size_t count = 0;
	size_t verified_count = 0;
	uint64_t total_bytes = 0;
	const char *p = catalog_json;
	while ((p = strstr(p, "{\"name\":\"")) != NULL) {
		const char *end = strchr(p, '}');
		if (!end) break;
		char slice[1024];
		size_t sl = (size_t)(end - p + 1);
		if (sl >= sizeof(slice)) sl = sizeof(slice) - 1;
		memcpy(slice, p, sl);
		slice[sl] = '\0';
		p = end + 1;

		pm_catalog_row row;
		if (pm_parse_catalog_row(slice, &row) != 0) continue;
		pm_print_table_row(ctx, name_w, &row, now);
		count++;
		if (row.verified) verified_count++;
		if (row.size > 0) total_bytes += (uint64_t)row.size;
	}

	char total_s[32], maint_s[160];
	hw_tui_fmt_bytes(total_bytes, total_s, sizeof(total_s));
	hw_tui_fmt_maintainer(ctx, 1, maint_s, sizeof(maint_s));

	hw_tui_rule(ctx, name_w + 68);
	fprintf(ctx->out, "%zu packages (%zu verified)  |  total %s  |  maintainer %s\n", count, verified_count, total_s,
	        maint_s);
	fprintf(ctx->out, "%ssite deployed: %s%s\n", hw_tui_dim(ctx), site_age, hw_tui_reset(ctx));
	return 0;
}

static int pm_extract_time_for_ver(const char *packument_json, const char *ver, time_t now, char *out, size_t cap) {
	if (!packument_json || !ver || !ver[0] || !out || cap == 0) return -1;
	char *time_obj = NULL;
	size_t time_len = 0;
	if (json_extract_raw_field(packument_json, "time", &time_obj, &time_len) != 0 || !time_obj) return -1;

	char val_str[64] = "";
	if (extract_json_str(time_obj, ver, val_str, sizeof(val_str)) == 0 && val_str[0]) {
		hw_tui_fmt_iso_age(val_str, now, out, cap);
		free(time_obj);
		return 0;
	}
	char needle[96];
	size_t vlen = strlen(ver);
	if (vlen + 3 <= sizeof(needle)) {
		needle[0] = '"';
		memcpy(needle + 1, ver, vlen);
		needle[1 + vlen] = '"';
		needle[2 + vlen] = '\0';
		const char *p = strstr(time_obj, needle);
		if (p) {
			p += vlen + 2;
			while (*p == ' ' || *p == '\t' || *p == ':') p++;
			if (*p >= '0' && *p <= '9') {
				long long ep = strtoll(p, NULL, 10);
				if (ep > 0) {
					hw_tui_fmt_epoch_age((time_t)ep, now, out, cap);
					free(time_obj);
					return 0;
				}
			}
		}
	}
	free(time_obj);
	return -1;
}

int hw_hnpm_format_pm_info(const char *packument_json, size_t len, const char *registry, const hw_tui_ctx *ctx,
                           time_t now) {
	if (!packument_json || !ctx || !ctx->out) return -1;
	(void)len;
	if (now <= 0) now = time(NULL);

	char name[128] = "", vis[24] = "public", desc[256] = "";
	(void)json_extract_str_field(packument_json, "name", name, sizeof(name));
	if (!name[0]) (void)extract_json_str(packument_json, "name", name, sizeof(name));
	(void)json_extract_str_field(packument_json, "visibility", vis, sizeof(vis));
	(void)json_extract_str_field(packument_json, "description", desc, sizeof(desc));

	char latest[64] = "", nightly[64] = "";
	char *dtags = NULL;
	size_t dtags_len = 0;
	if (json_extract_raw_field(packument_json, "dist-tags", &dtags, &dtags_len) == 0 && dtags) {
		(void)extract_json_str(dtags, "latest", latest, sizeof(latest));
		(void)extract_json_str(dtags, "nightly", nightly, sizeof(nightly));
		free(dtags);
	}
	if (!latest[0]) (void)extract_json_str(packument_json, "version", latest, sizeof(latest));

	char integrity[160] = "", shasum[64] = "", tarball[512] = "", tree_sha[160] = "";
	long long sz = 0;
	(void)extract_json_str(packument_json, "integrity", integrity, sizeof(integrity));
	(void)extract_json_str(packument_json, "shasum", shasum, sizeof(shasum));
	(void)extract_json_str(packument_json, "tarball", tarball, sizeof(tarball));
	(void)extract_json_str(packument_json, "filesTreeSha512", tree_sha, sizeof(tree_sha));
	const char *sp = strstr(packument_json, "\"size\":");
	if (sp) sz = strtoll(sp + 7, NULL, 10);

	char deployed_s[64] = "-";
	if (pm_extract_time_for_ver(packument_json, latest, now, deployed_s, sizeof(deployed_s)) != 0) {
		char iso[64] = "";
		if (extract_json_str(packument_json, "publishedAt", iso, sizeof(iso)) == 0 && iso[0]) {
			hw_tui_fmt_iso_age(iso, now, deployed_s, sizeof(deployed_s));
		} else if (extract_json_str(packument_json, "modified", iso, sizeof(iso)) == 0 && iso[0]) {
			hw_tui_fmt_iso_age(iso, now, deployed_s, sizeof(deployed_s));
		}
	}

	int verified = (integrity[0] != '\0' || tree_sha[0] != '\0') ? 1 : 0;
	char st_pill[80], vis_pill[80], maint_s[160], sz_s[32], hdr_sub[384];
	hw_tui_fmt_pill(ctx, verified ? HW_TUI_PILL_VERIFIED : HW_TUI_PILL_UNSIGNED, verified ? "VERIFIED" : "UNSIGNED",
	                st_pill, sizeof(st_pill));
	hw_tui_fmt_pill(ctx, strcmp(vis, "private") == 0 ? HW_TUI_PILL_PRIVATE : HW_TUI_PILL_PUBLIC, vis, vis_pill,
	                sizeof(vis_pill));
	hw_tui_fmt_maintainer(ctx, 1, maint_s, sizeof(maint_s));
	hw_tui_fmt_bytes_opt(sz, sz_s, sizeof(sz_s));

	snprintf(hdr_sub, sizeof(hdr_sub), "%s@%s  %s %s", name[0] ? name : "unknown", latest[0] ? latest : "-", st_pill,
	         vis_pill);
	hw_tui_section(ctx, "pm info", hdr_sub);
	hw_tui_rule(ctx, 74);

	char pkg_colored[200];
	snprintf(pkg_colored, sizeof(pkg_colored), "%s%s%s%s", hw_tui_bold(ctx), hw_tui_cyan(ctx),
	         name[0] ? name : "unknown", hw_tui_reset(ctx));
	hw_tui_kv(ctx, "package", pkg_colored);
	if (nightly[0]) {
		char ver_both[160];
		snprintf(ver_both, sizeof(ver_both), "%s  %s(nightly: %s)%s", latest[0] ? latest : "-", hw_tui_dim(ctx),
		         nightly, hw_tui_reset(ctx));
		hw_tui_kv(ctx, "version", ver_both);
	} else {
		hw_tui_kv(ctx, "version", latest[0] ? latest : "-");
	}
	if (desc[0]) hw_tui_kv(ctx, "description", desc);
	hw_tui_kv(ctx, "status", st_pill);
	hw_tui_kv(ctx, "maintainer", maint_s);
	hw_tui_kv(ctx, "deployed", deployed_s);
	hw_tui_kv(ctx, "size", sz_s);
	if (integrity[0]) hw_tui_kv(ctx, "integrity", integrity);
	if (shasum[0]) hw_tui_kv(ctx, "shasum", shasum);
	if (tarball[0]) hw_tui_kv(ctx, "tarball", tarball);
	hw_tui_kv(ctx, "registry", (registry && registry[0]) ? registry : HW_NPM_DEFAULT_REGISTRY);

	hw_tui_rule(ctx, 74);
	char hint[320];
	snprintf(hint, sizeof(hint), "install: holywisp pm install %s  |  web: https://pm.eli.gift/pkg/%s",
	         name[0] ? name : "<pkg>", name[0] ? name : "<pkg>");
	hw_tui_hint(ctx, hint);
	return 0;
}

int hw_hnpm_format_pm_search(const char *json, size_t len, const char *query, const hw_tui_ctx *ctx, time_t now) {
	if (!json || !ctx || !ctx->out) return -1;
	(void)len;
	if (now <= 0) now = time(NULL);
	const char *q = query ? query : "";

	char sub[160];
	size_t qlen = strlen(q);
	if (qlen + 3 > sizeof(sub)) qlen = sizeof(sub) - 3;
	sub[0] = '"';
	memcpy(sub + 1, q, qlen);
	sub[1 + qlen] = '"';
	sub[2 + qlen] = '\0';
	hw_tui_section(ctx, "pm search", sub);

	int name_w = pm_measure_name_width(json, q);
	pm_print_table_header(ctx, name_w);

	size_t matches = 0;
	size_t verified_count = 0;
	uint64_t total_bytes = 0;
	const char *p = json;
	while ((p = strstr(p, "{\"name\":\"")) != NULL) {
		const char *end = strchr(p, '}');
		if (!end) break;
		char slice[1024];
		size_t sl = (size_t)(end - p + 1);
		if (sl >= sizeof(slice)) sl = sizeof(slice) - 1;
		memcpy(slice, p, sl);
		slice[sl] = '\0';
		p = end + 1;

		pm_catalog_row row;
		if (pm_parse_catalog_row(slice, &row) != 0) continue;
		if (q[0] && !pm_stristr(row.name, q) && !pm_stristr(row.latest, q)) continue;
		pm_print_table_row(ctx, name_w, &row, now);
		matches++;
		if (row.verified) verified_count++;
		if (row.size > 0) total_bytes += (uint64_t)row.size;
	}

	char total_s[32], maint_s[160];
	hw_tui_fmt_bytes(total_bytes, total_s, sizeof(total_s));
	hw_tui_fmt_maintainer(ctx, 1, maint_s, sizeof(maint_s));

	hw_tui_rule(ctx, name_w + 68);
	fprintf(ctx->out, "%zu matches (%zu verified)  |  total %s  |  maintainer %s\n", matches, verified_count, total_s,
	        maint_s);
	if (matches == 0) {
		hw_tui_hint(ctx, "no packages matched — run 'holywisp pm list' to browse all published packages");
	}
	return 0;
}

int hw_hnpm_format_pm_status(const char *catalog_json, size_t len, const char *registry, int has_token,
                             const char *cas_dir, long latency_ms, long http_status, const hw_tui_ctx *ctx,
                             time_t now) {
	if (!ctx || !ctx->out) return -1;
	(void)len;
	if (now <= 0) now = time(NULL);

	int ok = (http_status >= 200 && http_status < 300 && catalog_json != NULL);
	char st_pill[80], auth_pill[80], maint_s[160];
	hw_tui_fmt_pill(ctx, ok ? HW_TUI_PILL_UPTODATE : HW_TUI_PILL_ERROR, ok ? "UP-TO-DATE" : "ERROR", st_pill,
	                sizeof(st_pill));
	hw_tui_fmt_pill(ctx, has_token ? HW_TUI_PILL_VERIFIED : HW_TUI_PILL_UNSIGNED, has_token ? "VERIFIED" : "UNSIGNED",
	                auth_pill, sizeof(auth_pill));
	hw_tui_fmt_maintainer(ctx, 1, maint_s, sizeof(maint_s));

	hw_tui_section(ctx, "pm status", st_pill);
	hw_tui_rule(ctx, 74);

	char reg_s[320];
	snprintf(reg_s, sizeof(reg_s), "%s (HTTP %ld, %ldms)",
	         (registry && registry[0]) ? registry : HW_NPM_DEFAULT_REGISTRY, http_status,
	         latency_ms >= 0 ? latency_ms : 0);
	hw_tui_kv(ctx, "registry", reg_s);
	hw_tui_kv(ctx, "maintainer", maint_s);

	size_t count = 0;
	size_t verified_count = 0;
	uint64_t total_bytes = 0;
	char site_dep[64] = "";
	char site_age[64] = "-";

	if (ok) {
		(void)extract_json_str(catalog_json, "deployedAt", site_dep, sizeof(site_dep));
		hw_tui_fmt_iso_age(site_dep, now, site_age, sizeof(site_age));
		const char *p = catalog_json;
		while ((p = strstr(p, "{\"name\":\"")) != NULL) {
			const char *end = strchr(p, '}');
			if (!end) break;
			char slice[1024];
			size_t sl = (size_t)(end - p + 1);
			if (sl >= sizeof(slice)) sl = sizeof(slice) - 1;
			memcpy(slice, p, sl);
			slice[sl] = '\0';
			p = end + 1;
			pm_catalog_row row;
			if (pm_parse_catalog_row(slice, &row) != 0) continue;
			count++;
			if (row.verified) verified_count++;
			if (row.size > 0) total_bytes += (uint64_t)row.size;
		}
	}

	char pkg_s[96], bar_s[96], total_s[32], auth_s[160];
	snprintf(pkg_s, sizeof(pkg_s), "%zu total (%zu verified, %zu unsigned)", count, verified_count,
	         count - verified_count);
	double ratio = count > 0 ? ((double)verified_count / (double)count) : 0.0;
	hw_tui_fmt_bar(ctx, ratio, 16, bar_s, sizeof(bar_s));
	hw_tui_fmt_bytes(total_bytes, total_s, sizeof(total_s));
	snprintf(auth_s, sizeof(auth_s), "%s %s", auth_pill, has_token ? "token configured" : "anonymous (read-only)");

	hw_tui_kv(ctx, "deployed", site_age);
	hw_tui_kv(ctx, "packages", pkg_s);
	hw_tui_kv(ctx, "verified", bar_s);
	hw_tui_kv(ctx, "catalog size", total_s);
	hw_tui_kv(ctx, "auth", auth_s);
	hw_tui_kv(ctx, "cas root", (cas_dir && cas_dir[0]) ? cas_dir : "(unset)");

	if (!ok) {
		hw_tui_rule(ctx, 74);
		hw_tui_hint(ctx, "registry unreachable — check network or set HW_NPM_REGISTRY=https://pm.eli.gift/");
		return 1;
	}

	if (count > 0) {
		fputc('\n', ctx->out);
		int name_w = pm_measure_name_width(catalog_json, NULL);
		pm_print_table_header(ctx, name_w);
		size_t shown = 0;
		const char *p = catalog_json;
		while (shown < 5 && (p = strstr(p, "{\"name\":\"")) != NULL) {
			const char *end = strchr(p, '}');
			if (!end) break;
			char slice[1024];
			size_t sl = (size_t)(end - p + 1);
			if (sl >= sizeof(slice)) sl = sizeof(slice) - 1;
			memcpy(slice, p, sl);
			slice[sl] = '\0';
			p = end + 1;
			pm_catalog_row row;
			if (pm_parse_catalog_row(slice, &row) != 0) continue;
			pm_print_table_row(ctx, name_w, &row, now);
			shown++;
		}
		hw_tui_rule(ctx, name_w + 68);
		fprintf(ctx->out, "showing %zu of %zu packages  |  maintainer %s\n", shown, count, maint_s);
	}
	return 0;
}

typedef struct hnpm_pm_cmd_spec {
	const char *name;
	const char *alias;
	const char *usage;
	const char *desc;
	int (*fn)(int argc, char **argv);
} hnpm_pm_cmd_spec;

static int cmd_pm_wrapped(const char *label, int (*fn)(int, char **), int argc, char **argv, const char *err_hint);

static int cmd_pm_install(int argc, char **argv) {
	return cmd_install_or_ci(argc, argv, 0);
}
static int cmd_pm_ci(int argc, char **argv) {
	return cmd_install_or_ci(argc, argv, 1);
}
static int cmd_pm_build_cmd(int argc, char **argv) {
	return cmd_pm_wrapped("pm build", hw_hnpm_pm_build_cli, argc, argv,
	                      "check HW_NPM_REGISTRY and output directory write permissions");
}
static int cmd_pm_verify_cmd(int argc, char **argv) {
	return cmd_pm_wrapped("pm verify", hw_hnpm_pm_verify_cli, argc, argv,
	                      "run 'holywisp pm build' first to regenerate the static catalog");
}
static int cmd_pm_deploy_cmd(int argc, char **argv) {
	return cmd_pm_wrapped("pm deploy", hw_hnpm_pm_deploy_cli, argc, argv,
	                      "verify Cloudflare Pages credentials and run 'holywisp pm verify'");
}
static int cmd_pm_help_cmd(int argc, char **argv) {
	(void)argc;
	(void)argv;
	hw_tui_ctx tui;
	hw_tui_init(&tui, stdout);
	return hw_hnpm_format_help(&tui, 1);
}

static int cmd_pm_list(int argc, char **argv);
static int cmd_pm_info(int argc, char **argv);
static int cmd_pm_search(int argc, char **argv);
static int cmd_pm_status(int argc, char **argv);

// Single source of truth driving both `cmd_pm()` dispatch and `hw_hnpm_format_help()`.
static const hnpm_pm_cmd_spec k_pm_cmds[] = {
    {"list", "ls", "pm list", "list catalog packages (--json for raw output)", cmd_pm_list},
    {"info", NULL, "pm info <pkg>", "show package integrity, size, deploy age & tarball (--json)", cmd_pm_info},
    {"search", NULL, "pm search <q>", "search packages by name or version (--json)", cmd_pm_search},
    {"status", NULL, "pm status", "show registry health, auth state, CAS root & summary", cmd_pm_status},
    {"install", NULL, "pm install [pkg]", "install packages or verify lockfile into local CAS", cmd_pm_install},
    {"ci", NULL, "pm ci", "strict lockfile verification & clean install", cmd_pm_ci},
    {"add", NULL, "pm add <pkg>", "add & install package into package.json and node_modules", cmd_add_remove_update},
    {"remove", NULL, "pm remove <pkg>", "remove package from package.json and node_modules", cmd_add_remove_update},
    {"update", NULL, "pm update [pkg]", "update installed package versions", cmd_add_remove_update},
    {"publish", NULL, "pm publish [dir]", "pack & publish eStargz package (--registry, --tag, --both, --dry-run)",
     cmd_publish},
    {"login", "signin", "pm login", "authenticate with registry and save token to ~/.npmrc", cmd_login},
    {"whoami", NULL, "pm whoami", "show authenticated registry username (--registry)", cmd_whoami},
    {"logout", NULL, "pm logout", "remove saved registry auth token (--registry)", cmd_logout},
    {"browse", NULL, "pm browse", "print raw catalog JSON from registry", cmd_pkg},
    {"prune", NULL, "pm prune", "prune old package versions on registry", cmd_pkg},
    {"build", NULL, "pm build", "build static pm.eli.gift catalog site", cmd_pm_build_cmd},
    {"verify", NULL, "pm verify", "verify built pm.eli.gift site & package integrity", cmd_pm_verify_cmd},
    {"deploy", NULL, "pm deploy", "build, verify, and deploy pm.eli.gift", cmd_pm_deploy_cmd},
    {"help", "-h", "pm help", "show this help message", cmd_pm_help_cmd},
};

int hw_hnpm_format_help(const hw_tui_ctx *ctx, int pm_only) {
	if (!ctx || !ctx->out) return -1;
	FILE *out = ctx->out;
	char maint_s[160];
	hw_tui_fmt_maintainer(ctx, 1, maint_s, sizeof(maint_s));

	if (pm_only) {
		hw_tui_section(ctx, "pm help", "zero-Node.js package manager & pm.eli.gift CLI (pm / npm)");
		hw_tui_rule(ctx, 74);
		fprintf(out, "%sCOMMANDS%s\n", hw_tui_bold(ctx), hw_tui_reset(ctx));
		for (size_t i = 0; i < sizeof(k_pm_cmds) / sizeof(k_pm_cmds[0]); i++) {
			hw_tui_kv(ctx, k_pm_cmds[i].usage, k_pm_cmds[i].desc);
		}
		fputc('\n', out);
		fprintf(out, "%sENVIRONMENT%s\n", hw_tui_bold(ctx), hw_tui_reset(ctx));
		hw_tui_kv(ctx, "HW_NPM_REGISTRY", "override registry URL (default: https://pm.eli.gift/)");
		hw_tui_kv(ctx, "HW_NPM_TOKEN", "bearer token for publish/audit");
		hw_tui_kv(ctx, "NO_COLOR", "disable ANSI colors & OSC 8 hyperlinks");
		hw_tui_rule(ctx, 74);
		fprintf(out, "maintainer: %s\n", maint_s);
		return 0;
	}

	hw_tui_section(ctx, "help", "edge Wisp relay, package manager & cold-copy CLI");
	hw_tui_rule(ctx, 74);
	fprintf(out, "%sPACKAGE MANAGER (holywisp pm)%s\n", hw_tui_bold(ctx), hw_tui_reset(ctx));
	hw_tui_kv(ctx, "pm list", "list pm.eli.gift packages with status, @e9x & deploy age");
	hw_tui_kv(ctx, "pm info <pkg>", "inspect package metadata, integrity & deploy age");
	hw_tui_kv(ctx, "pm search <q>", "search catalog packages");
	hw_tui_kv(ctx, "pm status", "registry latency, verified ratio, auth & CAS status");
	hw_tui_kv(ctx, "pm install", "verify lockfile v3 & prepare CAS install");
	hw_tui_kv(ctx, "pm add / remove", "add, remove, or update packages in package.json");
	hw_tui_kv(ctx, "pm publish", "pack & publish package to pm.eli.gift");
	hw_tui_kv(ctx, "pm verify", "verify pm.eli.gift static build integrity");
	hw_tui_kv(ctx, "pm deploy", "build, verify & deploy pm.eli.gift");
	hw_tui_kv(ctx, "pm help", "detailed pm command & flag reference");
	fputc('\n', out);
	fprintf(out, "%sCOLD-COPY BACKUPS (holywisp cold)%s\n", hw_tui_bold(ctx), hw_tui_reset(ctx));
	hw_tui_kv(ctx, "cold status", "USB LUKS volume state, capacity bar & COLD ledger summary");
	hw_tui_kv(ctx, "cold pull", "pull backups, verify SHA-256 on drive & mark COLD");
	hw_tui_kv(ctx, "cold list", "list COLD snapshots (works even while unplugged)");
	hw_tui_kv(ctx, "cold verify", "re-hash COLD files on the mounted drive against ledger");
	hw_tui_kv(ctx, "cold mark-cold", "register an existing backup file as COLD");
	hw_tui_kv(ctx, "cold eject", "mark DISCONNECTED & print safe udisksctl unmount/lock");
	fputc('\n', out);
	fprintf(out, "%sWORKSPACE & SERVER%s\n", hw_tui_bold(ctx), hw_tui_reset(ctx));
	hw_tui_kv(ctx, "install [pkg]", "install packages or verify lockfile v3 in local CAS");
	hw_tui_kv(ctx, "add / remove", "add or remove packages in package.json and node_modules");
	hw_tui_kv(ctx, "update-deps", "update installed npm dependencies (same as pm update / npm update)");
	hw_tui_kv(ctx, "pack / audit", "build eStargz tarball or view signed audit log");
	hw_tui_kv(ctx, "run <script>", "execute a package.json script");
	hw_tui_kv(ctx, "update", "update the native holywisp CLI binary in place (alias: self-update)");
	hw_tui_kv(ctx, "self-install", "download, SHA-256 verify, and install the native holywisp binary");
	hw_tui_kv(ctx, "self-update", "update the native holywisp binary in place");
	hw_tui_kv(ctx, "--help", "show Wisp server & relay daemon flags");
	hw_tui_rule(ctx, 74);
	fprintf(out, "maintainer: %s  |  set NO_COLOR=1 for plain output\n", maint_s);
	return 0;
}

static int cmd_pm_list(int argc, char **argv) {
	int as_json = 0;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0) as_json = 1;
	}
	const char *reg = getenv("HW_NPM_REGISTRY");
	if (!reg || !reg[0]) reg = HW_NPM_DEFAULT_REGISTRY;
	size_t rlen = strlen(reg);
	const char *slash = (rlen > 0 && reg[rlen - 1] == '/') ? "" : "/";
	char url[512];
	snprintf(url, sizeof(url), "%s%s-/v1/catalog", reg, slash);

	uint8_t *resp = NULL;
	size_t resp_len = 0;
	long status = 0;
	if (hw_hnpm_http_get_accept(url, "application/json", NULL, &resp, &resp_len, &status) != 0 || status < 200 ||
	    status >= 300) {
		hw_tui_ctx etui;
		hw_tui_init(&etui, stderr);
		char emsg[640];
		snprintf(emsg, sizeof(emsg), "%s returned HTTP %ld", url, status);
		hw_tui_error(&etui, "holywisp pm list", emsg, "check network connectivity or run 'holywisp pm status'");
		free(resp);
		return 1;
	}
	if (as_json) {
		fwrite(resp, 1, resp_len, stdout);
		if (resp_len == 0 || resp[resp_len - 1] != '\n') putchar('\n');
		free(resp);
		return 0;
	}

	hw_tui_ctx tui;
	hw_tui_init(&tui, stdout);
	int rc = hw_hnpm_format_pm_list((const char *)resp, resp_len, &tui, time(NULL));
	free(resp);
	return rc == 0 ? 0 : 1;
}

/* Resolve a requested version or dist-tag against a packument's versions/dist-tags objects.
 * Returns 0 on match with *out_ver_json heap-allocated; -1 when the version is missing. */
int hw_hnpm_resolve_packument_version(const char *packument_json, const char *requested_version, char *out_resolved,
                                      size_t out_resolved_cap, char **out_ver_json, size_t *out_ver_json_len) {
	if (out_resolved && out_resolved_cap > 0) out_resolved[0] = '\0';
	if (out_ver_json) *out_ver_json = NULL;
	if (out_ver_json_len) *out_ver_json_len = 0;
	if (!packument_json || !requested_version || !requested_version[0]) return -1;

	char *versions_obj = NULL;
	size_t versions_len = 0;
	if (json_extract_raw_field(packument_json, "versions", &versions_obj, &versions_len) != 0 || !versions_obj) {
		return -1;
	}

	char candidate[128];
	snprintf(candidate, sizeof(candidate), "%s", requested_version);

	char *ver_json = NULL;
	size_t ver_len = 0;
	if (json_extract_raw_field(versions_obj, candidate, &ver_json, &ver_len) != 0 || !ver_json) {
		char *dtags_obj = NULL;
		size_t dtags_len = 0;
		if (json_extract_raw_field(packument_json, "dist-tags", &dtags_obj, &dtags_len) == 0 && dtags_obj) {
			char tag_ver[128] = "";
			if (json_extract_str_field(dtags_obj, requested_version, tag_ver, sizeof(tag_ver)) == 0 && tag_ver[0]) {
				snprintf(candidate, sizeof(candidate), "%s", tag_ver);
				(void)json_extract_raw_field(versions_obj, candidate, &ver_json, &ver_len);
			}
			free(dtags_obj);
		}
	}
	free(versions_obj);
	if (!ver_json) return -1;

	if (out_resolved && out_resolved_cap > 0) {
		snprintf(out_resolved, out_resolved_cap, "%s", candidate);
	}
	if (out_ver_json) {
		*out_ver_json = ver_json;
	} else {
		free(ver_json);
	}
	if (out_ver_json_len) *out_ver_json_len = ver_len;
	return 0;
}

static int cmd_pm_info(int argc, char **argv) {
	int as_json = 0;
	const char *pkg = NULL;
	const char *opt_version = NULL;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0)
			as_json = 1;
		else if (strcmp(argv[i], "--version") == 0 && i + 1 < argc)
			opt_version = argv[++i];
		else if (strncmp(argv[i], "--version=", 10) == 0)
			opt_version = argv[i] + 10;
		else if (argv[i][0] != '-')
			pkg = argv[i];
	}
	if (!pkg || !pkg[0]) {
		hw_tui_ctx etui;
		hw_tui_init(&etui, stderr);
		hw_tui_error(&etui, "holywisp pm info", "missing package name",
		             "usage: holywisp pm info <pkg[@version]> [--version <ver>] [--json]  (try 'holywisp pm list')");
		return 2;
	}
	const char *reg = getenv("HW_NPM_REGISTRY");
	if (!reg || !reg[0]) reg = HW_NPM_DEFAULT_REGISTRY;

	char spec_name[256] = "", spec_ver[128] = "", spec_reg[256] = "";
	int explicit_reg = 0;
	if (hw_hnpm_parse_pkg_spec(pkg, reg, spec_name, sizeof(spec_name), spec_ver, sizeof(spec_ver), spec_reg,
	                           sizeof(spec_reg), &explicit_reg) != 0 ||
	    !spec_name[0]) {
		hw_tui_ctx etui;
		hw_tui_init(&etui, stderr);
		hw_tui_error(&etui, "holywisp pm info", "invalid package spec",
		             "usage: holywisp pm info <pkg[@version]> [--version <ver>] [--json]");
		return 2;
	}
	const char *use_reg = explicit_reg ? spec_reg : reg;
	char reg_clean[256];
	snprintf(reg_clean, sizeof(reg_clean), "%s", use_reg);
	size_t rlen_clean = strlen(reg_clean);
	while (rlen_clean > 0 && reg_clean[rlen_clean - 1] == '/') reg_clean[--rlen_clean] = '\0';
	const char *req_ver = (opt_version && opt_version[0]) ? opt_version : spec_ver;

	char tok[256] = "";
	(void)hw_hnpm_load_token(tok, sizeof(tok));

	uint8_t *resp = NULL;
	size_t resp_len = 0;
	long status = 0;
	int from_catalog = 0;
	if (hw_hnpm_fetch_packument_catalog_first(spec_name, tok[0] ? tok : NULL, &resp, &resp_len, &status,
	                                          &from_catalog) != 0 ||
	    status < 200 || status >= 300) {
		long err_st = status ? status : 404;
		if (as_json) {
			if (req_ver && req_ver[0]) {
				printf("{\"ok\":false,\"registry\":\"%s\",\"name\":\"%s\",\"version\":\"%s\",\"status\":%ld,"
				       "\"error\":\"HTTP %ld\"}\n",
				       reg_clean, spec_name, req_ver, err_st, err_st);
			} else {
				printf("{\"ok\":false,\"registry\":\"%s\",\"name\":\"%s\",\"status\":%ld,"
				       "\"error\":\"HTTP %ld\"}\n",
				       reg_clean, spec_name, err_st, err_st);
			}
			free(resp);
			return 1;
		}
		hw_tui_ctx etui;
		hw_tui_init(&etui, stderr);
		char emsg[640];
		snprintf(emsg, sizeof(emsg), "%s not found in catalog (%s) or npmjs (HTTP %ld)", spec_name, reg_clean, status);
		hw_tui_error(&etui, "holywisp pm info", emsg,
		             "run 'holywisp pm search <query>' or 'holywisp pm list' to verify the package name");
		free(resp);
		return 1;
	}
	if (req_ver && req_ver[0]) {
		char resolved_ver[128] = "";
		char *ver_json = NULL;
		size_t ver_len = 0;
		if (hw_hnpm_resolve_packument_version((const char *)resp, req_ver, resolved_ver, sizeof(resolved_ver),
		                                      &ver_json, &ver_len) != 0) {
			if (as_json) {
				printf("{\"ok\":false,\"registry\":\"%s\",\"name\":\"%s\",\"version\":\"%s\",\"status\":404,"
				       "\"error\":\"Version %s not found for package %s\"}\n",
				       reg_clean, spec_name, req_ver, req_ver, spec_name);
			} else {
				hw_tui_ctx etui;
				hw_tui_init(&etui, stderr);
				char emsg[640];
				snprintf(emsg, sizeof(emsg), "Version %s not found for package %s", req_ver, spec_name);
				hw_tui_error(&etui, "holywisp pm info", emsg, "omit @version to inspect available dist-tags/versions");
			}
			free(resp);
			return 1;
		}
		if (as_json) {
			printf("{\"ok\":true,\"registry\":\"%s\",\"name\":\"%s\",\"version\":\"%s\",\"versionInfo\":", reg_clean,
			       spec_name, resolved_ver);
			fwrite(ver_json, 1, ver_len, stdout);
			fputs(",\"package\":", stdout);
			fwrite(resp, 1, resp_len, stdout);
			fputs("}\n", stdout);
			free(ver_json);
			free(resp);
			return 0;
		}
		free(ver_json);
	}
	if (as_json) {
		printf("{\"ok\":true,\"registry\":\"%s\",\"name\":\"%s\",\"package\":", reg_clean, spec_name);
		fwrite(resp, 1, resp_len, stdout);
		fputs("}\n", stdout);
		free(resp);
		return 0;
	}
	hw_tui_ctx tui;
	hw_tui_init(&tui, stdout);
	int rc = hw_hnpm_format_pm_info((const char *)resp, resp_len, use_reg, &tui, time(NULL));
	free(resp);
	return rc == 0 ? 0 : 1;
}

static int cmd_pm_search(int argc, char **argv) {
	int as_json = 0;
	const char *query = NULL;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0)
			as_json = 1;
		else if (argv[i][0] != '-')
			query = argv[i];
	}
	if (!query || !query[0]) {
		hw_tui_ctx etui;
		hw_tui_init(&etui, stderr);
		hw_tui_error(&etui, "holywisp pm search", "missing search query", "usage: holywisp pm search <query> [--json]");
		return 2;
	}
	const char *reg = getenv("HW_NPM_REGISTRY");
	if (!reg || !reg[0]) reg = HW_NPM_DEFAULT_REGISTRY;
	size_t rlen = strlen(reg);
	const char *slash = (rlen > 0 && reg[rlen - 1] == '/') ? "" : "/";
	char tok[256] = "";
	(void)hw_hnpm_load_token(tok, sizeof(tok));

	char url[512];
	if (hw_hnpm_build_search_url(reg, query, url, sizeof(url)) != 0) {
		hw_tui_ctx etui;
		hw_tui_init(&etui, stderr);
		hw_tui_error(&etui, "holywisp pm search", "invalid search query or registry URL",
		             "usage: holywisp pm search <query> [--json]");
		return 2;
	}
	uint8_t *resp = NULL;
	size_t resp_len = 0;
	long status = 0;
	int got = hw_hnpm_http_get_accept(url, "application/json", tok[0] ? tok : NULL, &resp, &resp_len, &status);
	if (got != 0 || status < 200 || status >= 300) {
		/* Static pm.eli.gift serves -/v1/catalog; fall back to client-side filtering cleanly. */
		free(resp);
		resp = NULL;
		resp_len = 0;
		snprintf(url, sizeof(url), "%s%s-/v1/catalog", reg, slash);
		if (hw_hnpm_http_get_accept(url, "application/json", tok[0] ? tok : NULL, &resp, &resp_len, &status) != 0 ||
		    status < 200 || status >= 300) {
			hw_tui_ctx etui;
			hw_tui_init(&etui, stderr);
			char emsg[640];
			snprintf(emsg, sizeof(emsg), "%s returned HTTP %ld", url, status);
			hw_tui_error(&etui, "holywisp pm search", emsg, "check network connectivity or run 'holywisp pm status'");
			free(resp);
			return 1;
		}
	}
	if (as_json) {
		fwrite(resp, 1, resp_len, stdout);
		if (resp_len == 0 || resp[resp_len - 1] != '\n') putchar('\n');
		free(resp);
		return 0;
	}
	hw_tui_ctx tui;
	hw_tui_init(&tui, stdout);
	int rc = hw_hnpm_format_pm_search((const char *)resp, resp_len, query, &tui, time(NULL));
	free(resp);
	return rc == 0 ? 0 : 1;
}

static int cmd_pm_status(int argc, char **argv) {
	int as_json = 0;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--json") == 0) as_json = 1;
	}
	const char *reg = getenv("HW_NPM_REGISTRY");
	if (!reg || !reg[0]) reg = HW_NPM_DEFAULT_REGISTRY;
	size_t rlen = strlen(reg);
	const char *slash = (rlen > 0 && reg[rlen - 1] == '/') ? "" : "/";
	char url[512];
	snprintf(url, sizeof(url), "%s%s-/v1/catalog", reg, slash);

	char tok[256] = "";
	int has_token = (hw_hnpm_load_token(tok, sizeof(tok)) == 0 && tok[0] != '\0');
	char cas_dir[512] = "(no HOME)";
	(void)hw_hnpm_cas_root(cas_dir, sizeof(cas_dir));

	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	uint8_t *resp = NULL;
	size_t resp_len = 0;
	long status = 0;
	int got = hw_hnpm_http_get_accept(url, "application/json", NULL, &resp, &resp_len, &status);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	long latency_ms = (long)((t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L);
	if (latency_ms < 0) latency_ms = 0;

	if (as_json) {
		printf("{\"registry\":\"%s\",\"httpStatus\":%ld,\"latencyMs\":%ld,\"authenticated\":%s,\"maintainer\":\"%s\","
		       "\"maintainerUrl\":\"%s\"}\n",
		       reg, status, latency_ms, has_token ? "true" : "false", HW_PM_MAINTAINER_HANDLE, HW_PM_MAINTAINER_URL);
		free(resp);
		return (got == 0 && status >= 200 && status < 300) ? 0 : 1;
	}

	hw_tui_ctx tui;
	hw_tui_init(&tui, stdout);
	int rc = hw_hnpm_format_pm_status((got == 0) ? (const char *)resp : NULL, resp_len, reg, has_token, cas_dir,
	                                  latency_ms, status, &tui, time(NULL));
	free(resp);
	return rc == 0 ? 0 : 1;
}

static int cmd_pm_wrapped(const char *label, int (*fn)(int, char **), int argc, char **argv, const char *err_hint) {
	hw_tui_ctx tui, etui;
	hw_tui_init(&tui, stdout);
	hw_tui_init(&etui, stderr);

	char start_pill[64];
	hw_tui_fmt_pill(&tui, HW_TUI_PILL_INFO, "RUNNING", start_pill, sizeof(start_pill));
	hw_tui_section(&tui, label, start_pill);
	hw_tui_rule(&tui, 72);

	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	int rc = fn(argc, argv);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	long long secs = (long long)(t1.tv_sec - t0.tv_sec);
	char dur[32], end_pill[64], maint_s[160];
	hw_tui_fmt_duration(secs, dur, sizeof(dur));
	hw_tui_fmt_maintainer(&tui, 1, maint_s, sizeof(maint_s));

	if (rc == 0) {
		hw_tui_fmt_pill(&tui, HW_TUI_PILL_VERIFIED, "VERIFIED", end_pill, sizeof(end_pill));
		hw_tui_rule(&tui, 72);
		fprintf(tui.out, "%s %s completed in %s  |  maintainer %s\n", end_pill, label, dur, maint_s);
	} else {
		hw_tui_fmt_pill(&etui, HW_TUI_PILL_ERROR, "ERROR", end_pill, sizeof(end_pill));
		fprintf(etui.out, "%s %s failed (exit %d, %s)\n", end_pill, label, rc, dur);
		if (err_hint && err_hint[0]) hw_tui_hint(&etui, err_hint);
	}
	return rc;
}

static int cmd_pm(int argc, char **argv) {
	if (argc < 2) return cmd_pm_list(1, argv);
	const char *sub = argv[1];
	if (strcmp(sub, "--help") == 0) return cmd_pm_help_cmd(argc - 1, argv + 1);
	for (size_t i = 0; i < sizeof(k_pm_cmds) / sizeof(k_pm_cmds[0]); i++) {
		if (strcmp(sub, k_pm_cmds[i].name) == 0 || (k_pm_cmds[i].alias && strcmp(sub, k_pm_cmds[i].alias) == 0)) {
			return k_pm_cmds[i].fn(argc - 1, argv + 1);
		}
	}
	hw_tui_ctx etui;
	hw_tui_init(&etui, stderr);
	char emsg[160];
	snprintf(emsg, sizeof(emsg), "unknown subcommand '%s'", sub);
	hw_tui_error(
	    &etui, "holywisp pm", emsg,
	    "run 'holywisp pm help' for all subcommands (list, info, search, status, install, ci, add, remove, update, publish, login, whoami, logout, browse, prune, build, verify, deploy)");
	return 2;
}

int hw_hnpm_dispatch(int argc, char **argv) {
	if (argc < 2) return -1;
	const char *cmd = argv[1];

	if (strcmp(cmd, "help") == 0) {
		hw_tui_ctx tui;
		hw_tui_init(&tui, stdout);
		int pm_only = (argc >= 3 && (strcmp(argv[2], "pm") == 0 || strcmp(argv[2], "npm") == 0));
		return hw_hnpm_format_help(&tui, pm_only);
	}
	/* Allow explicit edge forwarding via `holywisp audit --edge`. */
	if (strcmp(cmd, "audit") == 0) {
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--edge") == 0) return -1;
		}
		return cmd_audit(argc - 1, argv + 1);
	}
	if (strcmp(cmd, "install") == 0) return cmd_install_or_ci(argc - 1, argv + 1, 0);
	if (strcmp(cmd, "ci") == 0) return cmd_install_or_ci(argc - 1, argv + 1, 1);
	if (strcmp(cmd, "add") == 0 || strcmp(cmd, "remove") == 0 || strcmp(cmd, "update-deps") == 0) {
		return cmd_add_remove_update(argc - 1, argv + 1);
	}
	if (strcmp(cmd, "update") == 0) return hw_hnpm_self_update_cli(argc - 1, argv + 1);
	if (strcmp(cmd, "run") == 0) return cmd_run(argc - 1, argv + 1);
	if (strcmp(cmd, "exec") == 0 || strcmp(cmd, "x") == 0) return cmd_exec(argc - 1, argv + 1, 0);
	if (strcmp(cmd, "dlx") == 0) return cmd_exec(argc - 1, argv + 1, 1);
	if (strcmp(cmd, "workspace") == 0 || strcmp(cmd, "ws") == 0) return cmd_workspace(argc - 1, argv + 1);
	if (strcmp(cmd, "pack") == 0) return cmd_pack(argc - 1, argv + 1);
	if (strcmp(cmd, "publish") == 0) return cmd_publish(argc - 1, argv + 1);
	if (strcmp(cmd, "pkg") == 0) return cmd_pkg(argc - 1, argv + 1);
	if (strcmp(cmd, "pm") == 0 || strcmp(cmd, "npm") == 0) return cmd_pm(argc - 1, argv + 1);
	if (strcmp(cmd, "login") == 0 || strcmp(cmd, "signin") == 0) return cmd_login(argc - 1, argv + 1);
	if (strcmp(cmd, "logout") == 0) return cmd_logout(argc - 1, argv + 1);
	if (strcmp(cmd, "cold") == 0) return hw_cold_main(argc - 1, argv + 1);
	if (strcmp(cmd, "pm-build") == 0) return hw_hnpm_pm_build_cli(argc - 1, argv + 1);
	if (strcmp(cmd, "pm-verify") == 0) return hw_hnpm_pm_verify_cli(argc - 1, argv + 1);
	if (strcmp(cmd, "pm-deploy") == 0) return hw_hnpm_pm_deploy_cli(argc - 1, argv + 1);
	if (strcmp(cmd, "cf") == 0) {
		int r = hw_hnpm_cf_cli(argc - 1, argv + 1);
		if (r >= 0) return r;
	}
	if (strcmp(cmd, "self-update") == 0) return hw_hnpm_self_update_cli(argc - 1, argv + 1);
	if (strcmp(cmd, "self-install") == 0) return hw_hnpm_self_install_cli(argc - 1, argv + 1);

	return -1;
}
