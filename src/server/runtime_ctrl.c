/*
 * server/runtime_ctrl.h implementation: atomic runtime.json manifest, Bearer-authenticated
 * /_hw/ control API (info, hosts, listeners), and installed stomp CLI detection.
 */
#include "runtime_ctrl.h"

#include "holywisp/buf.h"
#include "holywisp/ext_runtime.h"
#include "holywisp/hw.h"
#include "holywisp/log.h"
#include "holywisp/sys.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <sys/stat.h>

#define HW_RC_MAX_LISTENERS 256

typedef struct rc_listener {
	char bind[64];
	uint16_t port;
	char proto[8];  // "tcp" or "udp"
	char owner[32]; // "vibeos", "host", "stomp"
	char hostname[256];
} rc_listener;

struct hw_runtime_ctrl {
	hw_runtime_ctrl_cfg cfg;
	char auth_token[65];
	char manifest_path[512];
	int manifest_written;
	char stomp_bin[512];
	hw_hosts *hosts;
	pthread_mutex_t mu;
	rc_listener listeners[HW_RC_MAX_LISTENERS];
	size_t listener_count;
};

static int ct_eq_str(const char *a, const char *b) {
	if (!a || !b) return 0;
	size_t la = strlen(a), lb = strlen(b);
	if (la != lb) return 0;
	unsigned char diff = 0;
	for (size_t i = 0; i < la; i++) diff |= (unsigned char)(a[i] ^ b[i]);
	return diff == 0;
}

static void json_escape(const char *in, char *out, size_t cap) {
	size_t o = 0;
	for (const char *p = in ? in : ""; *p && o + 2 < cap; p++) {
		if (*p == '"' || *p == '\\') {
			out[o++] = '\\';
			out[o++] = *p;
		} else if ((unsigned char)*p >= 0x20) {
			out[o++] = *p;
		}
	}
	out[o] = '\0';
}

static const char *find_bytes(const char *hay, size_t hay_len, const char *needle, size_t needle_len) {
	if (needle_len == 0) return hay;
	if (hay_len < needle_len) return NULL;
	for (size_t i = 0; i + needle_len <= hay_len; i++) {
		if (hay[i] == needle[0] && memcmp(hay + i, needle, needle_len) == 0) return hay + i;
	}
	return NULL;
}

static void append_json_escaped(hw_buf *b, const char *in) {
	(void)hw_buf_append(b, "\"", 1);
	for (const char *p = in ? in : ""; *p; p++) {
		unsigned char ch = (unsigned char)*p;
		if (ch == '"' || ch == '\\') {
			char esc[2] = {'\\', (char)ch};
			(void)hw_buf_append(b, esc, 2);
		} else if (ch == '\n') {
			(void)hw_buf_append(b, "\\n", 2);
		} else if (ch == '\r') {
			(void)hw_buf_append(b, "\\r", 2);
		} else if (ch == '\t') {
			(void)hw_buf_append(b, "\\t", 2);
		} else if (ch >= 0x20) {
			(void)hw_buf_append(b, p, 1);
		}
	}
	(void)hw_buf_append(b, "\"", 1);
}

static int buf_finish_json(hw_buf *b, int status, int *status_out, char **resp_body_out, size_t *resp_len_out) {
	size_t n = hw_buf_avail(b);
	char *out = malloc(n + 1);
	if (out) {
		if (n > 0) memcpy(out, hw_buf_head(b), n);
		out[n] = '\0';
	}
	hw_buf_free(b);
	*status_out = out ? status : 500;
	*resp_body_out = out;
	if (resp_len_out) *resp_len_out = out ? n : 0;
	return 1;
}

// Extract a simple JSON string value for `"key":"value"` from a flat JSON object.
static int json_get_str(const char *json, size_t len, const char *key, char *out, size_t cap) {
	if (!json || !key || !out || cap == 0) return -1;
	char pat[128];
	int pn = snprintf(pat, sizeof(pat), "\"%s\"", key);
	if (pn <= 0 || (size_t)pn >= sizeof(pat)) return -1;
	const char *end = json + len;
	const char *p = json;
	while (p < end) {
		const char *hit = find_bytes(p, (size_t)(end - p), pat, (size_t)pn);
		if (!hit || hit >= end) return -1;
		const char *c = hit + pn;
		while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) c++;
		if (c >= end || *c != ':') {
			p = hit + 1;
			continue;
		}
		c++;
		while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) c++;
		if (c >= end || *c != '"') return -1;
		c++;
		size_t o = 0;
		while (c < end && *c != '"') {
			char ch = *c;
			if (ch == '\\' && c + 1 < end) {
				c++;
				switch (*c) {
				case 'n': ch = '\n'; break;
				case 'r': ch = '\r'; break;
				case 't': ch = '\t'; break;
				default:  ch = *c;   break;
				}
			}
			if (o + 1 < cap) out[o++] = ch;
			c++;
		}
		if (c >= end || *c != '"') return -1;
		out[o] = '\0';
		return 0;
	}
	return -1;
}

