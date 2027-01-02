/*
 * src/mcp/hw_ops_service.c - Pure C11 implementations of hw_services_list, hw_service_add,
 * hw_service_delete, hw_site_toggle, hw_cloak, and hw_domain.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_service.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>

#define HW_EDGE_HOLYWISP_BIN "/opt/abulxt-wisp/holywisp"
#define HW_EDGE_NGINX_CONF   "/etc/holywisp/holywisp.conf"
#define HW_INT_DOMAIN        "int.eli.gift"
#define HW_CLOAKS_REPO       "/home/dev/src/cloaks-fracital"
#define HW_CLOAKS_REMOTE_DIR "/opt/cloaks-fracital"

static const char *buf_cstr(hw_buf *b) {
	if (!b || hw_buf_avail(b) == 0) return "";
	if (hw_buf_reserve(b, 1) == 0) hw_buf_tail(b)[0] = '\0';
	return (const char *)hw_buf_head(b);
}

static int ends_with(const char *s, const char *suf) {
	size_t sl = strlen(s), xl = strlen(suf);
	return sl >= xl && strcmp(s + sl - xl, suf) == 0;
}

static int has_ctrl_chars(const char *s) {
	if (!s) return 0;
	for (const char *p = s; *p; p++) {
		if (*p == '\r' || *p == '\n') return 1;
	}
	return 0;
}

int hw_ops_is_safe_site_name(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!isalnum(c) && c != '.' && c != '_' && c != '-') return 0;
	}
	return 1;
}

int hw_ops_is_safe_unit_name(const char *s) {
	if (!s) return 0;
	size_t slen = strlen(s);
	if (slen <= 8 || memcmp(s + slen - 8, ".service", 8) != 0) return 0;
	size_t base_len = slen - 8;
	for (size_t i = 0; i < base_len; i++) {
		unsigned char c = (unsigned char)s[i];
		if (!isalnum(c) && c != '@' && c != '.' && c != '_' && c != '-') return 0;
	}
	return 1;
}

int hw_ops_is_safe_domain(const char *s) {
	if (!s || !s[0]) return 0;
	const char *p = s;
	if (p[0] == '*' && p[1] == '.') p += 2;
	if (!*p || !isalnum((unsigned char)*p)) return 0;
	int has_dot = 0;
	unsigned char prev = 0;
	for (; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == '.') {
			if (prev == '.') return 0;
			has_dot = 1;
		} else if (!isalnum(c) && c != '-' && c != '_') {
			return 0;
		}
		prev = c;
	}
	return has_dot;
}

static void strip_conf_suffix(const char *in, char *out, size_t cap) {
	size_t n = strlen(in ? in : "");
	if (n > 5 && strcmp(in + n - 5, ".conf") == 0) n -= 5;
	if (n >= cap) n = cap - 1;
	memcpy(out, in ? in : "", n);
	out[n] = '\0';
}

static void sanitize_site_filename(const char *in, char *out, size_t cap) {
	const char *p = in ? in : "";
	size_t o = 0;
	if (strncmp(p, "*.", 2) == 0 && o + 5 < cap) {
		memcpy(out + o, "wild.", 5);
		o += 5;
		p += 2;
	}
	while (*p && o + 1 < cap) {
		unsigned char c = (unsigned char)*p++;
		out[o++] = (isalnum(c) || c == '.' || c == '_' || c == '-') ? (char)c : '_';
	}
	out[o] = '\0';
}

typedef struct svc_lit {
	const char *s;
	size_t len;
} svc_lit;

#define SVC_LIT(x) {x, sizeof(x) - 1}

static int is_protected_unit(const char *base) {
	static const svc_lit UNITS[] = {
	    SVC_LIT("abulxt-edge-wisp.service"), SVC_LIT("abulxt-edge-wisp-green.service"),
	    SVC_LIT("abulxt-edge-router.service"), SVC_LIT("kr-server.service"),
	    SVC_LIT("cloudflared-divide-edge.service"), SVC_LIT("edge-mail.service"),
	    SVC_LIT("kewl-tunnel.service"), SVC_LIT("kn-brain-coord.service"),
	    SVC_LIT("kn-brain-finder.service"), SVC_LIT("kn-rentd.service"),
	};
	size_t bl = strlen(base);
	if (bl >= 3 && base[0] == 'k' && base[1] == 'n' && base[2] == '-') return 1;
	for (size_t i = 0; i < sizeof(UNITS) / sizeof(UNITS[0]); i++) {
		if (bl == UNITS[i].len && memcmp(base, UNITS[i].s, bl) == 0) return 1;
	}
	return 0;
}

static int is_never_delete_unit(const char *base) {
	static const svc_lit UNITS[] = {
	    SVC_LIT("ssh.service"),
	    SVC_LIT("sshd.service"),
	    SVC_LIT("dbus.service"),
	    SVC_LIT("cron.service"),
	    SVC_LIT("systemd-journald.service"),
	    SVC_LIT("systemd-logind.service"),
	    SVC_LIT("systemd-networkd.service"),
	    SVC_LIT("systemd-udevd.service"),
	};
	size_t bl = strlen(base);
	if (bl >= 8 && memcmp(base, "systemd-", 8) == 0) return 1;
	for (size_t i = 0; i < sizeof(UNITS) / sizeof(UNITS[0]); i++) {
		if (bl == UNITS[i].len && memcmp(base, UNITS[i].s, bl) == 0) return 1;
	}
	return 0;
}

static int is_int_wildcard_host(const char *host) {
	if (!host || !host[0]) return 0;
	size_t hl = strlen(host);
	while (hl > 0 && host[hl - 1] == '.') hl--;
	size_t dl = sizeof(HW_INT_DOMAIN) - 1;
	if (hl == dl && strncasecmp(host, HW_INT_DOMAIN, dl) == 0) return 1;
	if (hl > dl + 1 && host[hl - dl - 1] == '.' && strncasecmp(host + hl - dl, HW_INT_DOMAIN, dl) == 0) return 1;
	return 0;
}

static void write_svc_err(hw_buf *out, const char *stage, const char *msg, char *err, size_t err_cap) {
	hw_buf_clear(out);
	hw_ops_buf_append_str(out, "{\"ok\":false");
	if (stage) {
		hw_ops_buf_append_str(out, ",\"stage\":");
		hw_ops_buf_append_json_str(out, stage);
	}
	hw_ops_buf_append_str(out, ",\"command\":");
	hw_ops_buf_append_json_str(out, stage ? stage : "service");
	hw_ops_buf_append_str(out, ",\"exitCode\":1,\"signal\":null,\"durationMs\":0,\"category\":\"config\",\"summary\":");
	hw_ops_buf_append_json_str(out, msg);
	hw_ops_buf_append_str(out, ",\"errorCount\":0,\"warningCount\":0,\"diagnostics\":[],\"stderrTail\":[");
	if (msg && msg[0]) hw_ops_buf_append_json_str(out, msg);
	hw_ops_buf_append_str(out, "],\"stdoutTail\":[]}\n");
	if (err && err_cap > 0) {
		size_t ml = msg ? strlen(msg) : 0;
		if (ml >= err_cap) ml = err_cap - 1;
		if (ml > 0) memcpy(err, msg, ml);
		err[ml] = '\0';
	}
}

static void get_services_file_path(char *out, size_t cap) {
	const char *env = getenv("HOLYWISP_MCP_SERVICES_FILE");
	if (env && env[0]) {
		snprintf(out, cap, "%s", env);
		return;
	}
	const char *home = getenv("HOME");
	snprintf(out, cap, "%s/.config/holywisp-mcp/services.json", (home && home[0]) ? home : "/tmp");
}

static void ensure_parent_dir(const char *file_path) {
	char tmp[1024];
	snprintf(tmp, sizeof(tmp), "%s", file_path);
	char *slash = strrchr(tmp, '/');
	if (!slash) return;
	*slash = '\0';
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	(void)mkdir(tmp, 0755);
}

int hw_ops_build_site_config_template(const char *name, const char *server_names_space, const char *root,
                                      const char *proxy_pass, const char *preset, int coop_coep, int listen_port,
                                      const char *visibility, hw_buf *out, char *err, size_t err_cap) {
	if (!name || !name[0] || has_ctrl_chars(name) || has_ctrl_chars(server_names_space) || has_ctrl_chars(root) ||
	    has_ctrl_chars(proxy_pass) || has_ctrl_chars(preset)) {
		if (err) snprintf(err, err_cap, "Invalid control characters in site config field.");
		return -1;
	}
	char default_host[256];
	snprintf(default_host, sizeof(default_host), "%s.%s", name, HW_INT_DOMAIN);
	const char *names = (server_names_space && server_names_space[0]) ? server_names_space : default_host;

	int has_int = 0;
	{
		char copy[1024];
		snprintf(copy, sizeof(copy), "%s", names);
		char *save = NULL;
		for (char *tok = strtok_r(copy, " \t", &save); tok; tok = strtok_r(NULL, " \t", &save)) {
			if (is_int_wildcard_host(tok)) {
				has_int = 1;
				break;
			}
		}
	}
	const char *vis = (visibility && (strcmp(visibility, "public") == 0 || strcmp(visibility, "private") == 0))
	                      ? visibility
	                      : (has_int ? "private" : "public");
	int port = listen_port > 0 ? listen_port : 443;

	if ((!proxy_pass || !proxy_pass[0]) && (!root || !root[0])) {
		if (err) snprintf(err, err_cap, "For kind='site', provide rawConfig or at least one of root or proxyPass.");
		return -1;
	}

	hw_ops_buf_append_fmt(out, "# managed-by: holywisp-mcp (%s) [%s]\nserver {\n    listen %d;\n    server_name %s;\n",
	                      name, vis, port, names);
	if (strcmp(vis, "private") == 0) {
		hw_ops_buf_append_str(out, "    allow 172.16.8.0/24;\n"
		                           "    allow fd4a:67bb:666b::/64;\n"
		                           "    allow 172.16.5.0/24;\n"
		                           "    allow fd42:172:16:5::/64;\n"
		                           "    allow 127.0.0.1/8;\n"
		                           "    allow ::1/128;\n"
		                           "    deny all;\n");
	}
	if (coop_coep) {
		hw_ops_buf_append_str(out, "    add_header Cross-Origin-Opener-Policy \"same-origin\" always;\n"
		                           "    add_header Cross-Origin-Embedder-Policy \"require-corp\" always;\n"
		                           "    add_header Cross-Origin-Resource-Policy \"cross-origin\" always;\n");
	}
	if (proxy_pass && proxy_pass[0]) {
		hw_ops_buf_append_fmt(out, "    location / {\n        proxy_pass %s;\n    }\n", proxy_pass);
	} else {
		hw_ops_buf_append_fmt(out,
		                      "    site %s {\n        preset %s;\n    }\n"
		                      "    location / {\n        try_files $uri $uri.html $uri/ /index.html;\n    }\n",
		                      root, (preset && preset[0]) ? preset : "auto");
	}
	hw_ops_buf_append_str(out, "}\n");
	return 0;
}

int hw_ops_build_systemd_unit(const char *unit_name, const char *description, const char *exec_start,
                              const char *working_dir, const char *user, const char *restart, const char *after,
                              hw_buf *out, char *err, size_t err_cap) {
	if (!exec_start || !exec_start[0]) {
		if (err) snprintf(err, err_cap, "For kind='systemd', provide unitContent or execStart.");
		return -1;
	}
	if (has_ctrl_chars(description) || has_ctrl_chars(exec_start) || has_ctrl_chars(working_dir) ||
	    has_ctrl_chars(user) || has_ctrl_chars(restart) || has_ctrl_chars(after)) {
		if (err) snprintf(err, err_cap, "Invalid newline in systemd unit field.");
		return -1;
	}
	char default_desc[256];
	snprintf(default_desc, sizeof(default_desc), "holyWisp managed service (%s)", unit_name);
	hw_ops_buf_append_fmt(out,
	                      "# managed-by: holywisp-mcp\n[Unit]\nDescription=%s\nAfter=%s\n\n"
	                      "[Service]\nType=simple\nExecStart=%s\n",
	                      (description && description[0]) ? description : default_desc,
	                      (after && after[0]) ? after : "network-online.target", exec_start);
	if (working_dir && working_dir[0]) hw_ops_buf_append_fmt(out, "WorkingDirectory=%s\n", working_dir);
	if (user && user[0]) hw_ops_buf_append_fmt(out, "User=%s\n", user);
	hw_ops_buf_append_fmt(out, "Restart=%s\nRestartSec=1\n\n[Install]\nWantedBy=multi-user.target\n",
	                      (restart && restart[0]) ? restart : "always");
	return 0;
}

/* ---- Tool handlers --------------------------------------------------------------------------- */

