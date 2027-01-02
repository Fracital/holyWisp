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
#define HW_RC_TOKEN_LEN     64

typedef struct rc_listener {
	char bind[64];
	char proto[8];  // "tcp" or "udp"
	char owner[32]; // "vibeos", "host", "stomp"
	char hostname[256];
	uint16_t port;
	uint8_t bind_len;
	uint8_t proto_len;
	uint8_t owner_len;
	uint16_t host_len;
} rc_listener;

struct hw_runtime_ctrl {
	hw_runtime_ctrl_cfg cfg;
	char auth_token[HW_RC_TOKEN_LEN + 1];
	char manifest_path[512];
	int manifest_written;
	char stomp_bin[512];
	// Pre-rendered /_hw/info response split around dynamic hosts_version number.
	char info_prefix[768];
	char info_suffix[768];
	size_t info_prefix_len;
	size_t info_suffix_len;
	hw_hosts *hosts;
	pthread_mutex_t mu;
	rc_listener listeners[HW_RC_MAX_LISTENERS];
	size_t listener_count;
};

static const char DIGITS2[201] =
    "0001020304050607080910111213141516171819202122232425262728293031323334353637383940414243444546474849"
    "5051525354555657585960616263646566676869707172737475767778798081828384858687888990919293949596979899";

static inline char *put_u64(char *p, uint64_t v) {
	if (v < 10) {
		*p++ = (char)('0' + v);
		return p;
	}
	if (v < 100) {
		memcpy(p, DIGITS2 + v * 2, 2);
		return p + 2;
	}
	char tmp[20];
	char *t = tmp + sizeof(tmp);
	while (v >= 100) {
		uint64_t q = v / 100;
		uint64_t r = v - q * 100;
		t -= 2;
		memcpy(t, DIGITS2 + r * 2, 2);
		v = q;
	}
	if (v >= 10) {
		t -= 2;
		memcpy(t, DIGITS2 + v * 2, 2);
	} else {
		*--t = (char)('0' + v);
	}
	size_t n = (size_t)((tmp + sizeof(tmp)) - t);
	memcpy(p, t, n);
	return p + n;
}

static inline char *put_i64(char *p, int64_t v) {
	if (v < 0) {
		*p++ = '-';
		return put_u64(p, (uint64_t)(-(v + 1)) + 1u);
	}
	return put_u64(p, (uint64_t)v);
}

static int ct_eq_token(const char *got, const char expected[HW_RC_TOKEN_LEN + 1]) {
	if (!got || strnlen(got, HW_RC_TOKEN_LEN + 1) != HW_RC_TOKEN_LEN) return 0;
	uint64_t diff = 0;
	for (size_t i = 0; i < HW_RC_TOKEN_LEN; i += 8) {
		uint64_t a, b;
		memcpy(&a, got + i, 8);
		memcpy(&b, expected + i, 8);
		diff |= a ^ b;
	}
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

static inline const char *find_bytes(const char *hay, size_t hay_len, const char *needle, size_t needle_len) {
	if (needle_len == 0) return hay;
	if (hay_len < needle_len) return NULL;
	const char *p = hay;
	const char *limit = hay + hay_len - needle_len + 1;
	char first = needle[0];
	while (p < limit) {
		const char *hit = memchr(p, first, (size_t)(limit - p));
		if (!hit) return NULL;
		if (needle_len == 1 || memcmp(hit + 1, needle + 1, needle_len - 1) == 0) return hit;
		p = hit + 1;
	}
	return NULL;
}

// 0 = literal byte, 1 = '"', 2 = '\\', 3 = '\n', 4 = '\r', 5 = '\t', 6 = skipped (< 0x20)
static const uint8_t JSON_ESC_LUT[256] = {
    6, 6, 6, 6, 6, 6, 6, 6, 6, 5, 3, 6, 6, 4, 6, 6, // 0x00..0x0f
    6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, // 0x10..0x1f
    ['"'] = 1, ['\\'] = 2,
};

static inline char *write_json_escaped_raw(char *dst, const char *in, size_t len) {
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)in[i];
		uint8_t cls = JSON_ESC_LUT[c];
		if (!cls) {
			*dst++ = (char)c;
		} else if (cls == 1) {
			*dst++ = '\\';
			*dst++ = '"';
		} else if (cls == 2) {
			*dst++ = '\\';
			*dst++ = '\\';
		} else if (cls == 3) {
			*dst++ = '\\';
			*dst++ = 'n';
		} else if (cls == 4) {
			*dst++ = '\\';
			*dst++ = 'r';
		} else if (cls == 5) {
			*dst++ = '\\';
			*dst++ = 't';
		}
	}
	return dst;
}