static int json_get_u16(const char *json, size_t len, const char *key, uint16_t *out) {
	if (!json || !key || !out) return -1;
	char pat[128];
	int pn = snprintf(pat, sizeof(pat), "\"%s\"", key);
	if (pn <= 0 || (size_t)pn >= sizeof(pat)) return -1;
	const char *end = json + len;
	const char *hit = find_bytes(json, len, pat, (size_t)pn);
	if (!hit || hit >= end) return -1;
	const char *c = hit + pn;
	while (c < end && (*c == ' ' || *c == '\t' || *c == ':')) c++;
	if (c >= end || !isdigit((unsigned char)*c)) return -1;
	char num[16];
	size_t n = 0;
	while (c < end && isdigit((unsigned char)*c) && n + 1 < sizeof(num)) num[n++] = *c++;
	num[n] = '\0';
	unsigned long v = strtoul(num, NULL, 10);
	if (v == 0 || v > 65535) return -1;
	*out = (uint16_t)v;
	return 0;
}

static int file_is_exec(const char *path) {
	struct stat st;
	if (!path || !path[0]) return 0;
	if (stat(path, &st) != 0) return 0;
	return S_ISREG(st.st_mode) ? 1 : 0;
}

static void detect_stomp_cli(char out[512]) {
	out[0] = '\0';
	const char *env_bin = getenv("STOMP_BIN");
	if (env_bin && file_is_exec(env_bin)) {
		snprintf(out, 512, "%s", env_bin);
		return;
	}
	const char *path_env = getenv("PATH");
	if (path_env && path_env[0]) {
		char buf[4096];
		snprintf(buf, sizeof(buf), "%s", path_env);
		char *p = buf;
		while (p && *p) {
			char *sep = strchr(p, ':');
			if (sep) *sep = '\0';
			if (*p) {
				char cand[512];
				int n = snprintf(cand, sizeof(cand), "%s/stomp", p);
				if (n > 0 && (size_t)n < sizeof(cand) && file_is_exec(cand)) {
					snprintf(out, 512, "%s", cand);
					return;
				}
			}
			p = sep ? sep + 1 : NULL;
		}
	}
	const char *home = getenv("HOME");
	if (home && home[0]) {
		char cand[512];
		int n = snprintf(cand, sizeof(cand), "%s/.local/bin/stomp", home);
		if (n > 0 && (size_t)n < sizeof(cand) && file_is_exec(cand)) {
			snprintf(out, 512, "%s", cand);
			return;
		}
	}
	static const char *const fallbacks[] = {"/usr/local/bin/stomp", "/opt/homebrew/bin/stomp"};
	for (size_t i = 0; i < HW_ARRAY_LEN(fallbacks); i++) {
		if (file_is_exec(fallbacks[i])) {
			snprintf(out, 512, "%s", fallbacks[i]);
			return;
		}
	}
}

static void mkdir_parents(const char *file_path) {
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s", file_path);
	char *slash = strrchr(tmp, '/');
	if (!slash || slash == tmp) return;
	*slash = '\0';
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0700);
			*p = '/';
		}
	}
	(void)mkdir(tmp, 0700);
}