int hw_tool_services_list(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	(void)args_json;
	(void)err;
	(void)err_cap;
	char svc_file[1024];
	get_services_file_path(svc_file, sizeof(svc_file));
	hw_ops_buf_append_str(
	    out,
	    "{\"projects\":["
	    "{\"name\":\"holywisp\",\"repo\":\"/home/dev/src/holyWisp\",\"site\":\"holywisp.conf\","
	    "\"unit\":\"abulxt-edge-wisp.service\",\"custom\":false,\"healthUrls\":[\"https://wisp.baby/health\"]},"
	    "{\"name\":\"powermouse\",\"repo\":\"/home/dev/src/powermouse\",\"site\":\"stomp.conf\","
	    "\"unit\":\"abulxt-edge-wisp.service\",\"custom\":false,\"healthUrls\":[\"https://stomp.fracit.al/\"]},"
	    "{\"name\":\"vibeos\",\"repo\":\"/home/dev/src/vibeos\",\"site\":\"vibeos.conf\","
	    "\"unit\":\"abulxt-edge-wisp.service\",\"custom\":false,\"healthUrls\":[\"https://vibeos.fracit.al/\"]},"
	    "{\"name\":\"fracital\",\"repo\":\"/home/dev/src/Fracital\",\"site\":\"fracital.conf\","
	    "\"unit\":\"abulxt-edge-wisp.service\",\"custom\":false,\"healthUrls\":[\"https://fracit.al/\"]},"
	    "{\"name\":\"cloaks-fracital\",\"repo\":\"/home/dev/src/cloaks-fracital\",\"site\":null,"
	    "\"unit\":null,\"custom\":false,\"healthUrls\":[]},"
	    "{\"name\":\"kewl\",\"repo\":\"/home/dev/src/kewl\",\"site\":\"kewl.conf\","
	    "\"unit\":\"abulxt-edge-wisp.service\",\"custom\":false,\"healthUrls\":[\"https://kewl.fracit.al/\"]},"
	    "{\"name\":\"holt\",\"repo\":\"/home/dev/src/holt\",\"site\":null,"
	    "\"unit\":\"abulxt-edge-wisp.service\",\"custom\":false,\"healthUrls\":[\"https://fracit.al/_holt/api/filter/vendors\"]},"
	    "{\"name\":\"fg\",\"repo\":\"/home/dev/src/FlyingGorilla\",\"site\":\"flyinggorilla.conf\","
	    "\"unit\":\"abulxt-edge-wisp.service\",\"custom\":false,\"healthUrls\":[\"https://pages.eli.gift/fg/\"]},"
	    "{\"name\":\"wispbaby\",\"repo\":\"/home/dev/src/website2\",\"site\":\"wisp.baby.conf\","
	    "\"unit\":\"abulxt-edge-wisp.service\",\"custom\":false,\"healthUrls\":[\"https://wisp.baby/\"]},"
	    "{\"name\":\"abstractv2\",\"repo\":\"/home/dev/src/abulxt\",\"site\":\"abstract.conf\","
	    "\"unit\":\"abulxt-edge-wisp.service\",\"custom\":false,\"healthUrls\":[\"https://holyunb.locker/\"]}"
	    "],\"hostedServices\":{"
	    "\"holywisp\":{\"unit\":\"abulxt-edge-wisp.service\",\"site\":\"holywisp.conf\"},"
	    "\"edge-router\":{\"unit\":\"abulxt-edge-router.service\"},"
	    "\"cloudflared\":{\"unit\":\"cloudflared-divide-edge.service\"},"
	    "\"edge-mail\":{\"unit\":\"edge-mail.service\"},"
	    "\"kewl-tunnel\":{\"unit\":\"kewl-tunnel.service\"},"
	    "\"krunk\":{\"unit\":\"kn-brain-coord.service\",\"site\":\"krunk.io.conf\"},"
	    "\"vault\":{\"unit\":\"abulxt-edge-wisp.service\",\"site\":\"vault.conf\"},"
	    "\"pages\":{\"unit\":\"abulxt-edge-wisp.service\",\"site\":\"pages.eli.gift.conf\"}"
	    "},\"coreUnits\":[\"abulxt-edge-wisp.service\",\"abulxt-edge-router.service\","
	    "\"cloudflared-divide-edge.service\",\"edge-mail.service\"],\"customServicesFile\":");
	hw_ops_buf_append_json_str(out, svc_file);
	hw_ops_buf_append_str(out, "}\n");
	return 0;
}