static void append_json_escaped_len(hw_buf *b, const char *in, size_t len) {
	(void)hw_buf_append_u8(b, '"');
	const char *p = in;
	const char *end = in + len;
	const char *run = p;
	while (p < end) {
		uint8_t cls = JSON_ESC_LUT[(unsigned char)*p];
		if (!cls) {
			p++;
			continue;
		}
		if (p > run) (void)hw_buf_append(b, run, (size_t)(p - run));
		switch (cls) {
		case 1:
			(void)hw_buf_append(b, "\\\"", 2);
			break;
		case 2:
			(void)hw_buf_append(b, "\\\\", 2);
			break;
		case 3:
			(void)hw_buf_append(b, "\\n", 2);
			break;
		case 4:
			(void)hw_buf_append(b, "\\r", 2);
			break;
		case 5:
			(void)hw_buf_append(b, "\\t", 2);
			break;
		default:
			break;
		}
		p++;
		run = p;
	}
	if (p > run) (void)hw_buf_append(b, run, (size_t)(p - run));
	(void)hw_buf_append_u8(b, '"');
}

static inline void append_json_escaped(hw_buf *b, const char *in) {
	if (!in) {
		(void)hw_buf_append(b, "\"\"", 2);
		return;
	}
	append_json_escaped_len(b, in, strlen(in));
}

// Transfer ownership of hw_buf's heap buffer straight to caller (zero extra malloc/memcpy).
static int buf_finish_json(hw_buf *b, int status, int *status_out, char **resp_body_out, size_t *resp_len_out) {
	size_t n = hw_buf_avail(b);
	if (b->off == 0 && hw_buf_append_u8(b, '\0') == 0) {
		*status_out = status;
		*resp_body_out = (char *)b->data;
		if (resp_len_out) *resp_len_out = n;
		hw_buf_init(b);
		return 1;
	}
	hw_buf_free(b);
	*status_out = 500;
	*resp_body_out = NULL;
	if (resp_len_out) *resp_len_out = 0;
	return 1;
}

static inline size_t make_json_key_pat(const char *key, char pat[128]) {
	size_t kl = strlen(key);
	if (kl + 3 > 128) return 0;
	pat[0] = '"';
	memcpy(pat + 1, key, kl);
	pat[kl + 1] = '"';
	pat[kl + 2] = '\0';
	return kl + 2;
}

// Extract a simple JSON string value for `"key":"value"` from a flat JSON object.
static int json_get_str(const char *json, size_t len, const char *key, char *out, size_t cap) {
	if (!json || !key || !out || cap == 0) return -1;
	char pat[128];
	size_t pn = make_json_key_pat(key, pat);
	if (pn == 0) return -1;
	const char *end = json + len;
	const char *p = json;
	while (p < end) {
		const char *hit = find_bytes(p, (size_t)(end - p), pat, pn);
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
		while (c < end) {
			const char *q = memchr(c, '"', (size_t)(end - c));
			const char *bs = memchr(c, '\\', q ? (size_t)(q - c) : (size_t)(end - c));
			if (!bs) {
				if (!q) return -1;
				size_t run = (size_t)(q - c);
				size_t copy = run < (cap - 1 - o) ? run : (cap - 1 - o);
				if (copy > 0) {
					memcpy(out + o, c, copy);
					o += copy;
				}
				out[o] = '\0';
				return 0;
			}
			size_t run = (size_t)(bs - c);
			size_t copy = run < (cap - 1 - o) ? run : (cap - 1 - o);
			if (copy > 0) {
				memcpy(out + o, c, copy);
				o += copy;
			}
			c = bs + 1;
			if (c >= end) return -1;
			char ch = *c++;
			if (ch == 'n') {
				ch = '\n';
			} else if (ch == 'r') {
				ch = '\r';
			} else if (ch == 't') {
				ch = '\t';
			}
			if (o + 1 < cap) out[o++] = ch;
		}
		return -1;
	}
	return -1;
}