static int write_manifest(hw_runtime_ctrl *rc) {
	const char *override = rc->cfg.manifest_override;
	if (!override || !override[0]) override = getenv("HOLYWISP_RUNTIME_FILE");
	if (override && override[0]) {
		snprintf(rc->manifest_path, sizeof(rc->manifest_path), "%s", override);
	} else {
		char dir[480];
		if (hw_sys_runtime_dir(dir, sizeof(dir)) != 0) return -1;
		int n = snprintf(rc->manifest_path, sizeof(rc->manifest_path), "%s/runtime.json", dir);
		if (n <= 0 || (size_t)n >= sizeof(rc->manifest_path)) return -1;
	}
	mkdir_parents(rc->manifest_path);

	char wt_json[128];
	if (rc->cfg.wt_port > 0) {
		snprintf(wt_json, sizeof(wt_json), "\"https://127.0.0.1:%u/\"", rc->cfg.wt_port);
	} else {
		snprintf(wt_json, sizeof(wt_json), "null");
	}
	char body[1024];
	int blen = snprintf(body, sizeof(body),
	                    "{\"v\":1,\"pid\":%lld,\"version\":\"%s\","
	                    "\"ws_url\":\"ws://127.0.0.1:%u/\","
	                    "\"wt_url\":%s,"
	                    "\"http_url\":\"http://127.0.0.1:%u\","
	                    "\"control_url\":\"http://127.0.0.1:%u/_hw/\","
	                    "\"auth_token\":\"%s\","
	                    "\"capabilities\":[\"wisp-v2\"%s%s,\"loopback-bind\",\"hosts-v1\"]}\n",
	                    (long long)getpid(), HW_VERSION, rc->cfg.http_port, wt_json, rc->cfg.http_port,
	                    rc->cfg.http_port, rc->auth_token, rc->cfg.has_vlan ? ",\"vlan-0xE6\"" : "",
	                    rc->cfg.has_thttp ? ",\"thttp-0xE5\"" : "");
	if (blen <= 0 || (size_t)blen >= sizeof(body)) return -1;

	char tmp_path[544];
	int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%lld", rc->manifest_path, (long long)getpid());
	if (tn <= 0 || (size_t)tn >= sizeof(tmp_path)) return -1;
	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) return -1;
	ssize_t nw = write(fd, body, (size_t)blen);
	close(fd);
	if (nw != blen) {
		unlink(tmp_path);
		return -1;
	}
	if (rename(tmp_path, rc->manifest_path) != 0) {
		unlink(tmp_path);
		return -1;
	}
	rc->manifest_written = 1;
	HW_INFO("runtime", "wrote local runtime manifest %s (control_url=http://127.0.0.1:%u/_hw/)", rc->manifest_path,
	        rc->cfg.http_port);
	return 0;
}

hw_runtime_ctrl *hw_runtime_ctrl_new(const hw_runtime_ctrl_cfg *cfg) {
	if (!cfg || cfg->http_port == 0) return NULL;
	hw_runtime_ctrl *rc = calloc(1, sizeof(*rc));
	if (!rc) return NULL;
	rc->cfg = *cfg;
	pthread_mutex_init(&rc->mu, NULL);
	rc->hosts = hw_hosts_new();
	if (!rc->hosts) {
		pthread_mutex_destroy(&rc->mu);
		free(rc);
		return NULL;
	}
	(void)hw_hosts_load_file(rc->hosts, NULL);

	uint8_t rnd[32];
	(void)hw_sys_random(rnd, sizeof(rnd));
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < sizeof(rnd); i++) {
		rc->auth_token[i * 2] = hex[rnd[i] >> 4];
		rc->auth_token[i * 2 + 1] = hex[rnd[i] & 0x0f];
	}
	rc->auth_token[64] = '\0';
	hw_memzero(rnd, sizeof(rnd));

	detect_stomp_cli(rc->stomp_bin);
	(void)write_manifest(rc);
	return rc;
}

void hw_runtime_ctrl_free(hw_runtime_ctrl *rc) {
	if (!rc) return;
	if (rc->manifest_written && rc->manifest_path[0]) {
		(void)unlink(rc->manifest_path);
	}
	hw_hosts_free(rc->hosts);
	pthread_mutex_destroy(&rc->mu);
	hw_memzero(rc->auth_token, sizeof(rc->auth_token));
	free(rc);
}

hw_hosts *hw_runtime_ctrl_hosts(hw_runtime_ctrl *rc) {
	return rc ? rc->hosts : NULL;
}

const char *hw_runtime_ctrl_manifest_path(const hw_runtime_ctrl *rc) {
	return (rc && rc->manifest_written) ? rc->manifest_path : "";
}

const char *hw_runtime_ctrl_auth_token(const hw_runtime_ctrl *rc) {
	return rc ? rc->auth_token : "";
}

static char *dup_str(const char *s, size_t *len_out) {
	size_t n = strlen(s);
	char *cp = malloc(n + 1);
	if (!cp) return NULL;
	memcpy(cp, s, n + 1);
	if (len_out) *len_out = n;
	return cp;
}