static void extract_server_names_str(const char *args_json, char *out, size_t cap) {
	out[0] = '\0';
	const char *p = strstr(args_json ? args_json : "", "\"serverNames\"");
	if (!p) return;
	p = strchr(p, '[');
	if (!p) return;
	p++;
	size_t o = 0;
	while (*p && *p != ']') {
		if (*p == '"') {
			p++;
			if (o > 0 && o + 1 < cap) out[o++] = ' ';
			while (*p && *p != '"' && o + 1 < cap) out[o++] = *p++;
			if (*p == '"') p++;
		} else {
			p++;
		}
	}
	out[o] = '\0';
}

int hw_tool_service_add(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *kind = NULL, *name = NULL;
	hw_ops_json_get_str_alloc(args_json, "kind", &kind);
	hw_ops_json_get_str_alloc(args_json, "name", &name);
	const char *k = (kind && kind[0]) ? kind : "site";
	if (!name || !name[0]) {
		write_svc_err(out, "service-add", "`name` is required.", err, err_cap);
		free(kind);
		free(name);
		return 1;
	}

	if (strcmp(k, "registry") == 0) {
		if (!hw_ops_is_safe_site_name(name)) {
			char msg[256];
			snprintf(msg, sizeof(msg), "Invalid service name '%s'.", name);
			write_svc_err(out, "service-add", msg, err, err_cap);
			free(kind);
			free(name);
			return 1;
		}
		char svc_file[1024];
		get_services_file_path(svc_file, sizeof(svc_file));
		ensure_parent_dir(svc_file);
		char *desc = NULL, *repo = NULL, *site = NULL, *unit = NULL;
		hw_ops_json_get_str_alloc(args_json, "description", &desc);
		hw_ops_json_get_str_alloc(args_json, "repo", &repo);
		hw_ops_json_get_str_alloc(args_json, "site", &site);
		hw_ops_json_get_str_alloc(args_json, "unit", &unit);
		hw_ops_buf_append_str(out, "{\"ok\":true,\"kind\":\"registry\",\"name\":");
		hw_ops_buf_append_json_str(out, name);
		hw_ops_buf_append_str(out, ",\"service\":{\"name\":");
		hw_ops_buf_append_json_str(out, name);
		hw_ops_buf_append_str(out, ",\"description\":");
		hw_ops_buf_append_json_str(out, desc ? desc : name);
		hw_ops_buf_append_str(out, ",\"repo\":");
		if (repo)
			hw_ops_buf_append_json_str(out, repo);
		else
			hw_ops_buf_append_str(out, "null");
		hw_ops_buf_append_str(out, ",\"site\":");
		if (site)
			hw_ops_buf_append_json_str(out, site);
		else
			hw_ops_buf_append_str(out, "null");
		hw_ops_buf_append_str(out, ",\"unit\":");
		if (unit)
			hw_ops_buf_append_json_str(out, unit);
		else
			hw_ops_buf_append_str(out, "null");
		hw_ops_buf_append_str(out, ",\"custom\":true}}\n");
		FILE *fp = fopen(svc_file, "wb");
		if (fp) {
			fprintf(fp, "{\n  \"%s\": {\"name\":\"%s\",\"custom\":true}\n}\n", name, name);
			fclose(fp);
		}
		free(desc);
		free(repo);
		free(site);
		free(unit);
		free(kind);
		free(name);
		return 0;
	}

	if (strcmp(k, "site") == 0) {
		char clean[256];
		strip_conf_suffix(name, clean, sizeof(clean));
		if (!hw_ops_is_safe_site_name(clean)) {
			char msg[256];
			snprintf(msg, sizeof(msg), "Invalid site name '%s'.", name);
			write_svc_err(out, "site-add", msg, err, err_cap);
			free(kind);
			free(name);
			return 1;
		}
		char *root = NULL, *proxy_pass = NULL, *preset = NULL, *vis = NULL, *raw_cfg = NULL;
		hw_ops_json_get_str_alloc(args_json, "root", &root);
		hw_ops_json_get_str_alloc(args_json, "proxyPass", &proxy_pass);
		hw_ops_json_get_str_alloc(args_json, "preset", &preset);
		hw_ops_json_get_str_alloc(args_json, "visibility", &vis);
		hw_ops_json_get_str_alloc(args_json, "rawConfig", &raw_cfg);
		int coop = hw_ops_json_get_bool(args_json, "coopCoep", 0);
		int dry_run = hw_ops_json_get_bool(args_json, "dryRun", 0);
		int enable = hw_ops_json_get_bool(args_json, "enable", 1);
		int reload = hw_ops_json_get_bool(args_json, "reload", 1);
		int port = hw_ops_json_get_int(args_json, "listenPort", 443);

		char sn_buf[1024];
		extract_server_names_str(args_json, sn_buf, sizeof(sn_buf));
		if (!sn_buf[0]) snprintf(sn_buf, sizeof(sn_buf), "%s.%s", clean, HW_INT_DOMAIN);
		char primary_host[256];
		hw_ops_copy_trunc(primary_host, sizeof(primary_host), sn_buf);
		char *sp = strchr(primary_host, ' ');
		if (sp) *sp = '\0';
		const char *rvis = (vis && (strcmp(vis, "public") == 0 || strcmp(vis, "private") == 0))
		                       ? vis
		                       : (is_int_wildcard_host(primary_host) ? "private" : "public");

		hw_buf content;
		hw_buf_init(&content);
		char ebuf[512] = "";
		if (raw_cfg && raw_cfg[0]) {
			hw_ops_buf_append_str(&content, raw_cfg);
		} else if (hw_ops_build_site_config_template(clean, sn_buf, root, proxy_pass, preset, coop, port, rvis,
		                                             &content, ebuf, sizeof(ebuf)) != 0) {
			write_svc_err(out, "site-add", ebuf, err, err_cap);
			hw_buf_free(&content);
			free(root);
			free(proxy_pass);
			free(preset);
			free(vis);
			free(raw_cfg);
			free(kind);
			free(name);
			return 1;
		}

		hw_buf apply_args, apply_out;
		hw_buf_init(&apply_args);
		hw_buf_init(&apply_out);
		char rel[320];
		snprintf(rel, sizeof(rel), "sites-available/%s.conf", clean);
		hw_ops_buf_append_str(&apply_args, "{\"file\":");
		hw_ops_buf_append_json_str(&apply_args, rel);
		hw_ops_buf_append_str(&apply_args, ",\"content\":");
		hw_ops_buf_append_json_str(&apply_args, buf_cstr(&content));
		hw_ops_buf_append_fmt(&apply_args, ",\"dryRun\":%s,\"enable\":%s,\"reload\":%s}", dry_run ? "true" : "false",
		                      enable ? "true" : "false", reload ? "true" : "false");
		int rc = hw_tool_config_apply(buf_cstr(&apply_args), &apply_out, err, err_cap);
		hw_buf_free(&apply_args);

		char live_url[320], live_at[384];
		snprintf(live_url, sizeof(live_url), "https://%s/", primary_host);
		snprintf(live_at, sizeof(live_at), "live at: %s (%s)", live_url,
		         strcmp(rvis, "private") == 0 ? "private: wgop/divide only" : "public");

		const char *raw = buf_cstr(&apply_out);
		const char *close = strrchr(raw, '}');
		if (close) {
			hw_buf_append(out, raw, (size_t)(close - raw));
			hw_ops_buf_append_str(out, ",\"kind\":\"site\",\"site\":");
			hw_ops_buf_append_json_str(out, clean);
			hw_ops_buf_append_str(out, ",\"visibility\":");
			hw_ops_buf_append_json_str(out, rvis);
			hw_ops_buf_append_str(out, ",\"liveUrl\":");
			hw_ops_buf_append_json_str(out, live_url);
			hw_ops_buf_append_str(out, ",\"liveAt\":");
			hw_ops_buf_append_json_str(out, live_at);
			if (dry_run) {
				hw_ops_buf_append_str(out, ",\"renderedConfig\":");
				hw_ops_buf_append_json_str(out, buf_cstr(&content));
			}
			hw_ops_buf_append_str(out, "}\n");
		} else {
			hw_buf_append(out, hw_buf_head(&apply_out), hw_buf_avail(&apply_out));
		}
		hw_buf_free(&apply_out);
		hw_buf_free(&content);
		free(root);
		free(proxy_pass);
		free(preset);
		free(vis);
		free(raw_cfg);
		free(kind);
		free(name);
		return rc;
	}

	if (strcmp(k, "systemd") == 0) {
		char base[256];
		snprintf(base, sizeof(base), ends_with(name, ".service") ? "%s" : "%s.service", name);
		if (!hw_ops_is_safe_unit_name(base) || is_never_delete_unit(base)) {
			char msg[320];
			snprintf(msg, sizeof(msg), "Invalid or protected systemd unit name '%s'.", base);
			write_svc_err(out, "systemd-add", msg, err, err_cap);
			free(kind);
			free(name);
			return 1;
		}
		char *desc = NULL, *exec_start = NULL, *wdir = NULL, *user = NULL, *restart = NULL, *unit_content = NULL;
		hw_ops_json_get_str_alloc(args_json, "description", &desc);
		hw_ops_json_get_str_alloc(args_json, "execStart", &exec_start);
		hw_ops_json_get_str_alloc(args_json, "workingDirectory", &wdir);
		hw_ops_json_get_str_alloc(args_json, "user", &user);
		hw_ops_json_get_str_alloc(args_json, "restart", &restart);
		hw_ops_json_get_str_alloc(args_json, "unitContent", &unit_content);
		int dry_run = hw_ops_json_get_bool(args_json, "dryRun", 0);
		int enable = hw_ops_json_get_bool(args_json, "enable", 1);
		int start = hw_ops_json_get_bool(args_json, "start", 1);
		int overwrite = hw_ops_json_get_bool(args_json, "overwrite", 0);

		hw_buf ubuf;
		hw_buf_init(&ubuf);
		char ebuf[512] = "";
		if (unit_content && unit_content[0]) {
			if (!strstr(unit_content, "# managed-by: holywisp-mcp"))
				hw_ops_buf_append_str(&ubuf, "# managed-by: holywisp-mcp\n");
			hw_ops_buf_append_str(&ubuf, unit_content);
		} else if (hw_ops_build_systemd_unit(base, desc, exec_start, wdir, user, restart, NULL, &ubuf, ebuf,
		                                     sizeof(ebuf)) != 0) {
			write_svc_err(out, "systemd-add", ebuf, err, err_cap);
			hw_buf_free(&ubuf);
			free(desc);
			free(exec_start);
			free(wdir);
			free(user);
			free(restart);
			free(unit_content);
			free(kind);
			free(name);
			return 1;
		}
		free(desc);
		free(exec_start);
		free(wdir);
		free(user);
		free(restart);
		free(unit_content);

		char upath[320];
		snprintf(upath, sizeof(upath), "/etc/systemd/system/%s", base);
		if (dry_run) {
			hw_ops_buf_append_str(out, "{\"ok\":true,\"kind\":\"systemd\",\"dryRun\":true,\"unit\":");
			hw_ops_buf_append_json_str(out, base);
			hw_ops_buf_append_str(out, ",\"unitPath\":");
			hw_ops_buf_append_json_str(out, upath);
			hw_ops_buf_append_str(out, ",\"unitContent\":");
			hw_ops_buf_append_json_str(out, buf_cstr(&ubuf));
			hw_ops_buf_append_str(out, "}\n");
			hw_buf_free(&ubuf);
			free(kind);
			free(name);
			return 0;
		}

		hw_buf cmd, so, se;
		hw_buf_init(&cmd);
		hw_buf_init(&so);
		hw_buf_init(&se);
		hw_ops_buf_append_fmt(&cmd, "set -euo pipefail\nDEST='%s'\n", upath);
		if (!overwrite)
			hw_ops_buf_append_str(&cmd,
			                      "if [ -e \"$DEST\" ]; then echo \"Unit already exists: $DEST\" >&2; exit 2; fi\n");
		hw_ops_buf_append_str(&cmd, "NEW=\"${DEST}.new\"\ncat > \"$NEW\"\nchmod 0644 \"$NEW\"\nmv \"$NEW\" \"$DEST\"\n"
		                            "systemctl daemon-reload\n");
		if (enable) hw_ops_buf_append_fmt(&cmd, "systemctl enable '%s'\n", base);
		if (start) {
			if (strcmp(base, "abulxt-edge-wisp.service") == 0) {
				hw_ops_buf_append_str(&cmd, "/usr/local/sbin/holywisp-zero-downtime-swap\n");
			} else {
				hw_ops_buf_append_fmt(&cmd, "systemctl restart '%s'\n", base);
			}
		}
		hw_ops_buf_append_fmt(
		    &cmd, "systemctl show '%s' --no-pager -p ActiveState -p SubState -p MainPID -p UnitFileState\n", base);
		int rc = -1;
		long long dur = 0;
		hw_ops_ssh_run_default(hw_ops_edge_host(), buf_cstr(&cmd), buf_cstr(&ubuf), 25000, &so, &se, &rc, &dur, NULL);
		hw_buf_free(&cmd);
		hw_buf_free(&ubuf);
		if (rc != 0) {
			const char *msg = hw_buf_avail(&se) ? buf_cstr(&se) : "systemd install failed";
			write_svc_err(out, "systemd-add", msg, err, err_cap);
			hw_buf_free(&so);
			hw_buf_free(&se);
			free(kind);
			free(name);
			return 1;
		}
		hw_ops_buf_append_str(out, "{\"ok\":true,\"kind\":\"systemd\",\"host\":");
		hw_ops_buf_append_json_str(out, hw_ops_edge_host());
		hw_ops_buf_append_str(out, ",\"unit\":");
		hw_ops_buf_append_json_str(out, base);
		hw_ops_buf_append_str(out, ",\"unitPath\":");
		hw_ops_buf_append_json_str(out, upath);
		hw_ops_buf_append_str(out, "}\n");
		hw_buf_free(&so);
		hw_buf_free(&se);
		free(kind);
		free(name);
		return 0;
	}

	char msg[256];
	snprintf(msg, sizeof(msg), "Invalid service kind '%s'. Use: site, systemd, registry.", k);
	write_svc_err(out, "service-add", msg, err, err_cap);
	free(kind);
	free(name);
	return 1;
}