// Single-pass extraction for `"bind"`, `"proto"`, `"owner"`, `"hostname"`, `"port"` from a listener POST body.
static int json_parse_listener(const char *json, size_t len, char bind_ip[64], char proto[8], char owner[32],
                               char hostname[256], uint16_t *port_out) {
	const char *p = json;
	const char *end = json + len;
	int got_port = 0;
	while (p < end) {
		const char *kq = memchr(p, '"', (size_t)(end - p));
		if (!kq) break;
		const char *kstart = kq + 1;
		const char *kend = memchr(kstart, '"', (size_t)(end - kstart));
		if (!kend) break;
		size_t klen = (size_t)(kend - kstart);
		const char *c = kend + 1;
		while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) c++;
		if (c >= end || *c != ':') {
			p = kend + 1;
			continue;
		}
		c++;
		while (c < end && (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n')) c++;
		if (c >= end) break;
		if (*c == '"') {
			c++;
			char *dst = NULL;
			size_t dcap = 0;
			if (klen == 4 && memcmp(kstart, "bind", 4) == 0) {
				dst = bind_ip;
				dcap = 64;
			} else if (klen == 5 && memcmp(kstart, "proto", 5) == 0) {
				dst = proto;
				dcap = 8;
			} else if (klen == 5 && memcmp(kstart, "owner", 5) == 0) {
				dst = owner;
				dcap = 32;
			} else if (klen == 8 && memcmp(kstart, "hostname", 8) == 0) {
				dst = hostname;
				dcap = 256;
			}
			size_t o = 0;
			while (c < end && *c != '"') {
				char ch = *c++;
				if (ch == '\\' && c < end) {
					char e = *c++;
					if (e == 'n') {
						ch = '\n';
					} else if (e == 'r') {
						ch = '\r';
					} else if (e == 't') {
						ch = '\t';
					} else {
						ch = e;
					}
				}
				if (dst && o + 1 < dcap) dst[o++] = ch;
			}
			if (c >= end) break;
			if (dst) dst[o] = '\0';
			p = c + 1;
		} else if (klen == 4 && memcmp(kstart, "port", 4) == 0 && (unsigned)(unsigned char)(*c - '0') <= 9u) {
			unsigned long v = 0;
			size_t digits = 0;
			while (c < end && (unsigned)(unsigned char)(*c - '0') <= 9u && digits < 15) {
				v = v * 10u + (unsigned long)(unsigned char)(*c - '0');
				c++;
				digits++;
			}
			if (v > 0 && v <= 65535) {
				*port_out = (uint16_t)v;
				got_port = 1;
			}
			p = c;
		} else {
			p = c + 1;
		}
	}
	return got_port ? 0 : -1;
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

static void build_info_template(hw_runtime_ctrl *rc) {
	char wt_json[128];
	if (rc->cfg.wt_port > 0) {
		snprintf(wt_json, sizeof(wt_json), "\"https://127.0.0.1:%u/\"", rc->cfg.wt_port);
	} else {
		memcpy(wt_json, "null", 5);
	}
	int pn = snprintf(rc->info_prefix, sizeof(rc->info_prefix),
	                  "{\"v\":1,\"pid\":%lld,\"version\":\"%s\","
	                  "\"ws_url\":\"ws://127.0.0.1:%u/\","
	                  "\"wt_url\":%s,"
	                  "\"http_url\":\"http://127.0.0.1:%u\","
	                  "\"control_url\":\"http://127.0.0.1:%u/_hw/\","
	                  "\"capabilities\":[\"wisp-v2\"%s%s,\"loopback-bind\",\"hosts-v1\"],"
	                  "\"hosts_version\":",
	                  (long long)getpid(), HW_VERSION, rc->cfg.http_port, wt_json, rc->cfg.http_port,
	                  rc->cfg.http_port, rc->cfg.has_vlan ? ",\"vlan-0xE6\"" : "",
	                  rc->cfg.has_thttp ? ",\"thttp-0xE5\"" : "");
	if (pn > 0 && (size_t)pn < sizeof(rc->info_prefix)) rc->info_prefix_len = (size_t)pn;

	char stomp_json[640];
	if (rc->stomp_bin[0]) {
		char esc[560];
		json_escape(rc->stomp_bin, esc, sizeof(esc));
		snprintf(stomp_json, sizeof(stomp_json), "{\"installed\":true,\"bin\":\"%s\"}", esc);
	} else {
		memcpy(stomp_json, "null", 5);
	}
	int sn = snprintf(rc->info_suffix, sizeof(rc->info_suffix), ",\"stomp\":%s}\n", stomp_json);
	if (sn > 0 && (size_t)sn < sizeof(rc->info_suffix)) rc->info_suffix_len = (size_t)sn;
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
		memcpy(wt_json, "null", 5);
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
	rc->auth_token[HW_RC_TOKEN_LEN] = '\0';
	hw_memzero(rnd, sizeof(rnd));

	detect_stomp_cli(rc->stomp_bin);
	build_info_template(rc);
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

static inline char *dup_len(const char *s, size_t n, size_t *len_out) {
	char *cp = malloc(n + 1);
	if (!cp) {
		if (len_out) *len_out = 0;
		return NULL;
	}
	memcpy(cp, s, n);
	cp[n] = '\0';
	if (len_out) *len_out = n;
	return cp;
}

#define DUP_LIT(s, len_out) dup_len((s), sizeof(s) - 1, (len_out))

static inline char *fmt_ok_version(uint64_t ver, size_t *len_out) {
	static const char prefix[] = "{\"ok\":true,\"version\":";
	char tmp[64];
	memcpy(tmp, prefix, sizeof(prefix) - 1);
	char *p = put_u64(tmp + sizeof(prefix) - 1, ver);
	*p++ = '}';
	*p++ = '\n';
	return dup_len(tmp, (size_t)(p - tmp), len_out);
}

static void append_match_obj(hw_buf *b, int matched, const hw_ext_match_result *res) {
	(void)hw_buf_append(b, matched ? "{\"matched\":true,\"extId\":" : "{\"matched\":false,\"extId\":",
	                    matched ? 24 : 25);
	append_json_escaped(b, res->ext_id);
	(void)hw_buf_append(b, ",\"extName\":", 11);
	append_json_escaped(b, res->ext_name);
	(void)hw_buf_append(b, ",\"action\":", 10);
	append_json_escaped(b, hw_ext_dnr_action_name(res->action));
	char tail[192];
	char *p = tail;
	memcpy(p, ",\"matchedRuleId\":", 17);
	p += 17;
	p = put_i64(p, res->matched_rule_id);
	memcpy(p, ",\"priority\":", 12);
	p += 12;
	p = put_i64(p, res->priority);
	if (res->is_dynamic) {
		memcpy(p, ",\"isDynamic\":true", 17);
		p += 17;
	} else {
		memcpy(p, ",\"isDynamic\":false", 18);
		p += 18;
	}
	if (res->is_session) {
		memcpy(p, ",\"isSession\":true", 17);
		p += 17;
	} else {
		memcpy(p, ",\"isSession\":false", 18);
		p += 18;
	}
	memcpy(p, ",\"redirectUrl\":", 15);
	p += 15;
	(void)hw_buf_append(b, tail, (size_t)(p - tail));
	append_json_escaped(b, res->redirect_url);
	(void)hw_buf_append_u8(b, '}');
}

// Fetch extension list using stack storage for <= 8 extensions, exact-sized malloc above 8.
static size_t ext_list_fetch(hw_ext_registry *reg, hw_ext_info stack_infos[8], hw_ext_info **out_infos,
                             int *out_heap) {
	size_t n = hw_ext_list(reg, stack_infos, 8);
	if (n <= 8) {
		*out_infos = stack_infos;
		*out_heap = 0;
		return n;
	}
	size_t cap = n < HW_EXT_MAX_EXTENSIONS ? n : HW_EXT_MAX_EXTENSIONS;
	hw_ext_info *heap = malloc(cap * sizeof(*heap));
	if (!heap) {
		*out_infos = NULL;
		*out_heap = 0;
		return 0;
	}
	size_t n2 = hw_ext_list(reg, heap, cap);
	*out_infos = heap;
	*out_heap = 1;
	return n2 < cap ? n2 : cap;
}

static int handle_ext_http(const char *sub, size_t sub_len, const char *method, const uint8_t *body, size_t body_len,
                           int *status_out, char **resp_body_out, size_t *resp_len_out) {
	hw_ext_registry *reg = hw_ext_global_registry();
	if (!reg) {
		*status_out = 500;
		*resp_body_out = DUP_LIT("{\"error\":\"extension registry unavailable\"}\n", resp_len_out);
		return 1;
	}

	if (sub_len == 4 && memcmp(sub, "list", 4) == 0 && strcmp(method, "GET") == 0) {
		hw_ext_info stack_infos[8];
		hw_ext_info *infos = NULL;
		int heap = 0;
		size_t lim = ext_list_fetch(reg, stack_infos, &infos, &heap);
		if (lim > 0 && !infos) {
			*status_out = 500;
			*resp_body_out = DUP_LIT("{\"error\":\"out of memory\"}\n", resp_len_out);
			return 1;
		}
		hw_buf b;
		hw_buf_init(&b);
		(void)hw_buf_reserve(&b, 32 + lim * 256);
		(void)hw_buf_append(&b, "{\"extensions\":[", 15);
		for (size_t i = 0; i < lim; i++) {
			const hw_ext_info *it = &infos[i];
			if (i > 0) (void)hw_buf_append_u8(&b, ',');
			(void)hw_buf_append(&b, "{\"id\":", 6);
			append_json_escaped(&b, it->id);
			(void)hw_buf_append(&b, ",\"name\":", 8);
			append_json_escaped(&b, it->name);
			(void)hw_buf_append(&b, ",\"version\":", 11);
			append_json_escaped(&b, it->version);
			(void)hw_buf_append(&b, ",\"rootDir\":", 11);
			append_json_escaped(&b, it->root_dir);
			char num[256];
			char *p = num;
			memcpy(p, ",\"manifestVersion\":", 19);
			p += 19;
			p = put_i64(p, it->manifest_version);
			if (it->has_service_worker) {
				memcpy(p, ",\"hasServiceWorker\":true", 24);
				p += 24;
			} else {
				memcpy(p, ",\"hasServiceWorker\":false", 25);
				p += 25;
			}
			if (it->has_bg_page) {
				memcpy(p, ",\"hasBgPage\":true", 17);
				p += 17;
			} else {
				memcpy(p, ",\"hasBgPage\":false", 18);
				p += 18;
			}
			memcpy(p, ",\"bgScriptCount\":", 17);
			p += 17;
			p = put_u64(p, it->bg_script_count);
			memcpy(p, ",\"staticRules\":", 15);
			p += 15;
			p = put_u64(p, it->static_rule_count);
			memcpy(p, ",\"dynamicRules\":", 16);
			p += 16;
			p = put_u64(p, it->dynamic_rule_count);
			memcpy(p, ",\"sessionRules\":", 16);
			p += 16;
			p = put_u64(p, it->session_rule_count);
			memcpy(p, ",\"virtualNowMs\":", 16);
			p += 16;
			p = put_u64(p, it->virtual_now_ms);
			*p++ = '}';
			(void)hw_buf_append(&b, num, (size_t)(p - num));
		}
		if (heap) free(infos);
		(void)hw_buf_append(&b, "]}\n", 3);
		return buf_finish_json(&b, 200, status_out, resp_body_out, resp_len_out);
	}

	if (sub_len == 7 && memcmp(sub, "install", 7) == 0 && strcmp(method, "POST") == 0) {
		char dir[HW_EXT_MAX_PATH] = "";
		char id[HW_EXT_ID_LEN + 1] = "";
		if (!body || body_len == 0 || json_get_str((const char *)body, body_len, "dir", dir, sizeof(dir)) != 0 ||
		    dir[0] == '\0') {
			*status_out = 400;
			*resp_body_out = DUP_LIT("{\"error\":\"dir required\"}\n", resp_len_out);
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

	if (sub_len == 9 && memcmp(sub, "uninstall", 9) == 0 && strcmp(method, "POST") == 0) {
		char id[HW_EXT_ID_LEN + 1] = "";
		if (!body || body_len == 0 || json_get_str((const char *)body, body_len, "id", id, sizeof(id)) != 0 ||
		    id[0] == '\0') {
			*status_out = 400;
			*resp_body_out = DUP_LIT("{\"error\":\"id required\"}\n", resp_len_out);
			return 1;
		}
		if (hw_ext_uninstall(reg, id) != 0) {
			*status_out = 404;
			*resp_body_out = DUP_LIT("{\"error\":\"not found\"}\n", resp_len_out);
			return 1;
		}
		*status_out = 200;
		*resp_body_out = DUP_LIT("{\"ok\":true}\n", resp_len_out);
		return 1;
	}

	if (sub_len == 6 && memcmp(sub, "policy", 6) == 0 && strcmp(method, "POST") == 0) {
		char id[HW_EXT_ID_LEN + 1] = "";
		char key[HW_EXT_MAX_STORAGE_KEY] = "";
		char val[4096] = "";
		if (!body || body_len == 0 || json_get_str((const char *)body, body_len, "id", id, sizeof(id)) != 0 ||
		    id[0] == '\0' || json_get_str((const char *)body, body_len, "key", key, sizeof(key)) != 0 ||
		    key[0] == '\0' || json_get_str((const char *)body, body_len, "value", val, sizeof(val)) != 0) {
			*status_out = 400;
			*resp_body_out = DUP_LIT("{\"error\":\"id, key, and value required\"}\n", resp_len_out);
			return 1;
		}
		if (hw_ext_storage_seed_managed(reg, id, key, val) != 0) {
			hw_ext_info info;
			int missing = hw_ext_get_info(reg, id, &info) != 0;
			*status_out = missing ? 404 : 400;
			*resp_body_out = missing ? DUP_LIT("{\"error\":\"not found\"}\n", resp_len_out)
			                         : DUP_LIT("{\"error\":\"invalid policy key or value\"}\n", resp_len_out);
			return 1;
		}
		*status_out = 200;
		*resp_body_out = DUP_LIT("{\"ok\":true}\n", resp_len_out);
		return 1;
	}

	if (sub_len == 5 && memcmp(sub, "match", 5) == 0 && strcmp(method, "POST") == 0) {
		char url[2048] = "";
		char ext_id[HW_EXT_ID_LEN + 1] = "";
		char rt_str[64] = "";
		char initiator[512] = "";
		char http_method[32] = "";
		if (!body || body_len == 0 || json_get_str((const char *)body, body_len, "url", url, sizeof(url)) != 0 ||
		    url[0] == '\0') {
			*status_out = 400;
			*resp_body_out = DUP_LIT("{\"error\":\"url required\"}\n", resp_len_out);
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
				*resp_body_out = DUP_LIT("{\"error\":\"invalid resourceType\"}\n", resp_len_out);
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
				*resp_body_out = DUP_LIT("{\"error\":\"not found\"}\n", resp_len_out);
				return 1;
			}
			hw_buf b;
			hw_buf_init(&b);
			(void)hw_buf_reserve(&b, 256);
			append_match_obj(&b, matched, &res);
			(void)hw_buf_append_u8(&b, '\n');
			return buf_finish_json(&b, 200, status_out, resp_body_out, resp_len_out);
		}

		hw_ext_info stack_infos[8];
		hw_ext_info *infos = NULL;
		int heap = 0;
		size_t lim = ext_list_fetch(reg, stack_infos, &infos, &heap);
		if (lim > 0 && !infos) {
			*status_out = 500;
			*resp_body_out = DUP_LIT("{\"error\":\"out of memory\"}\n", resp_len_out);
			return 1;
		}
		hw_buf b;
		hw_buf_init(&b);
		(void)hw_buf_reserve(&b, 32 + lim * 256);
		(void)hw_buf_append(&b, "{\"results\":[", 12);
		size_t emitted = 0;
		for (size_t i = 0; i < lim; i++) {
			hw_ext_match_result res;
			int matched = hw_ext_match_url_ex(reg, infos[i].id, url, init_arg, meth_arg, rtype, &res);
			if (matched < 0) continue;
			if (emitted++ > 0) (void)hw_buf_append_u8(&b, ',');
			append_match_obj(&b, matched, &res);
		}
		if (heap) free(infos);
		(void)hw_buf_append(&b, "]}\n", 3);
		return buf_finish_json(&b, 200, status_out, resp_body_out, resp_len_out);
	}

	*status_out = 404;
	*resp_body_out = DUP_LIT("{\"error\":\"not found\"}\n", resp_len_out);
	return 1;
}

int hw_runtime_ctrl_handle_http(hw_runtime_ctrl *rc, const hw_http_request *req, const uint8_t *body, size_t body_len,
                                int *status_out, char **resp_body_out, size_t *resp_len_out) {
	if (!rc || !req || memcmp(req->path, "/_hw/", 5) != 0) return 0;

	// Require constant-time Bearer auth_token on every /_hw/ endpoint.
	const char *auth = hw_http_header_get(req, "Authorization");
	if (!auth || strncasecmp(auth, "Bearer ", 7) != 0 || !ct_eq_token(auth + 7, rc->auth_token)) {
		*status_out = 401;
		*resp_body_out = DUP_LIT("{\"error\":\"unauthorized\"}\n", resp_len_out);
		return 1;
	}

	// Zero-copy query string stripping.
	const char *full = req->path;
	const char *q = strchr(full, '?');
	size_t plen = q ? (size_t)(q - full) : strlen(full);
	if (plen > 511) plen = 511;
	const char *sub = full + 5;
	size_t slen = plen - 5;
	const char *method = req->method;
	char m0 = method[0];

	if (slen == 4 && memcmp(sub, "info", 4) == 0 && m0 == 'G' && strcmp(method, "GET") == 0) {
		char vbuf[20];
		size_t vn = (size_t)(put_u64(vbuf, hw_hosts_version(rc->hosts)) - vbuf);
		size_t total = rc->info_prefix_len + vn + rc->info_suffix_len;
		if (total >= 1536) {
			*status_out = 500;
			*resp_body_out = DUP_LIT("{\"error\":\"format\"}\n", resp_len_out);
			return 1;
		}
		char *out = malloc(total + 1);
		if (!out) {
			*status_out = 500;
			*resp_body_out = NULL;
			if (resp_len_out) *resp_len_out = 0;
			return 1;
		}
		memcpy(out, rc->info_prefix, rc->info_prefix_len);
		memcpy(out + rc->info_prefix_len, vbuf, vn);
		memcpy(out + rc->info_prefix_len + vn, rc->info_suffix, rc->info_suffix_len);
		out[total] = '\0';
		*status_out = 200;
		*resp_body_out = out;
		if (resp_len_out) *resp_len_out = total;
		return 1;
	}

	if (slen >= 5 && memcmp(sub, "hosts", 5) == 0) {
		if (slen == 5) {
			if (m0 == 'G' && strcmp(method, "GET") == 0) {
				*resp_body_out = hw_hosts_to_json(rc->hosts, resp_len_out);
				*status_out = *resp_body_out ? 200 : 500;
				return 1;
			}
			if (m0 == 'P' && strcmp(method, "POST") == 0) {
				char host[256] = "", ip[64] = "", src_str[32] = "holywisp";
				if (!body || body_len == 0 ||
				    json_get_str((const char *)body, body_len, "host", host, sizeof(host)) != 0 ||
				    json_get_str((const char *)body, body_len, "ip", ip, sizeof(ip)) != 0) {
					*status_out = 400;
					*resp_body_out = DUP_LIT("{\"error\":\"host and ip required\"}\n", resp_len_out);
					return 1;
				}
				(void)json_get_str((const char *)body, body_len, "source", src_str, sizeof(src_str));
				hw_host_source src = HW_HOST_SRC_HOLYWISP;
				if (hw_hosts_parse_source(src_str, &src) != 0 || src == HW_HOST_SRC_OS) {
					src = HW_HOST_SRC_HOLYWISP;
				}
				if (hw_hosts_upsert(rc->hosts, host, ip, src) != 0) {
					*status_out = 400;
					*resp_body_out = DUP_LIT("{\"error\":\"invalid host or ip\"}\n", resp_len_out);
					return 1;
				}
				*status_out = 200;
				*resp_body_out = fmt_ok_version(hw_hosts_version(rc->hosts), resp_len_out);
				return 1;
			}
		} else if (sub[5] == '/' && m0 == 'D' && strcmp(method, "DELETE") == 0) {
			char host_buf[512];
			const char *host = sub + 6;
			if (q || plen == 511) {
				size_t hlen = slen - 6;
				memcpy(host_buf, host, hlen);
				host_buf[hlen] = '\0';
				host = host_buf;
			}
			int removed = hw_hosts_remove(rc->hosts, host);
			if (!removed) {
				*status_out = 404;
				*resp_body_out = DUP_LIT("{\"error\":\"not found\"}\n", resp_len_out);
				return 1;
			}
			*status_out = 200;
			*resp_body_out = fmt_ok_version(hw_hosts_version(rc->hosts), resp_len_out);
			return 1;
		}
	}

	// Single-pass extraction + JSON escaping straight into hw_buf (zero temp stack buffers).
	if (slen >= 9 && memcmp(sub, "listeners", 9) == 0) {
		if (slen == 9) {
			if (m0 == 'G' && strcmp(method, "GET") == 0) {
				hw_buf b;
				hw_buf_init(&b);
				pthread_mutex_lock(&rc->mu);
				size_t count = rc->listener_count;
				(void)hw_buf_reserve(&b, 32 + count * 128);
				if (b.data) {
					size_t cap = b.cap;
					char *dst = (char *)b.data;
					size_t pos = 0;
					memcpy(dst, "{\"listeners\":[", 14);
					pos = 14;
					for (size_t i = 0; i < count; i++) {
						const rc_listener *l = &rc->listeners[i];
						size_t need = (size_t)l->bind_len * 2 + (size_t)l->owner_len * 2 +
						              (size_t)l->host_len * 2 + l->proto_len + 80;
						if (pos + need > cap) {
							b.len = pos;
							if (hw_buf_reserve(&b, need + 16) != 0) break;
							dst = (char *)b.data;
							cap = b.cap;
						}
						if (i > 0) dst[pos++] = ',';
						memcpy(dst + pos, "{\"bind\":\"", 9);
						pos += 9;
						pos = (size_t)(write_json_escaped_raw(dst + pos, l->bind, l->bind_len) - dst);
						memcpy(dst + pos, "\",\"port\":", 9);
						pos += 9;
						pos = (size_t)(put_u64(dst + pos, l->port) - dst);
						memcpy(dst + pos, ",\"proto\":\"", 10);
						pos += 10;
						memcpy(dst + pos, l->proto, l->proto_len);
						pos += l->proto_len;
						memcpy(dst + pos, "\",\"owner\":\"", 11);
						pos += 11;
						pos = (size_t)(write_json_escaped_raw(dst + pos, l->owner, l->owner_len) - dst);
						memcpy(dst + pos, "\",\"hostname\":\"", 14);
						pos += 14;
						pos = (size_t)(write_json_escaped_raw(dst + pos, l->hostname, l->host_len) - dst);
						dst[pos++] = '"';
						dst[pos++] = '}';
					}
					b.len = pos;
				}
				pthread_mutex_unlock(&rc->mu);
				(void)hw_buf_append(&b, "]}\n", 3);
				return buf_finish_json(&b, 200, status_out, resp_body_out, resp_len_out);
			}
			if (m0 == 'P' && strcmp(method, "POST") == 0) {
				char bind_ip[64] = "127.0.0.1", proto[8] = "tcp", owner[32] = "vibeos", hostname[256] = "";
				uint16_t port = 0;
				if (!body || body_len == 0 ||
				    json_parse_listener((const char *)body, body_len, bind_ip, proto, owner, hostname, &port) != 0) {
					*status_out = 400;
					*resp_body_out = DUP_LIT("{\"error\":\"valid port required\"}\n", resp_len_out);
					return 1;
				}
				if ((memcmp(proto, "tcp", 4) != 0) && (memcmp(proto, "udp", 4) != 0)) {
					*status_out = 400;
					*resp_body_out = DUP_LIT("{\"error\":\"proto must be tcp or udp\"}\n", resp_len_out);
					return 1;
				}
				size_t blen = strlen(bind_ip);
				size_t olen = strlen(owner);
				size_t hlen = strlen(hostname);
				if (blen >= sizeof(((rc_listener *)0)->bind)) blen = sizeof(((rc_listener *)0)->bind) - 1;
				if (olen >= sizeof(((rc_listener *)0)->owner)) olen = sizeof(((rc_listener *)0)->owner) - 1;
				if (hlen >= sizeof(((rc_listener *)0)->hostname)) hlen = sizeof(((rc_listener *)0)->hostname) - 1;

				pthread_mutex_lock(&rc->mu);
				int updated = 0;
				for (size_t i = 0; i < rc->listener_count; i++) {
					rc_listener *l = &rc->listeners[i];
					if (l->port == port && memcmp(l->proto, proto, 4) == 0 && l->bind_len == blen &&
					    memcmp(l->bind, bind_ip, blen) == 0) {
						memcpy(l->owner, owner, olen);
						l->owner[olen] = '\0';
						l->owner_len = (uint8_t)olen;
						memcpy(l->hostname, hostname, hlen);
						l->hostname[hlen] = '\0';
						l->host_len = (uint16_t)hlen;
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
						memcpy(l->bind, bind_ip, blen);
						l->bind[blen] = '\0';
						l->bind_len = (uint8_t)blen;
						l->port = port;
						memcpy(l->proto, proto, 4);
						l->proto_len = 3;
						memcpy(l->owner, owner, olen);
						l->owner[olen] = '\0';
						l->owner_len = (uint8_t)olen;
						memcpy(l->hostname, hostname, hlen);
						l->hostname[hlen] = '\0';
						l->host_len = (uint16_t)hlen;
					}
				}
				pthread_mutex_unlock(&rc->mu);
				*status_out = ok ? 200 : 507;
				*resp_body_out =
				    ok ? DUP_LIT("{\"ok\":true}\n", resp_len_out) : DUP_LIT("{\"error\":\"listener table full\"}\n", resp_len_out);
				return 1;
			}
		} else if (sub[9] == '/' && m0 == 'D' && strcmp(method, "DELETE") == 0) {
			const char *spec = sub + 10;
			size_t spec_len = slen - 10;
			const char *slash = memchr(spec, '/', spec_len);
			if (!slash || slash == spec) {
				*status_out = 400;
				*resp_body_out = DUP_LIT("{\"error\":\"expected /_hw/listeners/<proto>/<port>\"}\n", resp_len_out);
				return 1;
			}
			size_t proto_l = (size_t)(slash - spec);
			if (proto_l >= 8) proto_l = 7;
			const char *port_s = slash + 1;
			const char *port_end = spec + spec_len;
			unsigned long pval = 0;
			while (port_s < port_end && (unsigned)(unsigned char)(*port_s - '0') <= 9u) {
				pval = pval * 10u + (unsigned long)(unsigned char)(*port_s - '0');
				if (pval > 65535) break;
				port_s++;
			}
			if (pval == 0 || pval > 65535) {
				*status_out = 400;
				*resp_body_out = DUP_LIT("{\"error\":\"invalid port\"}\n", resp_len_out);
				return 1;
			}
			int removed = 0;
			pthread_mutex_lock(&rc->mu);
			size_t w = 0;
			for (size_t i = 0; i < rc->listener_count; i++) {
				if (rc->listeners[i].port == (uint16_t)pval && rc->listeners[i].proto_len == proto_l &&
				    memcmp(rc->listeners[i].proto, spec, proto_l) == 0) {
					removed++;
					continue;
				}
				if (w != i) rc->listeners[w] = rc->listeners[i];
				w++;
			}
			rc->listener_count = w;
			pthread_mutex_unlock(&rc->mu);
			*status_out = removed ? 200 : 404;
			*resp_body_out = removed ? DUP_LIT("{\"ok\":true}\n", resp_len_out)
			                         : DUP_LIT("{\"error\":\"not found\"}\n", resp_len_out);
			return 1;
		}
	}

	if (slen >= 4 && memcmp(sub, "ext/", 4) == 0) {
		return handle_ext_http(sub + 4, slen - 4, method, body, body_len, status_out, resp_body_out, resp_len_out);
	}

	*status_out = 404;
	*resp_body_out = DUP_LIT("{\"error\":\"not found\"}\n", resp_len_out);
	return 1;
}