static void append_match_obj(hw_buf *b, int matched, const hw_ext_match_result *res) {
	char tail[256];
	(void)hw_buf_append(b, matched ? "{\"matched\":true,\"extId\":" : "{\"matched\":false,\"extId\":",
	                    matched ? 24 : 25);
	append_json_escaped(b, res->ext_id);
	(void)hw_buf_append(b, ",\"extName\":", 11);
	append_json_escaped(b, res->ext_name);
	(void)hw_buf_append(b, ",\"action\":", 10);
	append_json_escaped(b, hw_ext_dnr_action_name(res->action));
	int tn = snprintf(tail, sizeof(tail),
	                  ",\"matchedRuleId\":%d,\"priority\":%d,\"isDynamic\":%s,\"isSession\":%s,\"redirectUrl\":",
	                  res->matched_rule_id, res->priority, res->is_dynamic ? "true" : "false",
	                  res->is_session ? "true" : "false");
	if (tn > 0 && (size_t)tn < sizeof(tail)) (void)hw_buf_append(b, tail, (size_t)tn);
	append_json_escaped(b, res->redirect_url);
	(void)hw_buf_append(b, "}", 1);
}

static int handle_ext_http(const char *path, const char *method, const uint8_t *body, size_t body_len,
                           int *status_out, char **resp_body_out, size_t *resp_len_out) {
	hw_ext_registry *reg = hw_ext_global_registry();
	if (!reg) {
		*status_out = 500;
		*resp_body_out = dup_str("{\"error\":\"extension registry unavailable\"}\n", resp_len_out);
		return 1;
	}

	if (strcmp(path, "/_hw/ext/list") == 0 && strcmp(method, "GET") == 0) {
		hw_ext_info *infos = calloc(HW_EXT_MAX_EXTENSIONS, sizeof(*infos));
		if (!infos) {
			*status_out = 500;
			*resp_body_out = dup_str("{\"error\":\"out of memory\"}\n", resp_len_out);
			return 1;
		}
		size_t n = hw_ext_list(reg, infos, HW_EXT_MAX_EXTENSIONS);
		size_t lim = n < HW_EXT_MAX_EXTENSIONS ? n : HW_EXT_MAX_EXTENSIONS;
		hw_buf b;
		hw_buf_init(&b);
		(void)hw_buf_append(&b, "{\"extensions\":[", 15);
		for (size_t i = 0; i < lim; i++) {
			const hw_ext_info *it = &infos[i];
			if (i > 0) (void)hw_buf_append(&b, ",", 1);
			(void)hw_buf_append(&b, "{\"id\":", 6);
			append_json_escaped(&b, it->id);
			(void)hw_buf_append(&b, ",\"name\":", 8);
			append_json_escaped(&b, it->name);
			(void)hw_buf_append(&b, ",\"version\":", 11);
			append_json_escaped(&b, it->version);
			(void)hw_buf_append(&b, ",\"rootDir\":", 11);
			append_json_escaped(&b, it->root_dir);
			char num[256];
			int nn = snprintf(num, sizeof(num),
			                  ",\"manifestVersion\":%d,\"hasServiceWorker\":%s,\"hasBgPage\":%s,"
			                  "\"bgScriptCount\":%zu,\"staticRules\":%zu,\"dynamicRules\":%zu,"
			                  "\"sessionRules\":%zu,\"virtualNowMs\":%llu}",
			                  it->manifest_version, it->has_service_worker ? "true" : "false",
			                  it->has_bg_page ? "true" : "false", it->bg_script_count,
			                  it->static_rule_count, it->dynamic_rule_count, it->session_rule_count,
			                  (unsigned long long)it->virtual_now_ms);
			if (nn > 0 && (size_t)nn < sizeof(num)) (void)hw_buf_append(&b, num, (size_t)nn);
		}
		free(infos);
		(void)hw_buf_append(&b, "]}\n", 3);
		return buf_finish_json(&b, 200, status_out, resp_body_out, resp_len_out);
	}

	if (strcmp(path, "/_hw/ext/install") == 0 && strcmp(method, "POST") == 0) {
		char dir[HW_EXT_MAX_PATH] = "";
		char id[HW_EXT_ID_LEN + 1] = "";
		if (!body || body_len == 0 ||
		    json_get_str((const char *)body, body_len, "dir", dir, sizeof(dir)) != 0 || dir[0] == '\0') {
			*status_out = 400;
			*resp_body_out = dup_str("{\"error\":\"dir required\"}\n", resp_len_out);
			return 1;
		}
		(void)json_get_str((const char *)body, body_len, "id", id, sizeof(id));
		char installed_id[HW_EXT_ID_LEN + 1] = {0};
		char err[256] = {0};
		if (hw_ext_install_dir(reg, dir, id[0] ? id : NULL, installed_id, err, sizeof(err)) != 0) {
			hw_buf b;
			hw_buf_init(&b);
			(void)hw_buf_append(&b, "{\"error\":", 9);
			append_json_escaped(&b, err[0] ? err : "install failed");
			(void)hw_buf_append(&b, "}\n", 2);
			return buf_finish_json(&b, 400, status_out, resp_body_out, resp_len_out);
		}
		hw_buf b;
		hw_buf_init(&b);
		(void)hw_buf_append(&b, "{\"ok\":true,\"id\":", 16);
		append_json_escaped(&b, installed_id);
		(void)hw_buf_append(&b, "}\n", 2);
		return buf_finish_json(&b, 200, status_out, resp_body_out, resp_len_out);
	}

	if (strcmp(path, "/_hw/ext/uninstall") == 0 && strcmp(method, "POST") == 0) {
		char id[HW_EXT_ID_LEN + 1] = "";
		if (!body || body_len == 0 ||
		    json_get_str((const char *)body, body_len, "id", id, sizeof(id)) != 0 || id[0] == '\0') {
			*status_out = 400;
			*resp_body_out = dup_str("{\"error\":\"id required\"}\n", resp_len_out);
			return 1;
		}
		if (hw_ext_uninstall(reg, id) != 0) {
			*status_out = 404;
			*resp_body_out = dup_str("{\"error\":\"not found\"}\n", resp_len_out);
			return 1;
		}
		*status_out = 200;
		*resp_body_out = dup_str("{\"ok\":true}\n", resp_len_out);
		return 1;
	}

	if (strcmp(path, "/_hw/ext/policy") == 0 && strcmp(method, "POST") == 0) {
		char id[HW_EXT_ID_LEN + 1] = "";
		char key[HW_EXT_MAX_STORAGE_KEY] = "";
		char val[4096] = "";
		if (!body || body_len == 0 ||
		    json_get_str((const char *)body, body_len, "id", id, sizeof(id)) != 0 || id[0] == '\0' ||
		    json_get_str((const char *)body, body_len, "key", key, sizeof(key)) != 0 || key[0] == '\0' ||
		    json_get_str((const char *)body, body_len, "value", val, sizeof(val)) != 0) {
			*status_out = 400;
			*resp_body_out = dup_str("{\"error\":\"id, key, and value required\"}\n", resp_len_out);
			return 1;
		}
		if (hw_ext_storage_seed_managed(reg, id, key, val) != 0) {
			hw_ext_info info;
			int missing = hw_ext_get_info(reg, id, &info) != 0;
			*status_out = missing ? 404 : 400;
			*resp_body_out = dup_str(missing ? "{\"error\":\"not found\"}\n"
			                                 : "{\"error\":\"invalid policy key or value\"}\n",
			                         resp_len_out);
			return 1;
		}
		*status_out = 200;
		*resp_body_out = dup_str("{\"ok\":true}\n", resp_len_out);
		return 1;
	}

	if (strcmp(path, "/_hw/ext/match") == 0 && strcmp(method, "POST") == 0) {
		char url[2048] = "";
		char ext_id[HW_EXT_ID_LEN + 1] = "";
		char rt_str[64] = "";
		char initiator[512] = "";
		char http_method[32] = "";
		if (!body || body_len == 0 ||
		    json_get_str((const char *)body, body_len, "url", url, sizeof(url)) != 0 || url[0] == '\0') {
			*status_out = 400;
			*resp_body_out = dup_str("{\"error\":\"url required\"}\n", resp_len_out);
			return 1;
		}
		(void)json_get_str((const char *)body, body_len, "extId", ext_id, sizeof(ext_id));
		(void)json_get_str((const char *)body, body_len, "resourceType", rt_str, sizeof(rt_str));
		(void)json_get_str((const char *)body, body_len, "initiator", initiator, sizeof(initiator));
		(void)json_get_str((const char *)body, body_len, "method", http_method, sizeof(http_method));

		uint32_t rtype = HW_EXT_RES_MAIN_FRAME;
		if (rt_str[0] != '\0') {
			rtype = hw_ext_resource_type_from_str(rt_str);
			if (rtype == 0) {
				*status_out = 400;
				*resp_body_out = dup_str("{\"error\":\"invalid resourceType\"}\n", resp_len_out);
				return 1;
			}
		}

		const char *init_arg = initiator[0] ? initiator : NULL;
		const char *meth_arg = http_method[0] ? http_method : NULL;
		if (ext_id[0] != '\0') {
			hw_ext_match_result res;
			int matched = hw_ext_match_url_ex(reg, ext_id, url, init_arg, meth_arg, rtype, &res);
			if (matched < 0) {
				*status_out = 404;
				*resp_body_out = dup_str("{\"error\":\"not found\"}\n", resp_len_out);
				return 1;
			}
			hw_buf b;
			hw_buf_init(&b);
			append_match_obj(&b, matched, &res);
			(void)hw_buf_append(&b, "\n", 1);
			return buf_finish_json(&b, 200, status_out, resp_body_out, resp_len_out);
		}

		hw_ext_info *infos = calloc(HW_EXT_MAX_EXTENSIONS, sizeof(*infos));
		if (!infos) {
			*status_out = 500;
			*resp_body_out = dup_str("{\"error\":\"out of memory\"}\n", resp_len_out);
			return 1;
		}
		size_t n = hw_ext_list(reg, infos, HW_EXT_MAX_EXTENSIONS);
		size_t lim = n < HW_EXT_MAX_EXTENSIONS ? n : HW_EXT_MAX_EXTENSIONS;
		hw_buf b;
		hw_buf_init(&b);
		(void)hw_buf_append(&b, "{\"results\":[", 12);
		size_t emitted = 0;
		for (size_t i = 0; i < lim; i++) {
			hw_ext_match_result res;
			int matched = hw_ext_match_url_ex(reg, infos[i].id, url, init_arg, meth_arg, rtype, &res);
			if (matched < 0) continue;
			if (emitted++ > 0) (void)hw_buf_append(&b, ",", 1);
			append_match_obj(&b, matched, &res);
		}
		free(infos);
		(void)hw_buf_append(&b, "]}\n", 3);
		return buf_finish_json(&b, 200, status_out, resp_body_out, resp_len_out);
	}

	*status_out = 404;
	*resp_body_out = dup_str("{\"error\":\"not found\"}\n", resp_len_out);
	return 1;
}