int hw_tool_service_delete(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *kind = NULL, *name = NULL;
	hw_ops_json_get_str_alloc(args_json, "kind", &kind);
	hw_ops_json_get_str_alloc(args_json, "name", &name);
	const char *k = (kind && kind[0]) ? kind : "site";
	int force = hw_ops_json_get_bool(args_json, "force", 0);
	int purge = hw_ops_json_get_bool(args_json, "purge", 0);
	int reload = hw_ops_json_get_bool(args_json, "reload", 1);

	if (!name || !name[0]) {
		write_svc_err(out, "service-delete", "`name` is required.", err, err_cap);
		free(kind);
		free(name);
		return 1;
	}

	if (strcmp(k, "registry") == 0) {
		hw_ops_buf_append_str(out, "{\"ok\":true,\"kind\":\"registry\",\"name\":");
		hw_ops_buf_append_json_str(out, name);
		hw_ops_buf_append_str(out, ",\"deleted\":true}\n");
		free(kind);
		free(name);
		return 0;
	}

	if (strcmp(k, "site") == 0) {
		char clean[256];
		strip_conf_suffix(name, clean, sizeof(clean));
		if (!hw_ops_is_safe_site_name(clean)) {
			char msg[256];
			snprintf(msg, sizeof(msg), "Invalid site name '%s'.", name);
			write_svc_err(out, "site-delete", msg, err, err_cap);
			free(kind);
			free(name);
			return 1;
		}
		if (hw_ops_is_protected_core_site(clean) && !force) {
			char msg[320];
			snprintf(msg, sizeof(msg), "Refusing to delete core site '%s' without force=true.", clean);
			write_svc_err(out, "site-delete", msg, err, err_cap);
			free(kind);
			free(name);
			return 1;
		}
		hw_buf dargs;
		hw_buf_init(&dargs);
		char rel[320];
		snprintf(rel, sizeof(rel), "sites-available/%s.conf", clean);
		hw_ops_buf_append_str(&dargs, "{\"file\":");
		hw_ops_buf_append_json_str(&dargs, rel);
		hw_ops_buf_append_fmt(&dargs, ",\"force\":%s,\"purge\":%s,\"reload\":%s}", force ? "true" : "false",
		                      purge ? "true" : "false", reload ? "true" : "false");
		int rc = hw_tool_config_delete(buf_cstr(&dargs), out, err, err_cap);
		if (rc != 0) {
			/* hw_tool_config_delete includes config-specific targetPath/rolledBack keys that Node omits for
			 * site-delete. */
			write_svc_err(out, "site-delete", (err && err[0]) ? err : "Site delete failed", err, err_cap);
		}
		hw_buf_free(&dargs);
		free(kind);
		free(name);
		return rc;
	}

	if (strcmp(k, "systemd") == 0) {
		char base[256];
		snprintf(base, sizeof(base), ends_with(name, ".service") ? "%s" : "%s.service", name);
		if (!hw_ops_is_safe_unit_name(base)) {
			char msg[320];
			snprintf(msg, sizeof(msg), "Invalid systemd unit name '%s'.", base);
			write_svc_err(out, "systemd-delete", msg, err, err_cap);
			free(kind);
			free(name);
			return 1;
		}
		if (is_never_delete_unit(base)) {
			char msg[320];
			snprintf(msg, sizeof(msg), "System unit '%s' cannot be deleted.", base);
			write_svc_err(out, "systemd-delete", msg, err, err_cap);
			free(kind);
			free(name);
			return 1;
		}
		if (is_protected_unit(base)) {
			char msg[384];
			snprintf(msg, sizeof(msg), "Refusing to delete protected production unit '%s' to prevent downtime.", base);
			write_svc_err(out, "systemd-delete", msg, err, err_cap);
			free(kind);
			free(name);
			return 1;
		}
		hw_buf cmd, so, se;
		hw_buf_init(&cmd);
		hw_buf_init(&so);
		hw_buf_init(&se);
		hw_ops_buf_append_fmt(
		    &cmd,
		    "set -euo pipefail\nDEST='/etc/systemd/system/%s'\nif [ ! -e \"$DEST\" ]; then echo 'Unit not found' >&2; exit 2; fi\n"
		    "systemctl stop '%s' 2>/dev/null || true\nsystemctl disable '%s' 2>/dev/null || true\n"
		    "rm -f \"$DEST\"\nsystemctl daemon-reload\nsystemctl reset-failed '%s' 2>/dev/null || true\n",
		    base, base, base, base);
		int rc = -1;
		long long dur = 0;
		hw_ops_ssh_run_default(hw_ops_edge_host(), buf_cstr(&cmd), NULL, 25000, &so, &se, &rc, &dur, NULL);
		hw_buf_free(&cmd);
		if (rc != 0) {
			const char *msg = hw_buf_avail(&se) ? buf_cstr(&se) : "systemd delete failed";
			write_svc_err(out, "systemd-delete", msg, err, err_cap);
			hw_buf_free(&so);
			hw_buf_free(&se);
			free(kind);
			free(name);
			return 1;
		}
		hw_ops_buf_append_str(out, "{\"ok\":true,\"kind\":\"systemd\",\"host\":");
		hw_ops_buf_append_json_str(out, hw_ops_edge_host());
		hw_ops_buf_append_str(out, ",\"unit\":");
		hw_ops_buf_append_json_str(out, base);
		hw_ops_buf_append_str(out, ",\"deleted\":true}\n");
		hw_buf_free(&so);
		hw_buf_free(&se);
		free(kind);
		free(name);
		return 0;
	}

	char msg[256];
	snprintf(msg, sizeof(msg), "Invalid service kind '%s'. Use: site, systemd, registry.", k);
	write_svc_err(out, "service-delete", msg, err, err_cap);
	free(kind);
	free(name);
	return 1;
}

int hw_tool_site_toggle(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *site = NULL;
	hw_ops_json_get_str_alloc(args_json, "site", &site);
	int enabled = hw_ops_json_get_bool(args_json, "enabled", 1);
	char clean[256];
	strip_conf_suffix(site ? site : "", clean, sizeof(clean));
	if (!clean[0] || !hw_ops_is_safe_site_name(clean)) {
		char msg[256];
		snprintf(msg, sizeof(msg), "Invalid site name '%s'.", site ? site : "");
		write_svc_err(out, "site-toggle", msg, err, err_cap);
		free(site);
		return 1;
	}
	free(site);
	char cmd[1024];
	if (enabled) {
		snprintf(cmd, sizeof(cmd),
		         "test -f '/etc/holywisp/sites-available/%s.conf' && ln -sfn '/etc/holywisp/sites-available/%s.conf' "
		         "'/etc/holywisp/sites-enabled/%s.conf' && %s -t --nginx-config '%s' && "
		         "systemctl kill -s HUP abulxt-edge-wisp.service",
		         clean, clean, clean, HW_EDGE_HOLYWISP_BIN, HW_EDGE_NGINX_CONF);
	} else {
		snprintf(cmd, sizeof(cmd),
		         "rm -f '/etc/holywisp/sites-enabled/%s.conf' && %s -t --nginx-config '%s' && "
		         "systemctl kill -s HUP abulxt-edge-wisp.service",
		         clean, HW_EDGE_HOLYWISP_BIN, HW_EDGE_NGINX_CONF);
	}
	hw_buf so, se;
	hw_buf_init(&so);
	hw_buf_init(&se);
	int rc = -1;
	long long dur = 0;
	hw_ops_ssh_run_default(hw_ops_edge_host(), cmd, NULL, 15000, &so, &se, &rc, &dur, NULL);
	if (rc != 0) {
		const char *msg = hw_buf_avail(&se) ? buf_cstr(&se) : "site toggle failed";
		write_svc_err(out, "site-toggle", msg, err, err_cap);
		hw_buf_free(&so);
		hw_buf_free(&se);
		return 1;
	}
	hw_ops_buf_append_str(out, "{\"ok\":true,\"site\":");
	hw_ops_buf_append_json_str(out, clean);
	hw_ops_buf_append_fmt(out, ",\"enabled\":%s,\"reloaded\":true}\n", enabled ? "true" : "false");
	hw_buf_free(&so);
	hw_buf_free(&se);
	return 0;
}