int hw_runtime_ctrl_handle_http(hw_runtime_ctrl *rc, const hw_http_request *req, const uint8_t *body, size_t body_len,
                                int *status_out, char **resp_body_out, size_t *resp_len_out) {
	if (!rc || !req || strncmp(req->path, "/_hw/", 5) != 0) return 0;

	// Require constant-time Bearer auth_token on every /_hw/ endpoint.
	const char *auth = hw_http_header_get(req, "Authorization");
	if (!auth || strncasecmp(auth, "Bearer ", 7) != 0 || !ct_eq_str(auth + 7, rc->auth_token)) {
		*status_out = 401;
		*resp_body_out = dup_str("{\"error\":\"unauthorized\"}\n", resp_len_out);
		return 1;
	}

	char path[512];
	const char *q = strchr(req->path, '?');
	size_t plen = q ? (size_t)(q - req->path) : strlen(req->path);
	if (plen >= sizeof(path)) plen = sizeof(path) - 1;
	memcpy(path, req->path, plen);
	path[plen] = '\0';

	if (strcmp(path, "/_hw/info") == 0 && strcmp(req->method, "GET") == 0) {
		char stomp_json[640];
		if (rc->stomp_bin[0]) {
			char esc[560];
			json_escape(rc->stomp_bin, esc, sizeof(esc));
			snprintf(stomp_json, sizeof(stomp_json), "{\"installed\":true,\"bin\":\"%s\"}", esc);
		} else {
			snprintf(stomp_json, sizeof(stomp_json), "null");
		}
		char wt_json[128];
		if (rc->cfg.wt_port > 0) {
			snprintf(wt_json, sizeof(wt_json), "\"https://127.0.0.1:%u/\"", rc->cfg.wt_port);
		} else {
			snprintf(wt_json, sizeof(wt_json), "null");
		}
		char buf[1536];
		int n = snprintf(buf, sizeof(buf),
		                 "{\"v\":1,\"pid\":%lld,\"version\":\"%s\","
		                 "\"ws_url\":\"ws://127.0.0.1:%u/\","
		                 "\"wt_url\":%s,"
		                 "\"http_url\":\"http://127.0.0.1:%u\","
		                 "\"control_url\":\"http://127.0.0.1:%u/_hw/\","
		                 "\"capabilities\":[\"wisp-v2\"%s%s,\"loopback-bind\",\"hosts-v1\"],"
		                 "\"hosts_version\":%llu,\"stomp\":%s}\n",
		                 (long long)getpid(), HW_VERSION, rc->cfg.http_port, wt_json, rc->cfg.http_port,
		                 rc->cfg.http_port, rc->cfg.has_vlan ? ",\"vlan-0xE6\"" : "",
		                 rc->cfg.has_thttp ? ",\"thttp-0xE5\"" : "", (unsigned long long)hw_hosts_version(rc->hosts),
		                 stomp_json);
		if (n < 0 || (size_t)n >= sizeof(buf)) {
			*status_out = 500;
			*resp_body_out = dup_str("{\"error\":\"format\"}\n", resp_len_out);
			return 1;
		}
		*status_out = 200;
		*resp_body_out = dup_str(buf, resp_len_out);
		return 1;
	}

	if (strcmp(path, "/_hw/hosts") == 0 && strcmp(req->method, "GET") == 0) {
		*resp_body_out = hw_hosts_to_json(rc->hosts, resp_len_out);
		*status_out = *resp_body_out ? 200 : 500;
		return 1;
	}

	if (strcmp(path, "/_hw/hosts") == 0 && strcmp(req->method, "POST") == 0) {
		char host[256] = "", ip[64] = "", src_str[32] = "holywisp";
		if (!body || body_len == 0 || json_get_str((const char *)body, body_len, "host", host, sizeof(host)) != 0 ||
		    json_get_str((const char *)body, body_len, "ip", ip, sizeof(ip)) != 0) {
			*status_out = 400;
			*resp_body_out = dup_str("{\"error\":\"host and ip required\"}\n", resp_len_out);
			return 1;
		}
		(void)json_get_str((const char *)body, body_len, "source", src_str, sizeof(src_str));
		hw_host_source src = HW_HOST_SRC_HOLYWISP;
		if (hw_hosts_parse_source(src_str, &src) != 0 || src == HW_HOST_SRC_OS) {
			src = HW_HOST_SRC_HOLYWISP;
		}
		if (hw_hosts_upsert(rc->hosts, host, ip, src) != 0) {
			*status_out = 400;
			*resp_body_out = dup_str("{\"error\":\"invalid host or ip\"}\n", resp_len_out);
			return 1;
		}
		char out[128];
		snprintf(out, sizeof(out), "{\"ok\":true,\"version\":%llu}\n", (unsigned long long)hw_hosts_version(rc->hosts));
		*status_out = 200;
		*resp_body_out = dup_str(out, resp_len_out);
		return 1;
	}

	if (strncmp(path, "/_hw/hosts/", 11) == 0 && strcmp(req->method, "DELETE") == 0) {
		const char *host = path + 11;
		int removed = hw_hosts_remove(rc->hosts, host);
		if (!removed) {
			*status_out = 404;
			*resp_body_out = dup_str("{\"error\":\"not found\"}\n", resp_len_out);
			return 1;
		}
		char out[128];
		snprintf(out, sizeof(out), "{\"ok\":true,\"version\":%llu}\n", (unsigned long long)hw_hosts_version(rc->hosts));
		*status_out = 200;
		*resp_body_out = dup_str(out, resp_len_out);
		return 1;
	}

	if (strcmp(path, "/_hw/listeners") == 0 && strcmp(req->method, "GET") == 0) {
		hw_buf b;
		hw_buf_init(&b);
		(void)hw_buf_append(&b, "{\"listeners\":[", 14);
		pthread_mutex_lock(&rc->mu);
		for (size_t i = 0; i < rc->listener_count; i++) {
			const rc_listener *l = &rc->listeners[i];
			char host_esc[300], bind_esc[80], own_esc[48];
			json_escape(l->hostname, host_esc, sizeof(host_esc));
			json_escape(l->bind, bind_esc, sizeof(bind_esc));
			json_escape(l->owner, own_esc, sizeof(own_esc));
			char item[512];
			int n = snprintf(item, sizeof(item),
			                 "%s{\"bind\":\"%s\",\"port\":%u,\"proto\":\"%s\",\"owner\":\"%s\",\"hostname\":\"%s\"}",
			                 i ? "," : "", bind_esc, l->port, l->proto, own_esc, host_esc);
			if (n > 0 && (size_t)n < sizeof(item)) (void)hw_buf_append(&b, item, (size_t)n);
		}
		pthread_mutex_unlock(&rc->mu);
		(void)hw_buf_append(&b, "]}\n", 3);
		size_t n = hw_buf_avail(&b);
		char *out = malloc(n + 1);
		if (out) {
			memcpy(out, hw_buf_head(&b), n);
			out[n] = '\0';
		}
		hw_buf_free(&b);
		*status_out = out ? 200 : 500;
		*resp_body_out = out;
		if (resp_len_out) *resp_len_out = out ? n : 0;
		return 1;
	}

	if (strcmp(path, "/_hw/listeners") == 0 && strcmp(req->method, "POST") == 0) {
		char bind_ip[64] = "127.0.0.1", proto[8] = "tcp", owner[32] = "vibeos", hostname[256] = "";
		uint16_t port = 0;
		if (!body || body_len == 0 || json_get_u16((const char *)body, body_len, "port", &port) != 0) {
			*status_out = 400;
			*resp_body_out = dup_str("{\"error\":\"valid port required\"}\n", resp_len_out);
			return 1;
		}
		(void)json_get_str((const char *)body, body_len, "bind", bind_ip, sizeof(bind_ip));
		(void)json_get_str((const char *)body, body_len, "proto", proto, sizeof(proto));
		(void)json_get_str((const char *)body, body_len, "owner", owner, sizeof(owner));
		(void)json_get_str((const char *)body, body_len, "hostname", hostname, sizeof(hostname));
		if (strcmp(proto, "tcp") != 0 && strcmp(proto, "udp") != 0) {
			*status_out = 400;
			*resp_body_out = dup_str("{\"error\":\"proto must be tcp or udp\"}\n", resp_len_out);
			return 1;
		}
		pthread_mutex_lock(&rc->mu);
		int updated = 0;
		for (size_t i = 0; i < rc->listener_count; i++) {
			if (rc->listeners[i].port == port && strcmp(rc->listeners[i].proto, proto) == 0 &&
			    strcmp(rc->listeners[i].bind, bind_ip) == 0) {
				snprintf(rc->listeners[i].owner, sizeof(rc->listeners[i].owner), "%s", owner);
				snprintf(rc->listeners[i].hostname, sizeof(rc->listeners[i].hostname), "%s", hostname);
				updated = 1;
				break;
			}
		}
		int ok = 1;
		if (!updated) {
			if (rc->listener_count >= HW_RC_MAX_LISTENERS) {
				ok = 0;
			} else {
				rc_listener *l = &rc->listeners[rc->listener_count++];
				snprintf(l->bind, sizeof(l->bind), "%s", bind_ip);
				l->port = port;
				snprintf(l->proto, sizeof(l->proto), "%s", proto);
				snprintf(l->owner, sizeof(l->owner), "%s", owner);
				snprintf(l->hostname, sizeof(l->hostname), "%s", hostname);
			}
		}
		pthread_mutex_unlock(&rc->mu);
		*status_out = ok ? 200 : 507;
		*resp_body_out = dup_str(ok ? "{\"ok\":true}\n" : "{\"error\":\"listener table full\"}\n", resp_len_out);
		return 1;
	}

	if (strncmp(path, "/_hw/listeners/", 15) == 0 && strcmp(req->method, "DELETE") == 0) {
		const char *spec = path + 15;
		const char *slash = strchr(spec, '/');
		if (!slash || slash == spec) {
			*status_out = 400;
			*resp_body_out = dup_str("{\"error\":\"expected /_hw/listeners/<proto>/<port>\"}\n", resp_len_out);
			return 1;
		}
		char proto[8];
		size_t pl = (size_t)(slash - spec);
		if (pl >= sizeof(proto)) pl = sizeof(proto) - 1;
		memcpy(proto, spec, pl);
		proto[pl] = '\0';
		unsigned long pval = strtoul(slash + 1, NULL, 10);
		if (pval == 0 || pval > 65535) {
			*status_out = 400;
			*resp_body_out = dup_str("{\"error\":\"invalid port\"}\n", resp_len_out);
			return 1;
		}
		int removed = 0;
		pthread_mutex_lock(&rc->mu);
		size_t w = 0;
		for (size_t i = 0; i < rc->listener_count; i++) {
			if (rc->listeners[i].port == (uint16_t)pval && strcmp(rc->listeners[i].proto, proto) == 0) {
				removed++;
				continue;
			}
			if (w != i) rc->listeners[w] = rc->listeners[i];
			w++;
		}
		rc->listener_count = w;
		pthread_mutex_unlock(&rc->mu);
		*status_out = removed ? 200 : 404;
		*resp_body_out = dup_str(removed ? "{\"ok\":true}\n" : "{\"error\":\"not found\"}\n", resp_len_out);
		return 1;
	}

	if (strncmp(path, "/_hw/ext/", 9) == 0) {
		return handle_ext_http(path, req->method, body, body_len, status_out, resp_body_out, resp_len_out);
	}

	*status_out = 404;
	*resp_body_out = dup_str("{\"error\":\"not found\"}\n", resp_len_out);
	return 1;
}