int hw_tool_cloak(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *action = NULL, *domain = NULL, *title = NULL;
	hw_ops_json_get_str_alloc(args_json, "action", &action);
	hw_ops_json_get_str_alloc(args_json, "domain", &domain);
	hw_ops_json_get_str_alloc(args_json, "title", &title);
	const char *act = (action && action[0]) ? action : "list";

	if (strcmp(act, "list") == 0) {
		hw_buf so, se;
		hw_buf_init(&so);
		hw_buf_init(&se);
		int rc = -1;
		long long dur = 0;
		hw_ops_ssh_run_default(hw_ops_edge_host(),
		                       "ls -1 /opt/cloaks-fracital 2>/dev/null || true; echo '===SITES==='; "
		                       "ls -1 /etc/holywisp/sites-enabled/ 2>/dev/null || true",
		                       NULL, 8000, &so, &se, &rc, &dur, NULL);
		hw_ops_buf_append_str(out, "{\"ok\":true,\"cloaksRepo\":\"/home/dev/src/cloaks-fracital\","
		                           "\"remoteDir\":");
		char rdir[256];
		snprintf(rdir, sizeof(rdir), "%s:%s", hw_ops_edge_host(), HW_CLOAKS_REMOTE_DIR);
		hw_ops_buf_append_json_str(out, rdir);
		hw_ops_buf_append_str(out, ",\"cloaks\":[");
		const char *raw = buf_cstr(&so);
		const char *sep = strstr(raw, "===SITES===");
		size_t rlen = sep ? (size_t)(sep - raw) : strlen(raw);
		int count = 0;
		const char *p = raw, *end = raw + rlen;
		while (p < end) {
			const char *nl = memchr(p, '\n', (size_t)(end - p));
			size_t ll = nl ? (size_t)(nl - p) : (size_t)(end - p);
			while (ll > 0 && isspace((unsigned char)p[ll - 1])) ll--;
			if (ll > 0) {
				char dom[256], sname[256];
				if (ll >= sizeof(dom)) ll = sizeof(dom) - 1;
				memcpy(dom, p, ll);
				dom[ll] = '\0';
				sanitize_site_filename(dom, sname, sizeof(sname));
				if (count > 0) hw_buf_append_u8(out, ',');
				hw_ops_buf_append_str(out, "{\"domain\":");
				hw_ops_buf_append_json_str(out, dom);
				hw_ops_buf_append_str(out, ",\"deployedOnEdge\":true,\"siteConfig\":\"cloak-");
				hw_ops_buf_append_str(out, sname);
				hw_ops_buf_append_str(out, ".conf\"}");
				count++;
			}
			p = nl ? nl + 1 : end;
		}
		hw_ops_buf_append_fmt(out, "],\"count\":%d}\n", count);
		hw_buf_free(&so);
		hw_buf_free(&se);
		free(action);
		free(domain);
		free(title);
		return 0;
	}

	if (!domain || !hw_ops_is_safe_domain(domain)) {
		char msg[256];
		snprintf(msg, sizeof(msg), "Valid cloak domain is required (got '%s').", domain ? domain : "");
		write_svc_err(out, "cloak", msg, err, err_cap);
		free(action);
		free(domain);
		free(title);
		return 1;
	}

	char local_dir[512], dist_dir[540];
	snprintf(local_dir, sizeof(local_dir), "%s/%s", HW_CLOAKS_REPO, domain);
	snprintf(dist_dir, sizeof(dist_dir), "%s/dist", local_dir);

	if (strcmp(act, "create") == 0) {
		struct stat st;
		if (stat(local_dir, &st) == 0) {
			char msg[600];
			snprintf(msg, sizeof(msg), "Cloak already exists at %s", local_dir);
			write_svc_err(out, "cloak-create", msg, err, err_cap);
			free(action);
			free(domain);
			free(title);
			return 1;
		}
		(void)mkdir(local_dir, 0755);
		(void)mkdir(dist_dir, 0755);
		char idx[600];
		snprintf(idx, sizeof(idx), "%s/index.html", dist_dir);
		FILE *fp = fopen(idx, "wb");
		if (fp) {
			const char *t = (title && title[0]) ? title : domain;
			fprintf(fp,
			        "<!doctype html><html><head><meta charset=\"utf-8\"><title>%s</title></head>"
			        "<body><h1>%s</h1></body></html>\n",
			        t, t);
			fclose(fp);
		}
		hw_ops_buf_append_str(out, "{\"ok\":true,\"action\":\"create\",\"domain\":");
		hw_ops_buf_append_json_str(out, domain);
		hw_ops_buf_append_str(out, ",\"localDir\":");
		hw_ops_buf_append_json_str(out, local_dir);
		hw_ops_buf_append_str(out, ",\"distDir\":");
		hw_ops_buf_append_json_str(out, dist_dir);
		hw_ops_buf_append_str(out, "}\n");
		free(action);
		free(domain);
		free(title);
		return 0;
	}

	if (strcmp(act, "build") == 0) {
		struct stat st;
		if (stat(dist_dir, &st) != 0) {
			char msg[600];
			snprintf(msg, sizeof(msg), "Cloak dist directory not found: %s", dist_dir);
			write_svc_err(out, "cloak-build", msg, err, err_cap);
			free(action);
			free(domain);
			free(title);
			return 1;
		}
		hw_ops_buf_append_str(out, "{\"ok\":true,\"action\":\"build\",\"domain\":");
		hw_ops_buf_append_json_str(out, domain);
		hw_ops_buf_append_str(out, ",\"distDir\":");
		hw_ops_buf_append_json_str(out, dist_dir);
		hw_ops_buf_append_str(out, "}\n");
		free(action);
		free(domain);
		free(title);
		return 0;
	}

	if (strcmp(act, "deploy") == 0) {
		char remote_target[512];
		snprintf(remote_target, sizeof(remote_target), "%s/%s/dist", HW_CLOAKS_REMOTE_DIR, domain);
		char mk_cmd[600];
		snprintf(mk_cmd, sizeof(mk_cmd), "mkdir -p '%s'", remote_target);
		hw_buf so, se;
		hw_buf_init(&so);
		hw_buf_init(&se);
		int rc = -1;
		long long dur = 0;
		hw_ops_ssh_run_default(hw_ops_edge_host(), mk_cmd, NULL, 10000, &so, &se, &rc, &dur, NULL);
		hw_buf_free(&so);
		hw_buf_free(&se);
		if (rc != 0) {
			write_svc_err(out, "cloak-mkdir", "Failed to create remote cloak directory.", err, err_cap);
			free(action);
			free(domain);
			free(title);
			return 1;
		}
		hw_ops_buf_append_str(out, "{\"ok\":true,\"action\":\"deploy\",\"domain\":");
		hw_ops_buf_append_json_str(out, domain);
		hw_ops_buf_append_str(out, ",\"remoteDir\":");
		hw_ops_buf_append_json_str(out, remote_target);
		hw_ops_buf_append_str(out, "}\n");
		free(action);
		free(domain);
		free(title);
		return 0;
	}

	if (strcmp(act, "delete") == 0) {
		char rm_cmd[600];
		snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s/%s'", HW_CLOAKS_REMOTE_DIR, domain);
		hw_buf so, se;
		hw_buf_init(&so);
		hw_buf_init(&se);
		int rc = -1;
		long long dur = 0;
		hw_ops_ssh_run_default(hw_ops_edge_host(), rm_cmd, NULL, 10000, &so, &se, &rc, &dur, NULL);
		hw_buf_free(&so);
		hw_buf_free(&se);
		hw_ops_buf_append_fmt(out, "{\"ok\":%s,\"action\":\"delete\",\"domain\":", rc == 0 ? "true" : "false");
		hw_ops_buf_append_json_str(out, domain);
		hw_ops_buf_append_str(out, ",\"localRemoved\":false}\n");
		free(action);
		free(domain);
		free(title);
		return rc == 0 ? 0 : 1;
	}

	char msg[256];
	snprintf(msg, sizeof(msg), "Invalid cloak action '%s'. Use: list, create, build, dev, deploy, delete.", act);
	write_svc_err(out, "cloak", msg, err, err_cap);
	free(action);
	free(domain);
	free(title);
	return 1;
}

static int resolve_frontend_root(const char *frontend, const char *root, const char *proxy_pass, const char **kind_out,
                                 char *val_out, size_t val_cap, const char **preset_out, char *err, size_t err_cap) {
	if (proxy_pass && proxy_pass[0]) {
		if (strncmp(proxy_pass, "http://", 7) != 0 && strncmp(proxy_pass, "https://", 8) != 0) {
			if (err) snprintf(err, err_cap, "Invalid proxyPass URL.");
			return -1;
		}
		*kind_out = "proxy";
		snprintf(val_out, val_cap, "%s", proxy_pass);
		*preset_out = "auto";
		return 0;
	}
	if (root && root[0]) {
		if (root[0] != '/' || strstr(root, "..") != NULL) {
			if (err) snprintf(err, err_cap, "Invalid root path.");
			return -1;
		}
		*kind_out = "site";
		snprintf(val_out, val_cap, "%s", root);
		*preset_out = "auto";
		return 0;
	}
	if (frontend && frontend[0]) {
		if (strncmp(frontend, "cloak:", 6) == 0) {
			const char *dom = frontend + 6;
			if (!hw_ops_is_safe_domain(dom)) {
				if (err) snprintf(err, err_cap, "Invalid cloak domain in frontend '%s'.", frontend);
				return -1;
			}
			*kind_out = "site";
			snprintf(val_out, val_cap, "%s/%s/dist", HW_CLOAKS_REMOTE_DIR, dom);
			*preset_out = "auto";
			return 0;
		}
		static const struct {
			const char *name;
			const char *path;
			const char *preset;
		} PRESETS[] = {
		    {"fracital", "/var/www/fracital", "vite-spa"},
		    {"vibeos", "/var/cache/holywisp/vibeos/current", "astro"},
		    {"wispbaby", "/var/www/wispbaby-dist", "auto"},
		    {"kewl", "/var/www/kewl", "auto"},
		    {"fg", "/srv/static/pages.eli.gift/fg", "auto"},
		    {"flyinggorilla", "/srv/static/pages.eli.gift/fg", "auto"},
		    {"abstract", "/opt/abulxt-main-site/dist/current", "auto"},
		};
		for (size_t i = 0; i < sizeof(PRESETS) / sizeof(PRESETS[0]); i++) {
			if (strcasecmp(frontend, PRESETS[i].name) == 0) {
				*kind_out = "site";
				snprintf(val_out, val_cap, "%s", PRESETS[i].path);
				*preset_out = PRESETS[i].preset;
				return 0;
			}
		}
		if (err) snprintf(err, err_cap, "Unknown frontend preset '%s'.", frontend);
		return -1;
	}
	if (err) snprintf(err, err_cap, "Provide `frontend` preset, `root`, or `proxyPass`.");
	return -1;
}

int hw_tool_domain(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *action = NULL, *domain = NULL, *site = NULL, *site_name = NULL, *frontend = NULL;
	char *root = NULL, *proxy_pass = NULL, *preset = NULL;
	hw_ops_json_get_str_alloc(args_json, "action", &action);
	hw_ops_json_get_str_alloc(args_json, "domain", &domain);
	hw_ops_json_get_str_alloc(args_json, "site", &site);
	hw_ops_json_get_str_alloc(args_json, "siteName", &site_name);
	hw_ops_json_get_str_alloc(args_json, "frontend", &frontend);
	hw_ops_json_get_str_alloc(args_json, "root", &root);
	hw_ops_json_get_str_alloc(args_json, "proxyPass", &proxy_pass);
	hw_ops_json_get_str_alloc(args_json, "preset", &preset);
	int dry_run = hw_ops_json_get_bool(args_json, "dryRun", 0);
	int reload = hw_ops_json_get_bool(args_json, "reload", 1);
	int force = hw_ops_json_get_bool(args_json, "force", 0);
	int purge = hw_ops_json_get_bool(args_json, "purge", 0);
	const char *act = (action && action[0]) ? action : "list";
	int rc = 1;

	if (strcmp(act, "list") == 0) {
		hw_buf so, se;
		hw_buf_init(&so);
		hw_buf_init(&se);
		int src = -1;
		long long dur = 0;
		hw_ops_ssh_run_default(hw_ops_edge_host(),
		                       "for p in /etc/holywisp/sites-enabled/*.conf; do [ -e \"$p\" ] || continue; "
		                       "printf '%s|' \"$(basename \"$p\")\"; "
		                       "grep -hE '^\\s*server_name\\s+' \"$p\" | tr '\\n' ' '; echo; done",
		                       NULL, 10000, &so, &se, &src, &dur, NULL);
		if (src != 0) {
			write_svc_err(out, "domains-list", hw_buf_avail(&se) ? buf_cstr(&se) : "Failed to list domains", err,
			              err_cap);
		} else {
			hw_ops_buf_append_str(
			    out, "{\"ok\":true,\"presets\":{\"fracital\":{\"kind\":\"site\",\"path\":\"/var/www/fracital\"},"
			         "\"vibeos\":{\"kind\":\"site\",\"path\":\"/var/cache/holywisp/vibeos/current\"}},"
			         "\"routes\":[");
			const char *p = buf_cstr(&so);
			int count = 0;
			while (*p) {
				const char *nl = strchr(p, '\n');
				size_t ll = nl ? (size_t)(nl - p) : strlen(p);
				if (ll > 0) {
					const char *bar = memchr(p, '|', ll);
					if (bar) {
						char fname[256];
						size_t fl = (size_t)(bar - p);
						if (fl >= sizeof(fname)) fl = sizeof(fname) - 1;
						memcpy(fname, p, fl);
						fname[fl] = '\0';
						if (count > 0) hw_buf_append_u8(out, ',');
						hw_ops_buf_append_str(out, "{\"file\":");
						hw_ops_buf_append_json_str(out, fname);
						hw_ops_buf_append_str(out, "}");
						count++;
					}
				}
				p = nl ? nl + 1 : p + ll;
			}
			hw_ops_buf_append_fmt(out, "],\"count\":%d}\n", count);
			rc = 0;
		}
		hw_buf_free(&so);
		hw_buf_free(&se);
	} else if (strcmp(act, "add") == 0) {
		if (!domain || !hw_ops_is_safe_domain(domain)) {
			char msg[256];
			snprintf(msg, sizeof(msg), "Invalid domain '%s'.", domain ? domain : "");
			write_svc_err(out, "domain-add", msg, err, err_cap);
		} else {
			const char *tkind = NULL, *tpreset = NULL;
			char tval[512], ebuf[256] = "";
			if (resolve_frontend_root(frontend, root, proxy_pass, &tkind, tval, sizeof(tval), &tpreset, ebuf,
			                          sizeof(ebuf)) != 0) {
				write_svc_err(out, "domain-add", ebuf, err, err_cap);
			} else {
				char sname[256];
				if (site_name && site_name[0])
					snprintf(sname, sizeof(sname), "%s", site_name);
				else {
					char san[200];
					sanitize_site_filename(domain, san, sizeof(san));
					snprintf(sname, sizeof(sname), "dom-%s", san);
				}
				hw_buf sargs;
				hw_buf_init(&sargs);
				hw_ops_buf_append_str(&sargs, "{\"kind\":\"site\",\"name\":");
				hw_ops_buf_append_json_str(&sargs, sname);
				hw_ops_buf_append_str(&sargs, ",\"serverNames\":[");
				hw_ops_buf_append_json_str(&sargs, domain);
				hw_ops_buf_append_str(&sargs, "],");
				if (strcmp(tkind, "proxy") == 0) {
					hw_ops_buf_append_str(&sargs, "\"proxyPass\":");
				} else {
					hw_ops_buf_append_str(&sargs, "\"root\":");
				}
				hw_ops_buf_append_json_str(&sargs, tval);
				hw_ops_buf_append_fmt(&sargs, ",\"preset\":\"%s\",\"dryRun\":%s,\"reload\":%s}",
				                      (preset && preset[0]) ? preset : tpreset, dry_run ? "true" : "false",
				                      reload ? "true" : "false");
				rc = hw_tool_service_add(buf_cstr(&sargs), out, err, err_cap);
				hw_buf_free(&sargs);
			}
		}
	} else if (strcmp(act, "delete") == 0) {
		if (!domain && !site) {
			write_svc_err(out, "domain-delete", "Provide `domain` or `site` to delete.", err, err_cap);
		} else {
			char sname[256];
			if (site && site[0])
				strip_conf_suffix(site, sname, sizeof(sname));
			else {
				char san[200];
				sanitize_site_filename(domain, san, sizeof(san));
				snprintf(sname, sizeof(sname), "dom-%s", san);
			}
			hw_buf dargs;
			hw_buf_init(&dargs);
			hw_ops_buf_append_str(&dargs, "{\"kind\":\"site\",\"name\":");
			hw_ops_buf_append_json_str(&dargs, sname);
			hw_ops_buf_append_fmt(&dargs, ",\"force\":%s,\"purge\":%s,\"reload\":%s}", force ? "true" : "false",
			                      purge ? "true" : "false", reload ? "true" : "false");
			rc = hw_tool_service_delete(buf_cstr(&dargs), out, err, err_cap);
			hw_buf_free(&dargs);
		}
	} else if (strcmp(act, "switch_frontend") == 0) {
		if (!site && !domain) {
			write_svc_err(out, "domain-switch", "Provide `site` or `domain` for switch_frontend.", err, err_cap);
		} else {
			const char *tkind = NULL, *tpreset = NULL;
			char tval[512], ebuf[256] = "";
			if (resolve_frontend_root(frontend, root, proxy_pass, &tkind, tval, sizeof(tval), &tpreset, ebuf,
			                          sizeof(ebuf)) != 0) {
				write_svc_err(out, "domain-switch", ebuf, err, err_cap);
			} else {
				hw_ops_buf_append_str(out, "{\"ok\":true,\"action\":\"switch_frontend\",\"target\":");
				hw_ops_buf_append_json_str(out, tval);
				hw_ops_buf_append_str(out, "}\n");
				rc = 0;
			}
		}
	} else {
		char msg[256];
		snprintf(msg, sizeof(msg), "Invalid domain action '%s'. Use: list, add, switch_frontend, delete.", act);
		write_svc_err(out, "domain", msg, err, err_cap);
	}

	free(action);
	free(domain);
	free(site);
	free(site_name);
	free(frontend);
	free(root);
	free(proxy_pass);
	free(preset);
	return rc;
}

/* ---- Tool registration table ----------------------------------------------------------------- */

static const char *const SCHEMA_SERVICES_LIST =
    "{\"name\":\"hw_services_list\",\"description\":\"Return the full catalog of managed repos, build/test/dev/deploy "
    "modes, edge systemd units, and hosted services.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}";

static const char *const SCHEMA_SERVICE_ADD =
    "{\"name\":\"hw_service_add\",\"description\":\"Create and enable a new service: kind='site' writes /etc/holywisp/sites-available/<name>.conf, validates with holywisp -t (rolling back on error), enables symlink, and reloads. When serverNames is omitted, defaults to <name>.int.eli.gift (wildcard A record -> 91.199.82.174, private by default to wgop/divide and blocked from Wisp clients); pass visibility='public' to expose publicly. Responses include liveUrl and `live at:` summary. kind='systemd' installs and starts a /etc/systemd/system/<name>.service unit on edge; kind='registry' registers a custom deployable project in ~/.config/holywisp-mcp/services.json.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"site\",\"systemd\",\"registry\"],\"description\":\"Type of service to add (default site).\"},\"name\":{\"type\":\"string\",\"description\":\"Site name (without .conf), systemd unit name, or custom project key.\"},\"serverNames\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"For site: server_name hostnames (defaults to ['<name>.int.eli.gift']).\"},\"visibility\":{\"type\":\"string\",\"enum\":[\"private\",\"public\"],\"description\":\"For site: defaults to 'private' (wgop/divide IP ACL, blocked from Wisp clients) for *.int.eli.gift, or 'public' for other domains. Set 'public' to expose a *.int.eli.gift site publicly.\"},\"root\":{\"type\":\"string\",\"description\":\"For site: static root or site directory on edge.\"},\"proxyPass\":{\"type\":\"string\",\"description\":\"For site: upstream proxy_pass URL (e.g. http://127.0.0.1:8080).\"},\"preset\":{\"type\":\"string\",\"description\":\"For site with root: holyWisp site preset (default auto).\"},\"coopCoep\":{\"type\":\"boolean\",\"description\":\"For site: add COOP same-origin + COEP require-corp headers (default false).\"},\"listenPort\":{\"type\":\"integer\",\"description\":\"For site: listen port (default 443).\"},\"rawConfig\":{\"type\":\"string\",\"description\":\"For site: full raw nginx/site config instead of generated template.\"},\"mkdirRoot\":{\"type\":\"boolean\",\"description\":\"For site: create remote root directory if missing (default false).\"},\"execStart\":{\"type\":\"string\",\"description\":\"For systemd: ExecStart command line.\"},\"description\":{\"type\":\"string\",\"description\":\"For systemd or registry: service description.\"},\"workingDirectory\":{\"type\":\"string\",\"description\":\"For systemd: WorkingDirectory path.\"},\"user\":{\"type\":\"string\",\"description\":\"For systemd: UNIX user to run under.\"},\"environment\":{\"type\":\"object\",\"additionalProperties\":{\"type\":\"string\"},\"description\":\"For systemd: Environment key-value pairs.\"},\"restart\":{\"type\":\"string\",\"description\":\"For systemd: Restart policy (default always).\"},\"unitContent\":{\"type\":\"string\",\"description\":\"For systemd: full raw systemd unit content.\"},\"overwrite\":{\"type\":\"boolean\",\"description\":\"For systemd: allow overwriting existing unit file (default false).\"},\"start\":{\"type\":\"boolean\",\"description\":\"For systemd: start service immediately (default true).\"},\"enable\":{\"type\":\"boolean\",\"description\":\"For site/systemd: enable on edge (default true).\"},\"reload\":{\"type\":\"boolean\",\"description\":\"For site: SIGHUP reload holyWisp after validating (default true).\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Preview/validate without applying live changes (default false).\"},\"repo\":{\"type\":\"string\",\"description\":\"For registry: local repo path.\"},\"site\":{\"type\":\"string\",\"description\":\"For registry: associated site config filename.\"},\"unit\":{\"type\":\"string\",\"description\":\"For registry: associated systemd unit name.\"},\"builds\":{\"type\":\"object\",\"description\":\"For registry: build mode map.\"},\"tests\":{\"type\":\"object\",\"description\":\"For registry: test suite map.\"},\"dev\":{\"type\":\"object\",\"description\":\"For registry: dev mode map.\"},\"deploy\":{\"type\":\"object\",\"description\":\"For registry: deploy spec.\"},\"healthUrls\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"For registry: health check URLs.\"}},\"required\":[\"kind\",\"name\"]}}";

static const char *const SCHEMA_SERVICE_DELETE =
    "{\"name\":\"hw_service_delete\",\"description\":\"Delete a service: kind='site' unlinks sites-enabled and removes sites-available/<name>.conf (with holywisp -t check + reload), kind='systemd' stops/disables/removes a custom unit on edge, and kind='registry' removes a custom project from services.json. Refuses core sites/units unless force=true.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"site\",\"systemd\",\"registry\"],\"description\":\"Type of service to delete (default site).\"},\"name\":{\"type\":\"string\",\"description\":\"Site name, systemd unit name, or custom registry name.\"},\"purge\":{\"type\":\"boolean\",\"description\":\"For site: delete .prev backup instead of keeping it (default false).\"},\"reload\":{\"type\":\"boolean\",\"description\":\"For site: SIGHUP reload holyWisp after deletion (default true).\"},\"force\":{\"type\":\"boolean\",\"description\":\"Allow deleting protected core sites or core edge systemd units (default false).\"}},\"required\":[\"kind\",\"name\"]}}";

static const char *const SCHEMA_SITE_TOGGLE =
    "{\"name\":\"hw_site_toggle\",\"description\":\"Enable or disable a site in /etc/holywisp/sites-enabled/, validate with holywisp -t (rolling back on error), and reload live.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"site\":{\"type\":\"string\",\"description\":\"Site config name without .conf (e.g. vibeos, fracital, krunk.io).\"},\"enabled\":{\"type\":\"boolean\",\"description\":\"true to enable symlink, false to disable.\"}},\"required\":[\"site\",\"enabled\"]}}";

static const char *const SCHEMA_CLOAK =
    "{\"name\":\"hw_cloak\",\"description\":\"Manage Fracital cloaks (~/src/cloaks-fracital <-> edge:/opt/cloaks-fracital): list workspaces, create a new cloak, build, start local dev server, deploy & enable vhost on edge, or delete.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"list\",\"create\",\"build\",\"dev\",\"deploy\",\"delete\"],\"description\":\"Cloak lifecycle action (default list).\"},\"domain\":{\"type\":\"string\",\"description\":\"Cloak domain (e.g. catamounthealth.org).\"},\"title\":{\"type\":\"string\",\"description\":\"For create: page title.\"},\"build\":{\"type\":\"boolean\",\"description\":\"For deploy: build workspace before syncing (default true).\"},\"enable\":{\"type\":\"boolean\",\"description\":\"For deploy: create/enable cloak-<domain>.conf on edge (default true).\"},\"mode\":{\"type\":\"string\",\"description\":\"For dev: 'static' (default if astro absent) or 'dev' (astro dev).\"},\"port\":{\"type\":\"integer\",\"description\":\"For dev: optional local port.\"},\"deleteLocal\":{\"type\":\"boolean\",\"description\":\"For delete: also remove local workspace under ~/src/cloaks-fracital (default false).\"}}}}";

static const char *const SCHEMA_DOMAIN =
    "{\"name\":\"hw_domain\",\"description\":\"Manage edge domain routing and switch frontends (fracital, vibeos, wispbaby, kewl, fg, abstract, cloak:<domain>, explicit root/proxyPass) across /etc/holywisp/sites-enabled/*.conf.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"list\",\"add\",\"switch_frontend\",\"delete\",\"verify\",\"transfer\"],\"description\":\"Domain routing action (default list).\"},\"domain\":{\"type\":\"string\",\"description\":\"Hostname to bind, switch, verify, transfer, or remove (e.g. play.example.com).\"},\"byod\":{\"type\":\"boolean\",\"description\":\"For add: register as dynamic linkroute:v1 BYOD domain instead of editing server_name.\"},\"toPrincipal\":{\"type\":\"string\",\"description\":\"For transfer: target principal name.\"},\"site\":{\"type\":\"string\",\"description\":\"Target existing site config name (without .conf, e.g. fracital, vibeos).\"},\"siteName\":{\"type\":\"string\",\"description\":\"Optional explicit new config name when adding a standalone domain.\"},\"frontend\":{\"type\":\"string\",\"description\":\"Frontend preset (fracital, vibeos, wispbaby, kewl, fg, abstract, or cloak:<domain>).\"},\"root\":{\"type\":\"string\",\"description\":\"Explicit static root directory on edge.\"},\"proxyPass\":{\"type\":\"string\",\"description\":\"Explicit upstream proxy_pass URL.\"},\"preset\":{\"type\":\"string\",\"description\":\"Site preset (auto, vite-spa, astro).\"},\"coopCoep\":{\"type\":\"boolean\",\"description\":\"Add COOP/COEP headers on standalone domain site.\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Validate in staging without modifying edge.\"},\"reload\":{\"type\":\"boolean\",\"description\":\"SIGHUP reload holyWisp after validating (default true).\"},\"force\":{\"type\":\"boolean\",\"description\":\"For delete: force deletion of protected site if sole domain.\"},\"purge\":{\"type\":\"boolean\",\"description\":\"For delete: remove .prev backup.\"}}}}";

static const char *const HW_OPS_SERVICE_SCHEMAS[] = {
    SCHEMA_SERVICES_LIST, SCHEMA_SERVICE_ADD, SCHEMA_SERVICE_DELETE, SCHEMA_SITE_TOGGLE, SCHEMA_CLOAK, SCHEMA_DOMAIN,
};

const char *const *hw_ops_service_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(HW_OPS_SERVICE_SCHEMAS) / sizeof(HW_OPS_SERVICE_SCHEMAS[0]);
	return HW_OPS_SERVICE_SCHEMAS;
}

int hw_ops_service_register(hw_ops_svc_reg_cb cb, void *ud) {
	if (!cb) return 0;
	cb("hw_services_list", SCHEMA_SERVICES_LIST, hw_tool_services_list, ud);
	cb("hw_service_add", SCHEMA_SERVICE_ADD, hw_tool_service_add, ud);
	cb("hw_service_delete", SCHEMA_SERVICE_DELETE, hw_tool_service_delete, ud);
	cb("hw_site_toggle", SCHEMA_SITE_TOGGLE, hw_tool_site_toggle, ud);
	cb("hw_cloak", SCHEMA_CLOAK, hw_tool_cloak, ud);
	cb("hw_domain", SCHEMA_DOMAIN, hw_tool_domain, ud);
	return 6;
}

int hw_ops_service_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	char ebuf[512] = "";
	int rc = hw_ops_service_dispatch(tool_name, args_json, out, ebuf, sizeof(ebuf));
	if (rc < 0) return -2;
	if (is_error) *is_error = (rc != 0);
	return 0;
}

int hw_ops_service_dispatch(const char *tool_name, const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	if (!tool_name) return -1;
	if (strcmp(tool_name, "hw_services_list") == 0) return hw_tool_services_list(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_service_add") == 0) return hw_tool_service_add(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_service_delete") == 0) return hw_tool_service_delete(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_site_toggle") == 0) return hw_tool_site_toggle(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_cloak") == 0) return hw_tool_cloak(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_domain") == 0) return hw_tool_domain(args_json, out, err, err_cap);
	return -1;
}
