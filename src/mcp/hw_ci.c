/*
 * src/mcp/hw_ci.c - Pure C11 compartmentalized CI runner and API-only HTTP server.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ci.h"

#include "holywisp/base64.h"
#include "holywisp/sha256.h"
#include "../npm/edge_tui.h"

#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>

static const hw_ci_repo g_pinned_repos[] = {
    {"Fracital/holyWisp", "holywisp", "/home/dev/src/holyWisp", "master", "format,build,test,cross:all", 0},
    {"Fracital/powerMouse", "powermouse", "/home/dev/src/powermouse", "master",
     "format,lint,prose,typecheck,build,test", 0},
    {"Fracital/vibeOS", "vibeos", "/home/dev/src/vibeos", "master", "lint,typecheck,test", 0},
    {"Fracital/Fracital", "fracital", "/home/dev/src/Fracital", "main", "format,build,test", 0},
    {"Fracital/estrogen", "estrogen", "/home/dev/src/estrogen", "main", "format,lint,prose,build,test", 0},
    {"Fracital/holt", "holt", "/home/dev/src/holt", "main", "build,test", 0},
    {"aireplacedu/kewl", "kewl", "/home/dev/src/kewl", "main", "lint,typecheck,build,test", 0},
    {"Fracital/abstract", "abstract", "/home/dev/src/abstract", "main", "typecheck,build,test", 0},
    {"Fracital/abstractv2", "abstractv2", "/home/dev/src/abstractv2", "main", "build,test", 0},
    {"Fracital/FlyingGorilla", "fg", "/home/dev/src/FlyingGorilla", "v3.10.0-anticheat", "build,test", 0},
    {"rebel10n/KrunkNative", "krunk", "/home/dev/src/KrunkNative", "main", "lint,build,test,cross:all", 0},
    {"rebel10n/KrunkRust", "krunkrust", "/home/dev/src/KrunkRust", "main", "lint,build,test,cross:all", 0},
    {"rebel10n/KrunkBots", "krunkbots", "/home/dev/src/krunkbots", "main", "lint,build,test", 0},
    {"Fracital/infra", "infra", "/home/dev/src/infra", "main", "format,prose", 0},
    {"Fracital/wisp.baby", "wispbaby", "/home/dev/src/wisp.baby", "main", "test", 0},
    {"Fracital/PoppyTroppy", "poppytroppy", "/home/dev/src/poppytroppy", "main", "build,test", 0},
    {"Fracital/Darkmatter", "darkmatter", "/home/dev/src/cantseegravity", "main", "lint,build,test,cross:all", 0},
    {"Fracital/agentic-patches", "agentic-patches", "/home/dev/src/agentic-patches", "main", "test", 0},
    {"Fracital/UltravioletV4", "ultraviolet", "/home/dev/src/Ultraviolet2", "main", "prose,build,test", 0},
    {"Fracital/UltravioletV4-App", "ultraviolet-app", "/home/dev/src/Ultraviolet-App", "main", "build,test", 0},
    {"Fracital/zerotrust", "zerotrust", "/home/dev/src/zerotrust", "development-reliability-2026-12-14", "build,test", 0},
};
static const size_t g_pinned_repo_count = sizeof(g_pinned_repos) / sizeof(g_pinned_repos[0]);

static int g_bwrap_cached = -1;
static pthread_once_t g_runner_name_once = PTHREAD_ONCE_INIT;
static char g_runner_name_cached[64] = "local";

static void ci_init_runner_name(void) {
	char host[128] = "";
	if (gethostname(host, sizeof(host) - 1) == 0 && host[0]) {
		host[sizeof(host) - 1] = '\0';
		char *dot = strchr(host, '.');
		if (dot) *dot = '\0';
		size_t o = 0;
		for (size_t i = 0; host[i] && o + 1 < sizeof(g_runner_name_cached); i++) {
			unsigned char c = (unsigned char)host[i];
			if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
			    c == '_') {
				g_runner_name_cached[o++] = (char)c;
			}
		}
		if (o > 0) {
			g_runner_name_cached[o] = '\0';
			return;
		}
	}
	snprintf(g_runner_name_cached, sizeof(g_runner_name_cached), "local");
}

static const char *ci_runner_name(void) {
	const char *env = getenv("HW_CI_RUNNER_NAME");
	if (env && env[0]) return env;
	pthread_once(&g_runner_name_once, ci_init_runner_name);
	return g_runner_name_cached;
}

static void ci_copy_runner_name(char *dst, size_t cap) {
	if (!dst || cap == 0) return;
	const char *src = ci_runner_name();
	size_t n = strlen(src);
	if (n >= cap) n = cap - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
}

static void ci_sh_quote(const char *src, char *out, size_t cap) {
	if (!out || cap == 0) return;
	size_t o = 0;
	if (o + 1 < cap) out[o++] = '\'';
	for (const char *p = src ? src : ""; *p && o + 4 < cap; p++) {
		if (*p == '\'') {
			memcpy(out + o, "'\\''", 4);
			o += 4;
		} else {
			out[o++] = *p;
		}
	}
	if (o + 1 < cap) out[o++] = '\'';
	out[o] = '\0';
}

// --- Security & string helpers ---

int hw_ci_ct_equal(const char *a, const char *b) {
	if (!a || !b) return 0;
	size_t la = strlen(a);
	size_t lb = strlen(b);
	if (la == 0 || la != lb) return 0;
	unsigned char diff = 0;
	for (size_t i = 0; i < la; i++) {
		diff |= (unsigned char)(a[i] ^ b[i]);
	}
	return diff == 0;
}

static void hex_encode(const uint8_t *in, size_t n, char *out) {
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < n; i++) {
		out[i * 2] = hex[(in[i] >> 4) & 0xf];
		out[i * 2 + 1] = hex[in[i] & 0xf];
	}
	out[n * 2] = '\0';
}

int hw_ci_verify_signature(const char *secret, const void *body, size_t body_len, const char *sig_header) {
	if (!secret || strlen(secret) < 16) return 0;
	if (!sig_header || strncmp(sig_header, "sha256=", 7) != 0) return 0;
	uint8_t digest[HW_SHA256_LEN];
	hw_hmac_sha256((const uint8_t *)secret, strlen(secret), body ? body : "", body_len, digest);
	char expected[7 + HW_SHA256_LEN * 2 + 1];
	memcpy(expected, "sha256=", 7);
	hex_encode(digest, HW_SHA256_LEN, expected + 7);
	return hw_ci_ct_equal(expected, sig_header);
}

const hw_ci_repo *hw_ci_find_repo(const char *name_or_slug) {
	if (!name_or_slug || !name_or_slug[0]) return NULL;
	const char *lookup = name_or_slug;
	unsigned char c0 = (unsigned char)name_or_slug[0];
	if (c0 >= 'A' && c0 <= 'Z') c0 = (unsigned char)(c0 + 32);
	switch (c0) {
	case 'c':
		if (strcasecmp(name_or_slug, "cantseegravity") == 0) lookup = "Fracital/Darkmatter";
		break;
	case 'f':
		if (strcasecmp(name_or_slug, "Fracital/CantSeeGravity") == 0) {
			lookup = "Fracital/Darkmatter";
		} else if (strcasecmp(name_or_slug, "Fracital/Ultraviolet2") == 0 ||
		           strcasecmp(name_or_slug, "Fracital/UltravioletV2") == 0) {
			lookup = "Fracital/UltravioletV4";
		}
		break;
	case '@':
		if (strcasecmp(name_or_slug, "@sysce/ultraviolet") == 0) lookup = "Fracital/UltravioletV4";
		break;
	case 'u':
		if (strcasecmp(name_or_slug, "Ultraviolet2") == 0 || strcasecmp(name_or_slug, "UltravioletV2") == 0 ||
		    strcasecmp(name_or_slug, "UltravioletV4") == 0 || strcasecmp(name_or_slug, "uv") == 0) {
			lookup = "Fracital/UltravioletV4";
		} else if (strcasecmp(name_or_slug, "uv-app") == 0 || strcasecmp(name_or_slug, "uv-fracital") == 0 ||
		           strcasecmp(name_or_slug, "Ultraviolet-App") == 0 ||
		           strcasecmp(name_or_slug, "UltravioletV4-App") == 0) {
			lookup = "Fracital/UltravioletV4-App";
		}
		break;
	default:
		break;
	}
	unsigned char l0 = (unsigned char)lookup[0];
	if (l0 >= 'A' && l0 <= 'Z') l0 = (unsigned char)(l0 + 32);
	for (size_t i = 0; i < g_pinned_repo_count; i++) {
		unsigned char f0 = (unsigned char)g_pinned_repos[i].full_name[0];
		if (f0 >= 'A' && f0 <= 'Z') f0 = (unsigned char)(f0 + 32);
		unsigned char s0 = (unsigned char)g_pinned_repos[i].slug[0];
		if (s0 >= 'A' && s0 <= 'Z') s0 = (unsigned char)(s0 + 32);
		if ((f0 == l0 && strcasecmp(g_pinned_repos[i].full_name, lookup) == 0) ||
		    (s0 == l0 && strcasecmp(g_pinned_repos[i].slug, lookup) == 0)) {
			return &g_pinned_repos[i];
		}
	}
	return NULL;
}

static int ci_is_dir(const char *p) {
	struct stat st;
	return p && p[0] && stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

const char *hw_ci_resolve_repo_path(const hw_ci_repo *r, char *out, size_t cap) {
	if (!out || cap == 0) return "";
	out[0] = '\0';
	if (!r || !r->repo_path || !r->repo_path[0]) return out;
	if (ci_is_dir(r->repo_path)) {
		snprintf(out, cap, "%s", r->repo_path);
		return out;
	}
	static const char prefix[] = "/home/dev/src/";
	const size_t plen = sizeof(prefix) - 1;
	if (strncmp(r->repo_path, prefix, plen) == 0) {
		const char *home = getenv("HOME");
		const char *tail = r->repo_path + plen;
		if (home && home[0] && tail[0]) {
			char cand[4096];
			int n = snprintf(cand, sizeof(cand), "%s/src/%s", home, tail);
			if (n > 0 && (size_t)n < sizeof(cand) && ci_is_dir(cand)) {
				snprintf(out, cap, "%s", cand);
				return out;
			}
			if (r->slug && strcasecmp(r->slug, "darkmatter") == 0) {
				static const char *const dm_names[] = {"CantSeeGravity", "Darkmatter"};
				for (size_t i = 0; i < sizeof(dm_names) / sizeof(dm_names[0]); i++) {
					n = snprintf(cand, sizeof(cand), "%s/src/%s", home, dm_names[i]);
					if (n > 0 && (size_t)n < sizeof(cand) && ci_is_dir(cand)) {
						snprintf(out, cap, "%s", cand);
						return out;
					}
				}
			}
			if (r->full_name && r->full_name[0]) {
				const char *slash = strrchr(r->full_name, '/');
				const char *name = slash ? slash + 1 : r->full_name;
				if (name[0]) {
					n = snprintf(cand, sizeof(cand), "%s/src/%s", home, name);
					if (n > 0 && (size_t)n < sizeof(cand) && ci_is_dir(cand)) {
						snprintf(out, cap, "%s", cand);
						return out;
					}
				}
			}
		}
	}
	snprintf(out, cap, "%s", r->repo_path);
	return out;
}

static void replace_all(char *buf, const char *needle, const char *repl) {
	if (!buf || !needle || !needle[0]) return;
	size_t nlen = strlen(needle);
	size_t rlen = strlen(repl);
	char *p = buf;
	while ((p = strstr(p, needle)) != NULL) {
		size_t tail = strlen(p + nlen);
		if (rlen <= nlen) {
			memcpy(p, repl, rlen);
			memmove(p + rlen, p + nlen, tail + 1);
			p += rlen;
		} else {
			// Skip expansion to stay strictly in-bounds of caller buffer.
			memset(p, '*', nlen);
			p += nlen;
		}
	}
}

void hw_ci_redact_secrets(char *buf, const char *secret1, const char *secret2) {
	if (!buf) return;
	if (secret1 && strlen(secret1) >= 8) replace_all(buf, secret1, "[REDACTED]");
	if (secret2 && strlen(secret2) >= 8) replace_all(buf, secret2, "[REDACTED]");
	static const char *const prefixes[] = {"ghp_", "gho_", "ghu_", "ghs_", "ghr_", "github_pat_"};
	for (size_t k = 0; k < sizeof(prefixes) / sizeof(prefixes[0]); k++) {
		char *p = buf;
		size_t plen = strlen(prefixes[k]);
		while ((p = strstr(p, prefixes[k])) != NULL) {
			char *q = p + plen;
			size_t run = 0;
			while (isalnum((unsigned char)q[run]) || q[run] == '_') run++;
			if (run >= 16) {
				memset(p, '*', plen + run);
				p += plen + run;
			} else {
				p += plen;
			}
		}
	}
}

static void json_escape(const char *src, char *dst, size_t cap) {
	if (!cap) return;
	size_t o = 0;
	for (const char *p = src ? src : ""; *p && o + 6 < cap; p++) {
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
		} else if (c >= 0x20) {
			dst[o++] = (char)c;
		}
	}
	dst[o] = '\0';
}

// Minimal JSON string field finder (handles escaped quotes).
static int json_get_str_in(const char *json, const char *key, char *out, size_t cap) {
	if (!json || !key || !out || cap == 0) return 0;
	size_t klen = strlen(key);
	if (klen + 3 > 128) return 0;
	char pat[128];
	pat[0] = '"';
	memcpy(pat + 1, key, klen);
	pat[1 + klen] = '"';
	pat[2 + klen] = '\0';
	size_t plen = klen + 2;
	const char *p = json;
	while ((p = strstr(p, pat)) != NULL) {
		const char *q = p + plen;
		while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
		if (*q != ':') {
			p = q;
			continue;
		}
		q++;
		while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
		if (*q != '"') {
			p = q;
			continue;
		}
		q++;
		size_t o = 0;
		while (*q && *q != '"' && o + 1 < cap) {
			if (*q == '\\' && q[1]) {
				q++;
			}
			out[o++] = *q++;
		}
		out[o] = '\0';
		return 1;
	}
	return 0;
}

int hw_ci_json_get_str(const char *json, const char *key, char *out, size_t cap) {
	return json_get_str_in(json, key, out, cap);
}

static int json_parse_str_array(const char *json, const char *key, char out[][128], int max_items, size_t item_cap) {
	if (!json || !key || max_items <= 0) return 0;
	size_t klen = strlen(key);
	if (klen + 3 > 128) return 0;
	char pat[128];
	pat[0] = '"';
	memcpy(pat + 1, key, klen);
	pat[1 + klen] = '"';
	pat[2 + klen] = '\0';
	const char *p = strstr(json, pat);
	if (!p) return 0;
	p = strchr(p + klen + 2, '[');
	if (!p) return 0;
	p++;
	int count = 0;
	while (*p && *p != ']' && count < max_items) {
		while (*p && *p != '"' && *p != ']') p++;
		if (*p != '"') break;
		p++;
		size_t o = 0;
		while (*p && *p != '"' && o + 1 < item_cap) {
			if (*p == '\\' && p[1]) p++;
			out[count][o++] = *p++;
		}
		out[count][o] = '\0';
		while (*p && *p != '"') p++;
		if (*p == '"') p++;
		count++;
	}
	return count;
}

const char *hw_ci_runner_cfg_get_cmd(const hw_ci_runner_cfg *cfg, const char *step) {
	if (!cfg || !step || !step[0]) return NULL;
	for (int i = 0; i < cfg->cmd_count && i < HW_CI_MAX_STEP_CMDS; i++) {
		if (strcmp(cfg->cmd_keys[i], step) == 0 && cfg->cmd_vals[i][0]) return cfg->cmd_vals[i];
	}
	return NULL;
}

static void parse_commands_obj(const char *json, hw_ci_runner_cfg *out) {
	const char *csec = strstr(json, "\"commands\"");
	if (!csec) return;
	const char *p = csec + 10;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p != ':') return;
	p++;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (*p != '{') return;
	p++;
	// Parse strictly within this object's matching closing brace.
	int depth = 1;
	while (*p && depth > 0) {
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
		if (*p == '}') {
			depth--;
			p++;
			break;
		}
		if (*p != '"') {
			if (*p == '{')
				depth++;
			else if (*p == '}')
				depth--;
			p++;
			continue;
		}
		// Read key string.
		p++;
		char key[32];
		size_t ko = 0;
		while (*p && *p != '"') {
			if (*p == '\\' && p[1]) p++;
			if (ko + 1 < sizeof(key)) key[ko++] = *p;
			p++;
		}
		key[ko] = '\0';
		if (*p == '"') p++;
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
		if (*p != ':') continue;
		p++;
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
		if (*p == '"') {
			p++;
			char val[512];
			size_t vo = 0;
			while (*p && *p != '"') {
				if (*p == '\\' && p[1]) p++;
				if (vo + 1 < sizeof(val)) val[vo++] = *p;
				p++;
			}
			val[vo] = '\0';
			if (*p == '"') p++;
			if (depth == 1 && key[0] && val[0] && out->cmd_count < HW_CI_MAX_STEP_CMDS) {
				snprintf(out->cmd_keys[out->cmd_count], sizeof(out->cmd_keys[0]), "%s", key);
				snprintf(out->cmd_vals[out->cmd_count], sizeof(out->cmd_vals[0]), "%s", val);
				out->cmd_count++;
			}
		} else if (*p == '{') {
			depth++;
			p++;
		}
	}
}

void hw_ci_parse_runner_config(const char *json, hw_ci_runner_cfg *out) {
	if (!out) return;
	memset(out, 0, sizeof(*out));
	snprintf(out->prefer, sizeof(out->prefer), "bench");
	ci_copy_runner_name(out->fallback, sizeof(out->fallback));
	out->max_jobs = 8;
	out->memory_high_mb = 4096;
	out->memory_max_mb = 5120;
	out->fallback_on_oom = 1;
	snprintf(out->gh_check_name, sizeof(out->gh_check_name), "holywisp-ci");
	out->gh_env_url[0] = '\0';
	out->gh_required_context_count = 0;
	if (!json || !json[0]) return;
	parse_commands_obj(json, out);
	(void)json_get_str_in(json, "releaseTag", out->release_tag, sizeof(out->release_tag));
	(void)json_get_str_in(json, "pmDir", out->pm_package_dir, sizeof(out->pm_package_dir));
	const char *ap = strstr(json, "\"approvalRequired\"");
	if (!ap) ap = strstr(json, "\"approvalGate\"");
	if (ap && (ap = strchr(ap, ':')) != NULL) {
		ap++;
		while (*ap == ' ' || *ap == '\t') ap++;
		if (strncmp(ap, "true", 4) == 0) out->approval_required = 1;
	}
	char creds_tmp[8][128];
	int ncreds = json_parse_str_array(json, "credentials", creds_tmp, 8, 32);
	out->credential_count = ncreds;
	for (int i = 0; i < ncreds; i++) {
		snprintf(out->credentials[i], sizeof(out->credentials[i]), "%.31s", creds_tmp[i]);
	}
	const char *ghsec = strstr(json, "\"github\"");
	if (ghsec) {
		const char *gbrace = strchr(ghsec, '{');
		if (gbrace) {
			(void)json_get_str_in(gbrace, "checkName", out->gh_check_name, sizeof(out->gh_check_name));
			(void)json_get_str_in(gbrace, "environmentUrl", out->gh_env_url, sizeof(out->gh_env_url));
			char ctx_tmp[8][128];
			int nc = json_parse_str_array(gbrace, "requiredContexts", ctx_tmp, 8, 64);
			out->gh_required_context_count = nc;
			for (int i = 0; i < nc; i++) {
				snprintf(out->gh_required_contexts[i], sizeof(out->gh_required_contexts[i]), "%.63s", ctx_tmp[i]);
			}
		}
	}
	const char *rsec = strstr(json, "\"runner\"");
	if (!rsec) return;
	const char *brace = strchr(rsec, '{');
	if (!brace) return;
	(void)json_get_str_in(brace, "prefer", out->prefer, sizeof(out->prefer));
	(void)json_get_str_in(brace, "fallback", out->fallback, sizeof(out->fallback));
	const char *p;
	if ((p = strstr(brace, "\"maxJobs\"")) != NULL && (p = strchr(p, ':')) != NULL) {
		int v = atoi(p + 1);
		if (v >= 1 && v <= 28) out->max_jobs = v;
	}
	if ((p = strstr(brace, "\"memoryHighMb\"")) != NULL && (p = strchr(p, ':')) != NULL) {
		int v = atoi(p + 1);
		if (v >= 512 && v <= 12288) out->memory_high_mb = v;
	}
	if ((p = strstr(brace, "\"memoryMaxMb\"")) != NULL && (p = strchr(p, ':')) != NULL) {
		int v = atoi(p + 1);
		if (v >= 512 && v <= 15360) out->memory_max_mb = v;
	}
	if ((p = strstr(brace, "\"fallbackOnOom\"")) != NULL && (p = strchr(p, ':')) != NULL) {
		p++;
		while (*p == ' ' || *p == '\t') p++;
		if (strncmp(p, "false", 5) == 0)
			out->fallback_on_oom = 0;
		else if (strncmp(p, "true", 4) == 0)
			out->fallback_on_oom = 1;
	}
	char tools_tmp[8][128];
	int nt = json_parse_str_array(brace, "requiredTools", tools_tmp, 8, 32);
	out->required_tool_count = nt;
	for (int i = 0; i < nt; i++)
		snprintf(out->required_tools[i], sizeof(out->required_tools[i]), "%.31s", tools_tmp[i]);
	out->asset_bind_count = json_parse_str_array(brace, "assetBinds", out->asset_binds, 8, 128);
}

static int is_valid_sha40(const char *s) {
	if (!s || strlen(s) != 40) return 0;
	for (int i = 0; i < 40; i++) {
		if (!isxdigit((unsigned char)s[i])) return 0;
	}
	return 1;
}

int hw_ci_evaluate_webhook(const char *event, const char *body, char *out_repo, size_t repo_cap, char *out_branch,
                           size_t branch_cap, char *out_sha, size_t sha_cap, char *out_reason, size_t reason_cap) {
	if (!event || !body || !body[0]) {
		if (out_reason) snprintf(out_reason, reason_cap, "empty payload");
		return -400;
	}
	const char *repo_obj = strstr(body, "\"repository\"");
	char full_name[256] = "";
	if (!repo_obj || !json_get_str_in(repo_obj, "full_name", full_name, sizeof(full_name))) {
		if (out_reason) snprintf(out_reason, reason_cap, "missing repository.full_name");
		return -403;
	}
	const hw_ci_repo *repo = hw_ci_find_repo(full_name);
	if (!repo) {
		if (out_reason) snprintf(out_reason, reason_cap, "repository '%s' is not in pinned CI allowlist", full_name);
		return -403;
	}
	if (out_repo) snprintf(out_repo, repo_cap, "%s", repo->full_name);

	if (strcmp(event, "ping") == 0) return 1;

	if (strcmp(event, "push") == 0) {
		char ref[256] = "";
		char sha[64] = "";
		if (strstr(body, "\"deleted\":true") || strstr(body, "\"deleted\": true")) {
			if (out_reason) snprintf(out_reason, reason_cap, "branch deleted");
			return 0;
		}
		if (!json_get_str_in(body, "ref", ref, sizeof(ref)) || strncmp(ref, "refs/heads/", 11) != 0) {
			if (out_reason) snprintf(out_reason, reason_cap, "non-branch ref ignored");
			return 0;
		}
		if (!json_get_str_in(body, "after", sha, sizeof(sha)) || !is_valid_sha40(sha)) {
			if (out_reason) snprintf(out_reason, reason_cap, "invalid commit sha");
			return 0;
		}
		if (out_branch) snprintf(out_branch, branch_cap, "%s", ref + 11);
		if (out_sha) snprintf(out_sha, sha_cap, "%s", sha);
		return 2;
	}

	if (strcmp(event, "pull_request") == 0) {
		char action[64] = "";
		if (!json_get_str_in(body, "action", action, sizeof(action)) ||
		    (strcmp(action, "opened") != 0 && strcmp(action, "synchronize") != 0 && strcmp(action, "reopened") != 0)) {
			if (out_reason) snprintf(out_reason, reason_cap, "ignoring pull_request action");
			return 0;
		}
		const char *head = strstr(body, "\"head\"");
		const char *head_repo = head ? strstr(head, "\"repo\"") : NULL;
		char head_full[256] = "";
		if (!head_repo || !json_get_str_in(head_repo, "full_name", head_full, sizeof(head_full)) ||
		    strcasecmp(head_full, repo->full_name) != 0) {
			if (out_reason) snprintf(out_reason, reason_cap, "untrusted fork pull_request rejected");
			return -403;
		}
		char ref[256] = "";
		char sha[64] = "";
		(void)json_get_str_in(head, "ref", ref, sizeof(ref));
		if (!json_get_str_in(head, "sha", sha, sizeof(sha)) || !is_valid_sha40(sha)) {
			if (out_reason) snprintf(out_reason, reason_cap, "invalid PR sha");
			return 0;
		}
		if (out_branch) snprintf(out_branch, branch_cap, "%s", ref[0] ? ref : repo->default_branch);
		if (out_sha) snprintf(out_sha, sha_cap, "%s", sha);
		return 2;
	}

	if (out_reason) snprintf(out_reason, reason_cap, "event '%s' ignored", event);
	return 0;
}

// --- Filesystem & executable probing ---

static int file_exists(const char *p) {
	struct stat st;
	return p && stat(p, &st) == 0;
}

// Mark a path as recently used, so the pruner treats it as young and leaves it alone.
static void touch_path(const char *p) {
	if (!p || !p[0]) return;
	struct utimbuf tb;
	tb.actime = tb.modtime = time(NULL);
	(void)utime(p, &tb);
}

static int find_in_path(const char *name, char *out, size_t cap) {
	const char *path_env = getenv("PATH");
	if (!path_env) path_env = "/usr/local/bin:/usr/bin:/bin";
	const char *p = path_env;
	while (*p) {
		const char *colon = strchr(p, ':');
		size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
		if (dlen > 0 && dlen + strlen(name) + 2 < cap && dlen + strlen(name) + 2 < 1024) {
			char cand[1024];
			snprintf(cand, sizeof(cand), "%.*s/%s", (int)dlen, p, name);
			if (access(cand, X_OK) == 0) {
				snprintf(out, cap, "%s", cand);
				return 1;
			}
		}
		if (!colon) break;
		p = colon + 1;
	}
	return 0;
}

static void mkdir_p(const char *dir) {
	char tmp[1024];
	snprintf(tmp, sizeof(tmp), "%.*s", (int)(sizeof(tmp) - 1), dir);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	(void)mkdir(tmp, 0755);
}

// Bounded parallelism for CI builds and tests so concurrent runs cannot spawn an
// unbounded LTO/compiler storm on a shared host.
#define HW_CI_DEFAULT_MAX_JOBS 8
#define HW_CI_HARD_MAX_JOBS    16
#define HW_CI_MIN_JOBS         1

// Disable the virtual address-space ceiling by default because ASan (16 TB shadow),
// WebAssembly.Memory cages, and V8/Vite 8 reserve large virtual ranges even at low RSS.
// Operators can still set HW_CI_SANDBOX_AS_LIMIT_MB to a positive MB limit when needed.
#define HW_CI_SANDBOX_AS_LIMIT_MB 0

// Minimum free disk space (MB) required on the CI work root and cache filesystem before
// starting steps. Operators can override with the HW_CI_MIN_FREE_MB environment variable.
#define HW_CI_MIN_FREE_MB 2048UL

// Default age threshold (minutes) before stale work directories under the work root are
// pruned ahead of the pre-build free-space floor check. Overridable via HW_CI_WORK_TTL_MIN.
#define HW_CI_DEFAULT_WORK_TTL_MIN 30UL

// Default max retained completed work directories under the work root (newest-first LRU).
// Overridable via HW_CI_WORK_MAX_KEEP; 0 removes completed work dirs immediately on run end.
#define HW_CI_DEFAULT_WORK_MAX_KEEP 4UL
#define HW_CI_MAX_WORK_MAX_KEEP     256UL

// Age threshold (seconds) before orphaned out/ and wine/ run directories are pruned.
#define HW_CI_OUT_GRACE_S 3600

static const char *ci_tmp_root(void) {
	const char *env = getenv("HW_CI_TMP_ROOT");
	if (env && env[0] == '/') return env;
	return HW_CI_DEFAULT_TMP_ROOT;
}

static void ci_work_dir(char *buf, size_t cap) {
	snprintf(buf, cap, "%s/work", ci_tmp_root());
}

static void ci_out_root(char *buf, size_t cap) {
	snprintf(buf, cap, "%s/out", ci_tmp_root());
}

static void ci_wine_root(char *buf, size_t cap) {
	snprintf(buf, cap, "%s/wine", ci_tmp_root());
}

static unsigned long ci_min_free_mb(void) {
	const char *v = getenv("HW_CI_MIN_FREE_MB");
	if (!v || v[0] < '0' || v[0] > '9') return HW_CI_MIN_FREE_MB;
	char *end = NULL;
	unsigned long val = strtoul(v, &end, 10);
	if (end == v || (end && *end != '\0')) return HW_CI_MIN_FREE_MB;
	return val;
}

unsigned long hw_ci_work_ttl_sec(void) {
	const char *v = getenv("HW_CI_WORK_TTL_MIN");
	if (!v || v[0] < '0' || v[0] > '9') return HW_CI_DEFAULT_WORK_TTL_MIN * 60UL;
	char *end = NULL;
	unsigned long mins = strtoul(v, &end, 10);
	if (end == v || (end && *end != '\0')) return HW_CI_DEFAULT_WORK_TTL_MIN * 60UL;
	if (mins > 525600UL) mins = 525600UL;
	return mins * 60UL;
}

size_t hw_ci_work_max_keep(void) {
	const char *v = getenv("HW_CI_WORK_MAX_KEEP");
	if (!v || v[0] < '0' || v[0] > '9') return (size_t)HW_CI_DEFAULT_WORK_MAX_KEEP;
	char *end = NULL;
	unsigned long val = strtoul(v, &end, 10);
	if (end == v || (end && *end != '\0')) return (size_t)HW_CI_DEFAULT_WORK_MAX_KEEP;
	if (val > HW_CI_MAX_WORK_MAX_KEEP) val = HW_CI_MAX_WORK_MAX_KEEP;
	return (size_t)val;
}

static int ci_check_free_space_mb_ex(const char *path, unsigned long min_mb, unsigned long long unfreed_bytes,
                                     int show_unfreed, char *err_buf, size_t err_cap) {
	if (min_mb == 0 || !path || !path[0]) return 0;
	struct statvfs sv;
	if (statvfs(path, &sv) != 0) return 0;
	unsigned long long free_bytes = (unsigned long long)sv.f_bavail * (unsigned long long)sv.f_frsize;
	unsigned long free_mb = (unsigned long)(free_bytes / (1024ULL * 1024ULL));
	if (free_mb < min_mb) {
		if (err_buf && err_cap > 0) {
			if (show_unfreed) {
				snprintf(err_buf, err_cap,
				         "[holywisp-ci] ERROR: insufficient free disk space on %s: %lu MB free, need at least %lu MB "
				         "before build (reclaimable bytes not freed: %llu)\n",
				         path, free_mb, min_mb, unfreed_bytes);
			} else {
				snprintf(err_buf, err_cap,
				         "[holywisp-ci] ERROR: insufficient free disk space on %s: %lu MB free, need at least %lu MB "
				         "before build\n",
				         path, free_mb, min_mb);
			}
		}
		return -1;
	}
	return 0;
}

static int ci_check_free_space_mb(const char *path, unsigned long min_mb, char *err_buf, size_t err_cap) {
	return ci_check_free_space_mb_ex(path, min_mb, 0, 0, err_buf, err_cap);
}

// Return 1 when `haystack` equals `needle` or starts with `needle/` (exact path prefix).
static int ci_path_matches_prefix(const char *haystack, const char *needle, size_t nlen) {
	if (!haystack || !needle || nlen == 0) return 0;
	if (strncmp(haystack, needle, nlen) != 0) return 0;
	char next = haystack[nlen];
	return next == '\0' || next == '/';
}

// Return 1 when `dir_path` contains a `.hw-ci-lease*` file whose recorded PID is alive.
static int ci_dir_has_live_lease(const char *dir_path) {
	if (!dir_path || !dir_path[0]) return 0;
	size_t dlen = strlen(dir_path);
	DIR *d = opendir(dir_path);
	if (!d) return 0;
	int alive = 0;
	struct dirent *de;
	while (!alive && (de = readdir(d)) != NULL) {
		if (strncmp(de->d_name, ".hw-ci-lease", 12) != 0) continue;
		size_t nlen = strlen(de->d_name);
		if (dlen + 1 + nlen >= 1024) continue;
		char lpath[1024];
		memcpy(lpath, dir_path, dlen);
		lpath[dlen] = '/';
		memcpy(lpath + dlen + 1, de->d_name, nlen + 1);
		int fd = open(lpath, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		char line[128];
		ssize_t nr;
		do {
			nr = read(fd, line, sizeof(line) - 1);
		} while (nr < 0 && errno == EINTR);
		close(fd);
		if (nr > 0) {
			line[nr] = '\0';
			char *end = NULL;
			long pid = strtol(line, &end, 10);
			if (end != line && pid > 0) {
				if (kill((pid_t)pid, 0) == 0 || errno == EPERM) alive = 1;
			}
		}
	}
	closedir(d);
	return alive;
}

int hw_ci_touch_dir_lease(const char *dir, const char *run_id) {
	if (!dir || !dir[0] || !run_id || !run_id[0]) return -1;
	struct stat st;
	if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
	char lpath[1024];
	int n = snprintf(lpath, sizeof(lpath), "%s/.hw-ci-lease.%ld.%s", dir, (long)getpid(), run_id);
	if (n < 0 || (size_t)n >= sizeof(lpath)) return -1;
	int fd = open(lpath, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) return -1;
	char buf[160];
	int blen = snprintf(buf, sizeof(buf), "%ld %s\n", (long)getpid(), run_id);
	if (blen > 0) {
		ssize_t wr = write(fd, buf, (size_t)blen);
		(void)wr;
	}
	close(fd);
	(void)utime(dir, NULL);
	return 0;
}

void hw_ci_release_dir_lease(const char *dir, const char *run_id) {
	if (!dir || !dir[0] || !run_id || !run_id[0]) return;
	char lpath[1024];
	if (snprintf(lpath, sizeof(lpath), "%s/.hw-ci-lease.%ld.%s", dir, (long)getpid(), run_id) < (int)sizeof(lpath)) {
		(void)unlink(lpath);
	}
	(void)utime(dir, NULL);
}

// Return 1 when any live process on the host references `dir_path` as its cwd, holds an
// open file descriptor under `dir_path`, or names `dir_path` in its argv (such as a
// bubblewrap --bind or --chdir target).
static int ci_dir_in_use_by_process(const char *dir_path) {
	if (!dir_path || !dir_path[0]) return 0;
#ifdef __linux__
	size_t dlen = strlen(dir_path);
	while (dlen > 1 && dir_path[dlen - 1] == '/') dlen--;
	if (dlen >= 1024) return 0;
	char norm[1024];
	memcpy(norm, dir_path, dlen);
	norm[dlen] = '\0';

	DIR *proc = opendir("/proc");
	if (!proc) return 0;
	pid_t self_pid = getpid();
	int in_use = 0;
	struct dirent *de;
	while (!in_use && (de = readdir(proc)) != NULL) {
		if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
		char *end = NULL;
		long pid = strtol(de->d_name, &end, 10);
		if (!end || *end != '\0' || pid <= 0 || (pid_t)pid == self_pid) continue;

		char ppath[128];
		char link_buf[1024];
		snprintf(ppath, sizeof(ppath), "/proc/%ld/cwd", pid);
		ssize_t llen = readlink(ppath, link_buf, sizeof(link_buf) - 1);
		if (llen > 0) {
			link_buf[llen] = '\0';
			if (ci_path_matches_prefix(link_buf, norm, dlen)) {
				in_use = 1;
				break;
			}
		}

		snprintf(ppath, sizeof(ppath), "/proc/%ld/fd", pid);
		DIR *fdd = opendir(ppath);
		if (fdd) {
			struct dirent *fde;
			while (!in_use && (fde = readdir(fdd)) != NULL) {
				if (fde->d_name[0] == '.') continue;
				char fdpath[256];
				if (snprintf(fdpath, sizeof(fdpath), "/proc/%ld/fd/%s", pid, fde->d_name) >= (int)sizeof(fdpath))
					continue;
				ssize_t flen = readlink(fdpath, link_buf, sizeof(link_buf) - 1);
				if (flen > 0) {
					link_buf[flen] = '\0';
					if (ci_path_matches_prefix(link_buf, norm, dlen)) {
						in_use = 1;
						break;
					}
				}
			}
			closedir(fdd);
			if (in_use) break;
		}

		snprintf(ppath, sizeof(ppath), "/proc/%ld/cmdline", pid);
		int fd = open(ppath, O_RDONLY);
		if (fd < 0) continue;
		char cmd[8192];
		ssize_t n = read(fd, cmd, sizeof(cmd) - 1);
		close(fd);
		if (n <= 0) continue;
		cmd[n] = '\0';
		ssize_t pos = 0;
		while (pos < n) {
			const char *arg = cmd + pos;
			size_t alen = strlen(arg);
			if (alen >= dlen) {
				const char *hit = strstr(arg, norm);
				while (hit) {
					char after = hit[dlen];
					if (after == '\0' || after == '/' || after == ' ' || after == '\'' || after == '"' ||
					    after == ':') {
						in_use = 1;
						break;
					}
					hit = strstr(hit + 1, norm);
				}
				if (in_use) break;
			}
			pos += (ssize_t)alen + 1;
		}
	}
	closedir(proc);
	return in_use;
#else
	(void)dir_path;
	return 0;
#endif
}

static int parse_positive_jobs_env(const char *name) {
	const char *v = getenv(name);
	if (!v || !v[0]) return 0;
	char *end = NULL;
	long val = strtol(v, &end, 10);
	if (end == v || (end && *end != '\0') || val <= 0) return 0;
	if (val > HW_CI_HARD_MAX_JOBS) val = HW_CI_HARD_MAX_JOBS;
	return (int)val;
}

// The parallelism for one step. The env override wins so an operator can lower it
// without a rebuild; otherwise min(nproc, 8) keeps a build from starting one
// compiler per core. `max_jobs` is the repo's own ceiling from .holywisp-ci.json
// ("runner": { "maxJobs": N }); it may lower the number further, never raise it.
static int ci_resolve_jobs(int max_jobs) {
	int j = parse_positive_jobs_env("CTEST_PARALLEL_LEVEL");
	if (j > 0) return j;
	j = parse_positive_jobs_env("HOLYWISP_BUILD_JOBS");
	if (j > 0) return j;
	long nproc = sysconf(_SC_NPROCESSORS_ONLN);
	if (nproc < HW_CI_MIN_JOBS) nproc = 4;
	if (nproc > HW_CI_DEFAULT_MAX_JOBS) nproc = HW_CI_DEFAULT_MAX_JOBS;
	if (max_jobs > 0 && max_jobs < nproc) nproc = max_jobs;
	return (int)nproc;
}

int hw_ci_resolve_jobs(void) {
	return ci_resolve_jobs(0);
}

int hw_ci_resolve_lto_jobs(void) {
	return hw_ci_resolve_jobs();
}

// Sum regular-file byte sizes under `path` without following symlinks.
static unsigned long long ci_dir_bytes(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return 0;
	if (S_ISREG(st.st_mode)) return st.st_size > 0 ? (unsigned long long)st.st_size : 0;
	if (!S_ISDIR(st.st_mode)) return 0;
	DIR *d = opendir(path);
	if (!d) return 0;
	unsigned long long total = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
		char child[1024];
		if (snprintf(child, sizeof(child), "%s/%s", path, de->d_name) >= (int)sizeof(child)) continue;
		total += ci_dir_bytes(child);
	}
	closedir(d);
	return total;
}

// Run `git -C <dir_path> <args...>` directly via fork/execvp and capture stdout.
static int ci_run_git_capture(const char *dir_path, const char *const *args, char *out, size_t out_cap, int *out_rc) {
	int pfd[2] = {-1, -1};
	if (pipe(pfd) != 0) return -1;
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return -1;
	}
	if (pid == 0) {
		close(pfd[0]);
		(void)dup2(pfd[1], STDOUT_FILENO);
		close(pfd[1]);
		int devnull = open("/dev/null", O_WRONLY);
		if (devnull >= 0) {
			(void)dup2(devnull, STDERR_FILENO);
			close(devnull);
		}
		char *argv[16];
		size_t n = 0;
		argv[n++] = (char *)"git";
		argv[n++] = (char *)"-C";
		argv[n++] = (char *)dir_path;
		for (size_t i = 0; args[i] && n + 1 < 16; i++) {
			argv[n++] = (char *)args[i];
		}
		argv[n] = NULL;
		execvp("git", argv);
		_exit(127);
	}
	close(pfd[1]);
	size_t used = 0;
	char tmp[512];
	for (;;) {
		ssize_t r = read(pfd[0], tmp, sizeof(tmp));
		if (r < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (r == 0) break;
		if (out && out_cap > 1 && used < out_cap - 1) {
			size_t take = (size_t)r;
			if (take > out_cap - 1 - used) take = out_cap - 1 - used;
			memcpy(out + used, tmp, take);
			used += take;
		}
	}
	if (out && out_cap > 0) out[used] = '\0';
	close(pfd[0]);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0) {
		if (errno != EINTR) return -1;
	}
	if (out_rc) *out_rc = WIFEXITED(st) ? WEXITSTATUS(st) : 128;
	return 0;
}

static int ci_has_non_ws(const char *s) {
	if (!s) return 0;
	for (; *s; s++) {
		if (*s != ' ' && *s != '\t' && *s != '\r' && *s != '\n') return 1;
	}
	return 0;
}

// Return 1 when `dir_path` is a git worktree/repo with uncommitted changes or commits
// not present on any configured remote; return 0 when it is not a git dir or is clean and pushed.
static int ci_git_worktree_has_unpushed_work(const char *dir_path) {
	if (!dir_path || !dir_path[0]) return 0;
	char git_path[1024];
	if (snprintf(git_path, sizeof(git_path), "%s/.git", dir_path) >= (int)sizeof(git_path)) return 1;
	struct stat st;
	if (lstat(git_path, &st) != 0) return 0;

	char buf[4096];
	int rc = 0;
	const char *status_args[] = {"status", "--porcelain", "--untracked-files=normal", NULL};
	if (ci_run_git_capture(dir_path, status_args, buf, sizeof(buf), &rc) != 0 || rc != 0) return 1;
	char *p = buf;
	while (*p) {
		char *nl = strchr(p, '\n');
		if (nl) *nl = '\0';
		if (p[0] != '\0') {
			// Ignore untracked CI lease files (dead leases must not block reclamation).
			if (strncmp(p, "?? .hw-ci-lease", 15) != 0) return 1;
		}
		if (!nl) break;
		p = nl + 1;
	}

	const char *remote_args[] = {"remote", NULL};
	if (ci_run_git_capture(dir_path, remote_args, buf, sizeof(buf), &rc) != 0 || rc != 0) return 1;
	if (!ci_has_non_ws(buf)) return 1;

	const char *contains_args[] = {"branch", "-r", "--contains", "HEAD", NULL};
	if (ci_run_git_capture(dir_path, contains_args, buf, sizeof(buf), &rc) != 0 || rc != 0) return 1;
	if (!ci_has_non_ws(buf)) return 1;
	return 0;
}

// Remove a file or a directory tree. Returns 0 when the path is gone afterwards.
static int ci_rm_rf(const char *path) {
	struct stat st;
	if (lstat(path, &st) != 0) return 0;
	if (S_ISDIR(st.st_mode)) {
		DIR *d = opendir(path);
		if (d) {
			struct dirent *de;
			while ((de = readdir(d)) != NULL) {
				if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
				char child[1024];
				snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
				(void)ci_rm_rf(child);
			}
			closedir(d);
		}
		return rmdir(path);
	}
	return unlink(path);
}

// A run's worktree is worth keeping briefly for warm reuse on repeated commits, but on
// tmpfs-backed hosts keeping unbounded trees exhausts RAM and swap. Enforce both the TTL
// and the newest-first LRU cap (HW_CI_WORK_MAX_KEEP, default 4; 0 deletes on completion).
#define HW_CI_WORKTREE_PRUNE_S 300

typedef struct ci_work_entry {
	char path[1024];
	char id[128];
	time_t mtime;
} ci_work_entry;

static int cmp_work_entry_newest_first(const void *a, const void *b) {
	const ci_work_entry *ea = a;
	const ci_work_entry *eb = b;
	if (eb->mtime > ea->mtime) return 1;
	if (eb->mtime < ea->mtime) return -1;
	return strcmp(ea->id, eb->id);
}

static int cmp_work_entry_oldest_first(const void *a, const void *b) {
	const ci_work_entry *ea = a;
	const ci_work_entry *eb = b;
	if (ea->mtime < eb->mtime) return -1;
	if (ea->mtime > eb->mtime) return 1;
	return strcmp(ea->id, eb->id);
}

static int ci_name_is_live(const char *name, const char *const *live_ids, size_t n_live) {
	for (size_t k = 0; k < n_live; k++) {
		if (live_ids[k] && strcmp(name, live_ids[k]) == 0) return 1;
	}
	return 0;
}

static ci_work_entry *ci_scan_work_entries(const char *work_dir, size_t *out_n) {
	*out_n = 0;
	DIR *d = opendir(work_dir);
	if (!d) return NULL;
	ci_work_entry *entries = NULL;
	size_t n = 0, cap = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.') continue;
		char path[1024];
		if (snprintf(path, sizeof(path), "%s/%s", work_dir, de->d_name) >= (int)sizeof(path)) continue;
		struct stat st;
		if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
		if (n == cap) {
			size_t new_cap = cap ? cap * 2 : 32;
			ci_work_entry *tmp = realloc(entries, new_cap * sizeof(*tmp));
			if (!tmp) break;
			entries = tmp;
			cap = new_cap;
		}
		entries[n].mtime = st.st_mtime;
		snprintf(entries[n].id, sizeof(entries[n].id), "%.127s", de->d_name);
		snprintf(entries[n].path, sizeof(entries[n].path), "%s", path);
		n++;
	}
	closedir(d);
	*out_n = n;
	return entries;
}

size_t hw_ci_prune_work_dirs(const char *work_dir, const char *const *live_names, size_t n_live, unsigned long ttl_sec,
                             size_t max_keep) {
	if (!work_dir || !work_dir[0]) return 0;
	size_t n = 0;
	ci_work_entry *entries = ci_scan_work_entries(work_dir, &n);
	if (!entries || n == 0) {
		free(entries);
		return 0;
	}
	qsort(entries, n, sizeof(*entries), cmp_work_entry_newest_first);
	time_t now = time(NULL);
	size_t kept = 0;
	size_t removed = 0;
	for (size_t i = 0; i < n; i++) {
		if (ci_name_is_live(entries[i].id, live_names, n_live)) continue;
		if (ci_dir_has_live_lease(entries[i].path)) continue;
		if (ci_dir_in_use_by_process(entries[i].path)) continue;
		int expired = (ttl_sec == 0) || (now - entries[i].mtime >= (time_t)ttl_sec);
		int over_cap = (kept >= max_keep);
		if (!expired && !over_cap) {
			kept++;
			continue;
		}
		if (ci_git_worktree_has_unpushed_work(entries[i].path)) {
			kept++;
			continue;
		}
		if (ci_rm_rf(entries[i].path) == 0)
			removed++;
		else
			kept++;
	}
	free(entries);
	return removed;
}

// Remove the worktrees under `work_dir` that are neither in flight nor within the
// configured TTL and newest-first LRU cap. Returns the number of removed directories.
static size_t ci_prune_worktrees(const char *work_dir, const char *const *live_ids, size_t n_live) {
	return hw_ci_prune_work_dirs(work_dir, live_ids, n_live, hw_ci_work_ttl_sec(), hw_ci_work_max_keep());
}

// Remove non-live run directories under `dir` older than `grace_s`, skipping any
// directory with a live lease, currently bound/opened by a live process, or holding
// uncommitted/unpushed git work.
static size_t ci_prune_dir_stale(const char *dir, const char *const *live_ids, size_t n_live, time_t grace_s) {
	DIR *d = opendir(dir);
	if (!d) return 0;
	time_t now = time(NULL);
	size_t removed = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.') continue;
		char path[1024];
		if (snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >= (int)sizeof(path)) continue;
		struct stat st;
		if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
		if (ci_name_is_live(de->d_name, live_ids, n_live)) continue;
		if (ci_dir_has_live_lease(path)) continue;
		if (grace_s > 0 && now - st.st_mtime < grace_s) continue;
		if (ci_dir_in_use_by_process(path)) continue;
		if (ci_git_worktree_has_unpushed_work(path)) continue;
		if (ci_rm_rf(path) == 0) removed++;
	}
	closedir(d);
	return removed;
}

// Reclaim oldest non-live, unleased, unused, clean work directories under `work_dir`
// regardless of TTL until free space reaches `min_mb` or no eligible candidates remain.
static size_t ci_prune_work_dirs_for_space(const char *work_dir, const char *const *live_ids, size_t n_live,
                                           unsigned long min_mb) {
	size_t n = 0;
	ci_work_entry *entries = ci_scan_work_entries(work_dir, &n);
	if (!entries || n == 0) {
		free(entries);
		return 0;
	}
	// Oldest first so the least recently used warm worktrees are reclaimed first.
	qsort(entries, n, sizeof(*entries), cmp_work_entry_oldest_first);

	size_t removed = 0;
	for (size_t i = 0; i < n; i++) {
		if (ci_check_free_space_mb(work_dir, min_mb, NULL, 0) == 0) break;
		if (ci_name_is_live(entries[i].id, live_ids, n_live)) continue;
		if (ci_dir_has_live_lease(entries[i].path)) continue;
		if (ci_dir_in_use_by_process(entries[i].path)) continue;
		if (ci_git_worktree_has_unpushed_work(entries[i].path)) continue;
		if (ci_rm_rf(entries[i].path) == 0) removed++;
	}
	free(entries);
	return removed;
}

static unsigned long long ci_unreclaimed_work_bytes(const char *work_dir, const char *const *live_ids, size_t n_live) {
	DIR *d = opendir(work_dir);
	if (!d) return 0;
	unsigned long long total = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.') continue;
		int live = 0;
		for (size_t k = 0; k < n_live; k++) {
			if (live_ids[k] && strcmp(de->d_name, live_ids[k]) == 0) {
				live = 1;
				break;
			}
		}
		if (live) continue;
		char path[1024];
		if (snprintf(path, sizeof(path), "%s/%s", work_dir, de->d_name) >= (int)sizeof(path)) continue;
		struct stat st;
		if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
		total += ci_dir_bytes(path);
	}
	closedir(d);
	return total;
}

size_t hw_ci_prune_stale_work_dirs(const char *work_dir, const char *const *live_names, size_t n_live,
                                   unsigned long ttl_sec) {
	if (!work_dir || !work_dir[0]) return 0;
	return ci_prune_dir_stale(work_dir, live_names, n_live, (time_t)ttl_sec);
}

int hw_ci_preflight_disk_space(const char *work_dir, const char *cache_dir, const char *ccache_dir,
                               const char *const *live_names, size_t n_live, unsigned long min_mb,
                               unsigned long ttl_sec, size_t *out_pruned, char *err_buf, size_t err_cap) {
	size_t pruned = hw_ci_prune_stale_work_dirs(work_dir, live_names, n_live, ttl_sec);

	if (work_dir && work_dir[0]) {
		if (ci_check_free_space_mb(work_dir, min_mb, NULL, 0) != 0) {
			pruned += ci_prune_work_dirs_for_space(work_dir, live_names, n_live, min_mb);
		}
		if (out_pruned) *out_pruned = pruned;
		if (ci_check_free_space_mb(work_dir, min_mb, NULL, 0) != 0) {
			unsigned long long unfreed = ci_unreclaimed_work_bytes(work_dir, live_names, n_live);
			return ci_check_free_space_mb_ex(work_dir, min_mb, unfreed, 1, err_buf, err_cap);
		}
	} else if (out_pruned) {
		*out_pruned = pruned;
	}

	struct stat work_st, cache_st, ccache_st;
	int has_work_st = (work_dir && work_dir[0] && stat(work_dir, &work_st) == 0);
	int has_cache_st = (cache_dir && cache_dir[0] && stat(cache_dir, &cache_st) == 0);
	if (has_cache_st && (!has_work_st || cache_st.st_dev != work_st.st_dev)) {
		if (ci_check_free_space_mb(cache_dir, min_mb, err_buf, err_cap) != 0) return -1;
	}
	if (ccache_dir && ccache_dir[0] && stat(ccache_dir, &ccache_st) == 0) {
		int same_as_work = (has_work_st && ccache_st.st_dev == work_st.st_dev);
		int same_as_cache = (has_cache_st && ccache_st.st_dev == cache_st.st_dev);
		if (!same_as_work && !same_as_cache) {
			if (ci_check_free_space_mb(ccache_dir, min_mb, err_buf, err_cap) != 0) return -1;
		}
	}
	return 0;
}

int hw_ci_prepare_wine_runtime_dir(const char *work_dir, const char *run_id, char *out_dir, size_t out_cap,
                                   char *err_buf, size_t err_cap) {
	if (!work_dir || !work_dir[0] || !run_id || !run_id[0] || !out_dir || out_cap == 0) {
		if (err_buf && err_cap > 0) {
			snprintf(err_buf, err_cap, "[wine] ERROR: invalid arguments for XDG_RUNTIME_DIR setup\n");
		}
		return -1;
	}
	mkdir_p(work_dir);
	int n = snprintf(out_dir, out_cap, "%s/xdg-%s", work_dir, run_id);
	if (n < 0 || (size_t)n >= out_cap) {
		if (err_buf && err_cap > 0) {
			snprintf(err_buf, err_cap, "[wine] ERROR: XDG_RUNTIME_DIR path too long under %s\n", work_dir);
		}
		return -1;
	}
	if (mkdir(out_dir, 0700) != 0 && errno != EEXIST) {
		int e = errno;
		if (err_buf && err_cap > 0) {
			snprintf(err_buf, err_cap, "[wine] ERROR: failed to create XDG_RUNTIME_DIR %s: %s\n", out_dir, strerror(e));
		}
		return -1;
	}
	struct stat st;
	if (stat(out_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
		int e = errno ? errno : ENOTDIR;
		if (err_buf && err_cap > 0) {
			snprintf(err_buf, err_cap, "[wine] ERROR: XDG_RUNTIME_DIR %s is not a directory: %s\n", out_dir,
			         strerror(e));
		}
		return -1;
	}
	if (chmod(out_dir, 0700) != 0) {
		int e = errno;
		if (err_buf && err_cap > 0) {
			snprintf(err_buf, err_cap, "[wine] ERROR: failed to chmod 0700 XDG_RUNTIME_DIR %s: %s\n", out_dir,
			         strerror(e));
		}
		return -1;
	}
	return 0;
}

// Prune now, with the run ids that are still in flight taken from the run store.
static void ci_prune_worktrees_now(void);

static int probe_bwrap(void) {
	if (g_bwrap_cached >= 0) return g_bwrap_cached;
	if (access("/usr/bin/bwrap", X_OK) != 0) {
		g_bwrap_cached = 0;
		return 0;
	}
	pid_t pid = fork();
	if (pid < 0) return 0;
	if (pid == 0) {
		int dn = open("/dev/null", O_WRONLY);
		if (dn >= 0) {
			dup2(dn, STDOUT_FILENO);
			dup2(dn, STDERR_FILENO);
			close(dn);
		}
		const char *argv[] = {
		    "/usr/bin/bwrap", "--ro-bind",         "/",  "/",         "--dev", "/dev", "--proc", "/proc",
		    "--unshare-pid",  "--die-with-parent", "--", "/bin/true", NULL};
		execv("/usr/bin/bwrap", (char *const *)(uintptr_t)argv);
		_exit(127);
	}
	int st = 0;
	if (waitpid(pid, &st, 0) < 0) {
		g_bwrap_cached = 0;
		return 0;
	}
	g_bwrap_cached = (WIFEXITED(st) && WEXITSTATUS(st) == 0) ? 1 : 0;
	return g_bwrap_cached;
}

static pthread_mutex_t g_s22_probe_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_s22_probe_valid = 0;
static int g_s22_probe_ok = 0;
static char g_s22_probe_serial[128] = "";
static char g_s22_probe_adb[256] = "";
static char g_s22_probe_want[128] = "";
static struct timespec g_s22_probe_ts;

#define HW_CI_ADB_PROBE_TTL_SEC    15
#define HW_CI_ADB_PROBE_TIMEOUT_MS 1500

static int ci_parse_adb_device_output(const char *buf, const char *want_serial, char *out_serial, size_t out_cap) {
	if (out_serial && out_cap > 0) out_serial[0] = '\0';
	if (!buf || !buf[0]) return 0;
	const char *p = buf;
	while (*p) {
		const char *eol = strchr(p, '\n');
		size_t llen = eol ? (size_t)(eol - p) : strlen(p);
		while (llen > 0 && (p[llen - 1] == '\r' || p[llen - 1] == ' ' || p[llen - 1] == '\t')) llen--;
		const char *s = p;
		while ((size_t)(s - p) < llen && (*s == ' ' || *s == '\t')) s++;
		size_t rem = llen - (size_t)(s - p);
		if (rem > 0 && strncmp(s, "List of devices", 15) != 0 && *s != '*') {
			const char *ser_start = s;
			while ((size_t)(s - p) < llen && *s != ' ' && *s != '\t') s++;
			size_t ser_len = (size_t)(s - ser_start);
			while ((size_t)(s - p) < llen && (*s == ' ' || *s == '\t')) s++;
			const char *st_start = s;
			while ((size_t)(s - p) < llen && *s != ' ' && *s != '\t') s++;
			size_t st_len = (size_t)(s - st_start);
			if (ser_len > 0 && st_len == 6 && strncmp(st_start, "device", 6) == 0) {
				if (!want_serial || !want_serial[0] ||
				    (strlen(want_serial) == ser_len && strncmp(ser_start, want_serial, ser_len) == 0)) {
					if (out_serial && out_cap > 0) {
						size_t c = ser_len < out_cap - 1 ? ser_len : out_cap - 1;
						memcpy(out_serial, ser_start, c);
						out_serial[c] = '\0';
					}
					return 1;
				}
			}
		}
		if (!eol) break;
		p = eol + 1;
	}
	return 0;
}

static int ci_probe_adb_device(char *serial_out, size_t serial_cap) {
	if (serial_out && serial_cap > 0) serial_out[0] = '\0';
	const char *dis = getenv("HW_CI_S22_DISABLE");
	if (dis && strcmp(dis, "1") == 0) return 0;

	char adb_bin[256] = "";
	if (!find_in_path("adb", adb_bin, sizeof(adb_bin))) return 0;

	const char *want = getenv("HW_S22_SERIAL");
	if (!want || !want[0]) want = getenv("HW_CI_S22_SERIAL");
	if (!want) want = "";

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	pthread_mutex_lock(&g_s22_probe_mu);
	if (g_s22_probe_valid && strcmp(g_s22_probe_adb, adb_bin) == 0 && strcmp(g_s22_probe_want, want) == 0 &&
	    (now.tv_sec - g_s22_probe_ts.tv_sec) < HW_CI_ADB_PROBE_TTL_SEC) {
		int ok = g_s22_probe_ok;
		if (ok && serial_out && serial_cap > 0) snprintf(serial_out, serial_cap, "%s", g_s22_probe_serial);
		pthread_mutex_unlock(&g_s22_probe_mu);
		return ok;
	}
	pthread_mutex_unlock(&g_s22_probe_mu);

	int ok = 0;
	char found_serial[128] = "";
	int pfd[2];
	if (pipe(pfd) == 0) {
		pid_t pid = fork();
		if (pid == 0) {
			(void)setpgid(0, 0);
			int dn_r = open("/dev/null", O_RDONLY);
			int dn_w = open("/dev/null", O_WRONLY);
			if (dn_r >= 0) {
				dup2(dn_r, STDIN_FILENO);
				if (dn_r > 2) close(dn_r);
			}
			dup2(pfd[1], STDOUT_FILENO);
			if (dn_w >= 0) {
				dup2(dn_w, STDERR_FILENO);
				if (dn_w > 2) close(dn_w);
			}
			close(pfd[0]);
			close(pfd[1]);
			const char *argv[] = {adb_bin, "devices", NULL};
			extern char **environ;
			execve(adb_bin, (char *const *)(uintptr_t)argv, environ);
			_exit(127);
		} else if (pid > 0) {
			(void)setpgid(pid, pid);
			close(pfd[1]);
			int fl = fcntl(pfd[0], F_GETFL, 0);
			if (fl >= 0) (void)fcntl(pfd[0], F_SETFL, fl | O_NONBLOCK);
			char out[4096];
			size_t used = 0;
			out[0] = '\0';
			struct timespec t0;
			clock_gettime(CLOCK_MONOTONIC, &t0);
			int child_done = 0;
			int st = 0;
			while (used + 1 < sizeof(out)) {
				struct timespec cur;
				clock_gettime(CLOCK_MONOTONIC, &cur);
				long elapsed_ms = (cur.tv_sec - t0.tv_sec) * 1000L + (cur.tv_nsec - t0.tv_nsec) / 1000000L;
				int remain_ms = HW_CI_ADB_PROBE_TIMEOUT_MS - (int)elapsed_ms;
				if (remain_ms <= 0) break;
				if (remain_ms > 100) remain_ms = 100;
				struct pollfd pf = {.fd = pfd[0], .events = POLLIN};
				int pr = poll(&pf, 1, remain_ms);
				if (pr > 0) {
					ssize_t n = read(pfd[0], out + used, sizeof(out) - 1 - used);
					if (n > 0) {
						used += (size_t)n;
						out[used] = '\0';
						if (ci_parse_adb_device_output(out, want, found_serial, sizeof(found_serial))) {
							ok = 1;
							break;
						}
					} else if (n == 0) {
						break;
					} else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
						break;
					}
				}
				if (!child_done && waitpid(pid, &st, WNOHANG) == pid) {
					child_done = 1;
					// Drain any final buffered bytes without blocking.
					for (;;) {
						if (used + 1 >= sizeof(out)) break;
						ssize_t n = read(pfd[0], out + used, sizeof(out) - 1 - used);
						if (n > 0) {
							used += (size_t)n;
							out[used] = '\0';
						} else {
							break;
						}
					}
					break;
				}
			}
			close(pfd[0]);
			if (!child_done) {
				(void)kill(-pid, SIGKILL);
				for (int i = 0; i < 20; i++) {
					if (waitpid(pid, &st, WNOHANG) == pid) {
						child_done = 1;
						break;
					}
					usleep(10000);
				}
			}
			if (!ok && (!child_done || (WIFEXITED(st) && WEXITSTATUS(st) == 0))) {
				ok = ci_parse_adb_device_output(out, want, found_serial, sizeof(found_serial));
			}
		} else {
			close(pfd[0]);
			close(pfd[1]);
		}
	}

	clock_gettime(CLOCK_MONOTONIC, &now);
	pthread_mutex_lock(&g_s22_probe_mu);
	g_s22_probe_valid = 1;
	g_s22_probe_ok = ok;
	g_s22_probe_ts = now;
	snprintf(g_s22_probe_adb, sizeof(g_s22_probe_adb), "%s", adb_bin);
	snprintf(g_s22_probe_want, sizeof(g_s22_probe_want), "%s", want);
	snprintf(g_s22_probe_serial, sizeof(g_s22_probe_serial), "%s", ok ? found_serial : "");
	pthread_mutex_unlock(&g_s22_probe_mu);

	if (ok && serial_out && serial_cap > 0) snprintf(serial_out, serial_cap, "%s", found_serial);
	return ok;
}

int hw_ci_targets_json(char *out, size_t cap) {
	char ccache[256] = "", wine[256] = "", mingw[256] = "";
	char aarch64_gcc[256] = "", qemu[256] = "", zig[256] = "", osxcross[256] = "";
	char armctl[256] = "", adb[256] = "", s22_serial[128] = "";
	char zig_esc[512] = "", adb_esc[512] = "", s22_ser_esc[256] = "";
	int has_ccache = find_in_path("ccache", ccache, sizeof(ccache));
	int has_wine = find_in_path("wine", wine, sizeof(wine)) || find_in_path("wine64", wine, sizeof(wine));
	int has_mingw = find_in_path("x86_64-w64-mingw32-gcc", mingw, sizeof(mingw));
	int has_arm = find_in_path("aarch64-linux-gnu-gcc", aarch64_gcc, sizeof(aarch64_gcc));
	int has_qemu = find_in_path("qemu-aarch64-static", qemu, sizeof(qemu)) ||
	               find_in_path("qemu-aarch64", qemu, sizeof(qemu));
	int has_zig = find_in_path("zig", zig, sizeof(zig));
	int has_osx = find_in_path("o64-clang", osxcross, sizeof(osxcross)) ||
	              find_in_path("x86_64-apple-darwin-clang", osxcross, sizeof(osxcross));
	int has_armctl = find_in_path("holywisp-armctl", armctl, sizeof(armctl));
	int has_adb = find_in_path("adb", adb, sizeof(adb));
	int has_s22_dev = has_adb ? ci_probe_adb_device(s22_serial, sizeof(s22_serial)) : 0;
	if (has_zig) json_escape(zig, zig_esc, sizeof(zig_esc));
	if (has_adb) json_escape(adb, adb_esc, sizeof(adb_esc));
	if (has_s22_dev) json_escape(s22_serial, s22_ser_esc, sizeof(s22_ser_esc));
	const char *ndk_env = getenv("ANDROID_NDK_HOME");
	int has_ndk = (ndk_env && ndk_env[0] && ci_is_dir(ndk_env));
	const char *ios_sdk = getenv("IPHONEOS_SDK_ROOT");
	int has_ios_sdk = (ios_sdk && ios_sdk[0] && ci_is_dir(ios_sdk));
	const char *home = getenv("HOME");
	char dmg_path[512] = "";
	struct stat dmg_st;
	int dmg_ok = 0;
	if (home && home[0]) {
		snprintf(dmg_path, sizeof(dmg_path), "%s/macos-26.6.2-full.dmg", home);
		dmg_ok = (stat(dmg_path, &dmg_st) == 0);
	}
	char xnu_path[512] = "";
	int xnu_ok = 0;
	if (home && home[0]) {
		snprintf(xnu_path, sizeof(xnu_path), "%s/src/xnu-metal-unkernel", home);
		xnu_ok = file_exists(xnu_path);
	}
	int bwrap_ok = probe_bwrap();

	const char *armd_host = getenv("HW_CI_ARMD_HOST");
	if (!armd_host || !armd_host[0]) armd_host = "127.0.0.1";
	const char *armd_port_env = getenv("HW_CI_ARMD_PORT");
	int armd_port = (armd_port_env && armd_port_env[0]) ? atoi(armd_port_env) : 9477;
	if (armd_port <= 0 || armd_port > 65535) armd_port = 9477;
	char wine_tmpl[512];
	snprintf(wine_tmpl, sizeof(wine_tmpl), "%s/wine/<runId>", ci_tmp_root());
	return snprintf(
	    out, cap,
	    "{\"ok\":true,\"targets\":{"
	    "\"linux-x64\":{\"available\":true,\"native\":true,\"sandbox\":%s,\"ccache\":%s%s%s},"
	    "\"linux-arm64\":{\"available\":%s,\"gcc\":%s%s%s,\"zig\":%s%s%s,\"qemu\":%s%s%s},"
	    "\"windows-x64\":{\"available\":%s,\"mingw\":%s%s%s,\"zig\":%s%s%s,\"wine\":%s%s%s,\"isolatedPrefixTemplate\":\"%s\"},"
	    "\"windows-arm64\":{\"available\":%s,\"zig\":%s%s%s,\"target\":\"aarch64-windows-gnu\"},"
	    "\"macos-x64\":{\"available\":%s,\"osxcross\":%s%s%s,\"zig\":%s%s%s,\"dmgStaged\":%s,\"dmgBytes\":%lld,\"xnuMetalAvailable\":%s},"
	    "\"macos-arm64\":{\"available\":%s,\"osxcross\":%s%s%s,\"zig\":%s%s%s,\"dmgStaged\":%s,\"xnuMetalAvailable\":%s},"
	    "\"ios-arm64\":{\"available\":%s,\"zig\":%s%s%s,\"sdk\":%s%s%s,\"target\":\"aarch64-ios\",\"idroidAvailable\":%s},"
	    "\"android-arm64\":{\"available\":%s,\"zig\":%s%s%s,\"ndk\":%s%s%s,\"armctl\":%s%s%s,\"armdHost\":\"%s\",\"armdPort\":%d,\"reverseCasPort\":9478,\"target\":\"aarch64-linux-musl\"},"
	    "\"android-x64\":{\"available\":%s,\"zig\":%s%s%s,\"ndk\":%s%s%s,\"target\":\"x86_64-linux-musl\"},"
	    "\"arm64-s22\":{\"available\":%s,\"zig\":%s%s%s,\"adb\":%s%s%s,\"adbDevice\":%s,\"serial\":%s%s%s,\"target\":\"aarch64-linux-musl\"}"
	    "}}\n",
	    bwrap_ok ? "true" : "false", has_ccache ? "\"" : "", has_ccache ? ccache : "null", has_ccache ? "\"" : "",
	    (has_arm || has_zig) ? "true" : "false", has_arm ? "\"" : "", has_arm ? aarch64_gcc : "null",
	    has_arm ? "\"" : "", has_zig ? "\"" : "", has_zig ? zig_esc : "null", has_zig ? "\"" : "", has_qemu ? "\"" : "",
	    has_qemu ? qemu : "null", has_qemu ? "\"" : "", (has_mingw || has_wine || has_zig) ? "true" : "false",
	    has_mingw ? "\"" : "", has_mingw ? mingw : "null", has_mingw ? "\"" : "", has_zig ? "\"" : "",
	    has_zig ? zig_esc : "null", has_zig ? "\"" : "", has_wine ? "\"" : "", has_wine ? wine : "null",
	    has_wine ? "\"" : "", wine_tmpl, has_zig ? "true" : "false", has_zig ? "\"" : "", has_zig ? zig_esc : "null",
	    has_zig ? "\"" : "", (has_osx || has_zig) ? "true" : "false", has_osx ? "\"" : "", has_osx ? osxcross : "null",
	    has_osx ? "\"" : "", has_zig ? "\"" : "", has_zig ? zig_esc : "null", has_zig ? "\"" : "",
	    dmg_ok ? "true" : "false", dmg_ok ? (long long)dmg_st.st_size : 0LL, xnu_ok ? "true" : "false",
	    (has_osx || has_zig) ? "true" : "false", has_osx ? "\"" : "", has_osx ? osxcross : "null", has_osx ? "\"" : "",
	    has_zig ? "\"" : "", has_zig ? zig_esc : "null", has_zig ? "\"" : "", dmg_ok ? "true" : "false",
	    xnu_ok ? "true" : "false", (has_zig || has_ios_sdk) ? "true" : "false", has_zig ? "\"" : "",
	    has_zig ? zig_esc : "null", has_zig ? "\"" : "", has_ios_sdk ? "\"" : "", has_ios_sdk ? ios_sdk : "null",
	    has_ios_sdk ? "\"" : "", (has_armctl || has_adb) ? "true" : "false", (has_zig || has_ndk) ? "true" : "false",
	    has_zig ? "\"" : "", has_zig ? zig_esc : "null", has_zig ? "\"" : "", has_ndk ? "\"" : "",
	    has_ndk ? ndk_env : "null", has_ndk ? "\"" : "", has_armctl ? "\"" : "", has_armctl ? armctl : "null",
	    has_armctl ? "\"" : "", armd_host, armd_port, (has_zig || has_ndk) ? "true" : "false", has_zig ? "\"" : "",
	    has_zig ? zig_esc : "null", has_zig ? "\"" : "", has_ndk ? "\"" : "", has_ndk ? ndk_env : "null",
	    has_ndk ? "\"" : "", (has_zig && has_s22_dev) ? "true" : "false", has_zig ? "\"" : "",
	    has_zig ? zig_esc : "null", has_zig ? "\"" : "", has_adb ? "\"" : "", has_adb ? adb_esc : "null",
	    has_adb ? "\"" : "", has_s22_dev ? "true" : "false", has_s22_dev ? "\"" : "",
	    has_s22_dev ? s22_ser_esc : "null", has_s22_dev ? "\"" : "");
}

int hw_ci_repos_json(char *out, size_t cap) {
	size_t o = 0;
	o += (size_t)snprintf(out + o, cap - o, "{\"ok\":true,\"repos\":[");
	for (size_t i = 0; i < g_pinned_repo_count && o + 256 < cap; i++) {
		const hw_ci_repo *r = &g_pinned_repos[i];
		char rpath[4096];
		hw_ci_resolve_repo_path(r, rpath, sizeof(rpath));
		o += (size_t)snprintf(
		    out + o, cap - o,
		    "%s{\"fullName\":\"%s\",\"slug\":\"%s\",\"repoPath\":\"%s\",\"exists\":%s,\"defaultBranch\":\"%s\",\"steps\":\"%s\",\"autoShip\":%s}",
		    i ? "," : "", r->full_name, r->slug, rpath, ci_is_dir(rpath) ? "true" : "false", r->default_branch,
		    r->default_steps, r->auto_ship ? "true" : "false");
	}
	o += (size_t)snprintf(out + o, cap - o, "]}\n");
	return (int)o;
}

int hw_ci_status_json(const char *public_url, int bwrap_ok, int webhook_ok, int api_auth_ok, int active, int queued,
                      char *out, size_t cap) {
	return snprintf(out, cap,
	                "{\"ok\":true,\"service\":\"holywisp-ci\",\"engine\":\"c11\",\"publicUrl\":\"%s\","
	                "\"sandbox\":{\"bwrapAvailable\":%s},"
	                "\"concurrency\":{\"active\":%d,\"queued\":%d},"
	                "\"repos\":%zu,\"webhookConfigured\":%s,\"apiAuthConfigured\":%s}\n",
	                public_url ? public_url : HW_CI_DEFAULT_PUBLIC_URL, bwrap_ok ? "true" : "false", active, queued,
	                g_pinned_repo_count, webhook_ok ? "true" : "false", api_auth_ok ? "true" : "false");
}

// --- Secrets loading ---

typedef struct {
	char public_url[256];
	char webhook_secret[256];
	char api_token[256];
	char gh_token[256];
	char approval_token[256];
	char signing_cert[512];
	char aws_key_id[256];
	char aws_secret_key[256];
	char gh_oauth_client_id[128];
	char gh_oauth_client_secret[256];
	char gh_allowed_users[256];
	char gh_allowed_org[128];
} ci_secrets;

static void load_secrets_file(const char *path, ci_secrets *s) {
	FILE *f = fopen(path, "r");
	if (!f) return;
	char line[1024];
	while (fgets(line, sizeof(line), f)) {
		char *eq = strchr(line, '=');
		if (!eq || line[0] == '#') continue;
		*eq = '\0';
		char *val = eq + 1;
		size_t vl = strlen(val);
		while (vl > 0 && (val[vl - 1] == '\n' || val[vl - 1] == '\r')) val[--vl] = '\0';
		if (strcmp(line, "HW_CI_PUBLIC_URL") == 0)
			snprintf(s->public_url, sizeof(s->public_url), "%s", val);
		else if (strcmp(line, "HW_CI_WEBHOOK_SECRET") == 0)
			snprintf(s->webhook_secret, sizeof(s->webhook_secret), "%s", val);
		else if (strcmp(line, "HW_CI_API_TOKEN") == 0)
			snprintf(s->api_token, sizeof(s->api_token), "%s", val);
		else if (strcmp(line, "HW_CI_GH_TOKEN") == 0)
			snprintf(s->gh_token, sizeof(s->gh_token), "%s", val);
		else if (strcmp(line, "HW_CI_APPROVAL_TOKEN") == 0)
			snprintf(s->approval_token, sizeof(s->approval_token), "%s", val);
		else if (strcmp(line, "HW_CI_SIGNING_CERT") == 0)
			snprintf(s->signing_cert, sizeof(s->signing_cert), "%s", val);
		else if (strcmp(line, "HW_CI_AWS_ACCESS_KEY_ID") == 0)
			snprintf(s->aws_key_id, sizeof(s->aws_key_id), "%s", val);
		else if (strcmp(line, "HW_CI_AWS_SECRET_ACCESS_KEY") == 0)
			snprintf(s->aws_secret_key, sizeof(s->aws_secret_key), "%s", val);
		else if (strcmp(line, "HW_CI_GH_OAUTH_CLIENT_ID") == 0)
			snprintf(s->gh_oauth_client_id, sizeof(s->gh_oauth_client_id), "%s", val);
		else if (strcmp(line, "HW_CI_GH_OAUTH_CLIENT_SECRET") == 0)
			snprintf(s->gh_oauth_client_secret, sizeof(s->gh_oauth_client_secret), "%s", val);
		else if (strcmp(line, "HW_CI_GH_ALLOWED_USERS") == 0)
			snprintf(s->gh_allowed_users, sizeof(s->gh_allowed_users), "%s", val);
		else if (strcmp(line, "HW_CI_GH_ALLOWED_ORG") == 0)
			snprintf(s->gh_allowed_org, sizeof(s->gh_allowed_org), "%s", val);
	}
	fclose(f);
}

static void load_secrets(ci_secrets *s) {
	memset(s, 0, sizeof(*s));
	snprintf(s->public_url, sizeof(s->public_url), "%s", HW_CI_DEFAULT_PUBLIC_URL);
	snprintf(s->gh_allowed_users, sizeof(s->gh_allowed_users), "%s", "e9x");
	snprintf(s->gh_allowed_org, sizeof(s->gh_allowed_org), "%s", "Fracital");
	const char *home = getenv("HOME");
	if (home && home[0]) {
		char path[512];
		snprintf(path, sizeof(path), "%s/.config/holywisp-ci/secrets.env", home);
		load_secrets_file(path, s);
		snprintf(path, sizeof(path), "%s/.config/holywisp-ci/ghapp.env", home);
		load_secrets_file(path, s);
	}
	const char *eu = getenv("HW_CI_PUBLIC_URL");
	const char *ew = getenv("HW_CI_WEBHOOK_SECRET");
	const char *ea = getenv("HW_CI_API_TOKEN");
	const char *eg = getenv("HW_CI_GH_TOKEN");
	const char *eap = getenv("HW_CI_APPROVAL_TOKEN");
	const char *esc = getenv("HW_CI_SIGNING_CERT");
	const char *eak = getenv("HW_CI_AWS_ACCESS_KEY_ID");
	const char *eas = getenv("HW_CI_AWS_SECRET_ACCESS_KEY");
	const char *eoid = getenv("HW_CI_GH_OAUTH_CLIENT_ID");
	const char *eosec = getenv("HW_CI_GH_OAUTH_CLIENT_SECRET");
	const char *eausr = getenv("HW_CI_GH_ALLOWED_USERS");
	const char *eaorg = getenv("HW_CI_GH_ALLOWED_ORG");
	if (eu && eu[0]) snprintf(s->public_url, sizeof(s->public_url), "%s", eu);
	if (ew && ew[0]) snprintf(s->webhook_secret, sizeof(s->webhook_secret), "%s", ew);
	if (ea && ea[0]) snprintf(s->api_token, sizeof(s->api_token), "%s", ea);
	if (eg && eg[0]) snprintf(s->gh_token, sizeof(s->gh_token), "%s", eg);
	if (eap && eap[0]) snprintf(s->approval_token, sizeof(s->approval_token), "%s", eap);
	if (esc && esc[0]) snprintf(s->signing_cert, sizeof(s->signing_cert), "%s", esc);
	if (eak && eak[0]) snprintf(s->aws_key_id, sizeof(s->aws_key_id), "%s", eak);
	if (eas && eas[0]) snprintf(s->aws_secret_key, sizeof(s->aws_secret_key), "%s", eas);
	if (eoid && eoid[0]) snprintf(s->gh_oauth_client_id, sizeof(s->gh_oauth_client_id), "%s", eoid);
	if (eosec && eosec[0]) snprintf(s->gh_oauth_client_secret, sizeof(s->gh_oauth_client_secret), "%s", eosec);
	if (eausr && eausr[0]) snprintf(s->gh_allowed_users, sizeof(s->gh_allowed_users), "%s", eausr);
	if (eaorg && eaorg[0]) snprintf(s->gh_allowed_org, sizeof(s->gh_allowed_org), "%s", eaorg);
}

int hw_ci_check_approval(const char *expected_token, const char *provided_token) {
	if (!expected_token || strlen(expected_token) < 16) return 0;
	if (!provided_token || strlen(provided_token) < 16) return 0;
	return hw_ci_ct_equal(expected_token, provided_token);
}

// --- Scrubbed exec runner ---

typedef struct {
	const char *src;
	const char *dst;
} ci_ro_bind;

static _Thread_local char t_ci_run_id[64];

static int ci_run_register_child_pgid(pid_t pgid);
static void ci_run_unregister_child_pgid(pid_t pgid);
static int ci_run_is_cancelled(const char *run_id);

static int run_exec_capture_binds(const char *cwd, const char *const argv[], const char *const envp[], int use_bwrap,
                                  const ci_ro_bind *ro_binds, size_t n_ro_binds, char *log_buf, size_t log_cap,
                                  long *dur_ms_out) {
	if (t_ci_run_id[0] && ci_run_is_cancelled(t_ci_run_id)) {
		if (dur_ms_out) *dur_ms_out = 0;
		return 143;
	}
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);

	int pfd[2];
	if (pipe(pfd) != 0) return -1;

	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return -1;
	}
	if (pid == 0) {
		// Isolate each step (and its bwrap children) in its own process group so cancel kills the whole tree.
		(void)setpgid(0, 0);
		close(pfd[0]);
		dup2(pfd[1], STDOUT_FILENO);
		dup2(pfd[1], STDERR_FILENO);
		close(pfd[1]);
		if (cwd && chdir(cwd) != 0) _exit(126);

		if (use_bwrap) {
			const char *home = getenv("HOME");
			char ssh_d[512] = "", gh_d[512] = "", ci_d[512] = "", gpg_d[512] = "";
			const char *bargv[512];
			int bi = 0;
			bargv[bi++] = "/usr/bin/bwrap";
			bargv[bi++] = "--ro-bind";
			bargv[bi++] = "/";
			bargv[bi++] = "/";
			bargv[bi++] = "--dev";
			bargv[bi++] = "/dev";
			bargv[bi++] = "--proc";
			bargv[bi++] = "/proc";
			bargv[bi++] = "--tmpfs";
			bargv[bi++] = "/tmp";
			if (cwd) {
				bargv[bi++] = "--bind";
				bargv[bi++] = cwd;
				bargv[bi++] = cwd;
			}
			for (size_t i = 0; i < n_ro_binds && bi + 3 < 460; i++) {
				if (ro_binds[i].src && ro_binds[i].dst && file_exists(ro_binds[i].src)) {
					bargv[bi++] = "--bind";
					bargv[bi++] = ro_binds[i].src;
					bargv[bi++] = ro_binds[i].dst;
				}
			}
			if (home && home[0]) {
				char ccache_d[512];
				snprintf(ccache_d, sizeof(ccache_d), "%s/.cache/ccache", home);
				mkdir_p(ccache_d);
				bargv[bi++] = "--bind";
				bargv[bi++] = ccache_d;
				bargv[bi++] = ccache_d;
				snprintf(ssh_d, sizeof(ssh_d), "%s/.ssh", home);
				snprintf(gh_d, sizeof(gh_d), "%s/.config/gh", home);
				snprintf(ci_d, sizeof(ci_d), "%s/.config/holywisp-ci", home);
				snprintf(gpg_d, sizeof(gpg_d), "%s/.gnupg", home);
				if (file_exists(ssh_d)) {
					bargv[bi++] = "--tmpfs";
					bargv[bi++] = ssh_d;
				}
				if (file_exists(gh_d)) {
					bargv[bi++] = "--tmpfs";
					bargv[bi++] = gh_d;
				}
				if (file_exists(ci_d)) {
					bargv[bi++] = "--tmpfs";
					bargv[bi++] = ci_d;
				}
				if (file_exists(gpg_d)) {
					bargv[bi++] = "--tmpfs";
					bargv[bi++] = gpg_d;
				}
			}
			bargv[bi++] = "--unshare-pid";
			bargv[bi++] = "--die-with-parent";
			if (cwd) {
				bargv[bi++] = "--chdir";
				bargv[bi++] = cwd;
			}
			bargv[bi++] = "--";
			// bubblewrap has no rlimit option in the versions we ship on, so the
			// address-space ceiling is set by the shell that runs the step, inside
			// the sandbox. It is applied with ulimit -v, which every POSIX shell
			// has, and it is inherited by every compiler the step starts.
			{
				char limit_cmd[64];
				// The address-space ceiling a step runs under. An operator can raise it
				// with HW_CI_SANDBOX_AS_LIMIT_MB, and can switch it off with 0, which is
				// what the throttle comparison measures.
				long limit_mb = HW_CI_SANDBOX_AS_LIMIT_MB;
				const char *limit_env = getenv("HW_CI_SANDBOX_AS_LIMIT_MB");
				if (limit_env && limit_env[0]) {
					char *end = NULL;
					long v = strtol(limit_env, &end, 10);
					if (end != limit_env && v >= 0) limit_mb = v;
				}
				if (limit_mb > 0) {
					snprintf(limit_cmd, sizeof(limit_cmd), "ulimit -v %ld && exec \"$@\"", limit_mb * 1024L);
					bargv[bi++] = "/bin/sh";
					bargv[bi++] = "-c";
					bargv[bi++] = limit_cmd;
					bargv[bi++] = "hw-ci-step";
				}
			}
			for (int i = 0; argv[i] && bi < 510; i++) bargv[bi++] = argv[i];
			bargv[bi] = NULL;
			execve("/usr/bin/bwrap", (char *const *)(uintptr_t)bargv, (char *const *)(uintptr_t)envp);
			_exit(127);
		}
		char bin[512];
		if (strchr(argv[0], '/')) {
			execve(argv[0], (char *const *)(uintptr_t)argv, (char *const *)(uintptr_t)envp);
		} else if (find_in_path(argv[0], bin, sizeof(bin))) {
			execve(bin, (char *const *)(uintptr_t)argv, (char *const *)(uintptr_t)envp);
		}
		_exit(127);
	}

	(void)setpgid(pid, pid);
	if (ci_run_register_child_pgid(pid) != 0) {
		(void)kill(-pid, SIGTERM);
	}
	close(pfd[1]);
	size_t used = 0;
	if (log_buf && log_cap > 0) {
		while (used + 1 < log_cap) {
			ssize_t r = read(pfd[0], log_buf + used, log_cap - 1 - used);
			if (r <= 0) break;
			used += (size_t)r;
		}
		log_buf[used] = '\0';
		// Drain remaining output so verbose builds (ninja/make) never die from SIGPIPE/EPIPE.
		char drain[4096];
		while (read(pfd[0], drain, sizeof(drain)) > 0) {
		}
	} else {
		char drain[1024];
		while (read(pfd[0], drain, sizeof(drain)) > 0) {
		}
	}
	close(pfd[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	ci_run_unregister_child_pgid(pid);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	if (dur_ms_out) {
		*dur_ms_out = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
	}
	if (WIFEXITED(st)) return WEXITSTATUS(st);
	if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
	return -1;
}

static int run_exec_capture(const char *cwd, const char *const argv[], const char *const envp[], int use_bwrap,
                            char *log_buf, size_t log_cap, long *dur_ms_out) {
	return run_exec_capture_binds(cwd, argv, envp, use_bwrap, NULL, 0, log_buf, log_cap, dur_ms_out);
}

static void build_scrubbed_env(const char *env_store[], size_t max_entries, char backing[][512],
                               const char *cache_dir) {
	static const char *const keep[] = {"HOME", "USER", "LANG", "LC_ALL", "TERM", "UV_DIST"};
	size_t n = 0;
	const char *home = getenv("HOME");
	if (!home || !home[0]) home = "/home/dev";
	const char *cur_path = getenv("PATH");
	snprintf(backing[n], 512, "PATH=%s/.cargo/bin:%s/.local/opt/node/bin:%s/.local/bin:%s", home, home, home,
	         (cur_path && cur_path[0]) ? cur_path : "/usr/local/bin:/usr/bin:/bin");
	env_store[n] = backing[n];
	n++;
	for (size_t i = 0; i < sizeof(keep) / sizeof(keep[0]) && n + 6 < max_entries; i++) {
		const char *v = getenv(keep[i]);
		if (v && v[0]) {
			snprintf(backing[n], 512, "%s=%s", keep[i], v);
			env_store[n] = backing[n];
			n++;
		}
	}
	const char *ch = getenv("CARGO_HOME");
	if (ch && ch[0]) {
		snprintf(backing[n], 512, "CARGO_HOME=%s", ch);
	} else {
		snprintf(backing[n], 512, "CARGO_HOME=%s/.cargo", home);
	}
	env_store[n] = backing[n];
	n++;
	const char *rh = getenv("RUSTUP_HOME");
	if (rh && rh[0]) {
		snprintf(backing[n], 512, "RUSTUP_HOME=%s", rh);
	} else {
		snprintf(backing[n], 512, "RUSTUP_HOME=%s/.rustup", home);
	}
	env_store[n] = backing[n];
	n++;
	const char *cc = getenv("CCACHE_DIR");
	if (cc && cc[0]) {
		snprintf(backing[n], 512, "CCACHE_DIR=%s", cc);
	} else {
		snprintf(backing[n], 512, "CCACHE_DIR=%s/.cache/ccache", home);
	}
	env_store[n] = backing[n];
	n++;
	{
		char wdir[490];
		ci_work_dir(wdir, sizeof(wdir));
		snprintf(backing[n], 512, "CCACHE_BASEDIR=%.490s", wdir);
	}
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "CCACHE_NOHASHDIR=1");
	env_store[n] = backing[n];
	n++;
	if (cache_dir && cache_dir[0]) {
		snprintf(backing[n], 512, "npm_config_cache=%.480s/npm", cache_dir);
	} else {
		snprintf(backing[n], 512, "npm_config_cache=/tmp/.npm-cache");
	}
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "CI=true");
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "HOLYWISP_CI=1");
	env_store[n] = backing[n];
	n++;
	{
		int jobs = hw_ci_resolve_jobs();
		snprintf(backing[n], 512, "HOLYWISP_BUILD_JOBS=%d", jobs);
		env_store[n] = backing[n];
		n++;
		snprintf(backing[n], 512, "CTEST_PARALLEL_LEVEL=%d", jobs);
		env_store[n] = backing[n];
		n++;
	}
	// The sandbox masks ~/.ssh (and ~/.gnupg), so a global `commit.gpgSign = true` with an
	// ssh signingkey makes every `git commit` in a step fail with "Couldn't load public key".
	// Unsigned commits are what CI wants anyway, and this only reaches git through the
	// GIT_CONFIG_* environment, so no repo, global or system config is changed.
	snprintf(backing[n], 512, "GIT_CONFIG_COUNT=1");
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "GIT_CONFIG_KEY_0=commit.gpgSign");
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "GIT_CONFIG_VALUE_0=false");
	env_store[n] = backing[n];
	n++;
	env_store[n] = NULL;
}

// --- Run state store & background worker ---

#define MAX_CI_RUNS    128
#define MAX_CI_STEPS   16
#define MAX_CI_TARGETS 16

// The queue helpers, defined further down next to ci_worker_thread.
static void ci_repo_set_red(const char *repo, int red);
static int ci_priority_for(const char *repo, int requeued);
static int ci_queue_depth(void);

typedef struct {
	char name[32];
	char status[16];
	int exit_code;
	long duration_ms;
	char log[512];
} ci_target_result;

typedef struct {
	char name[32];
	char status[16]; // pending, running, success, failure, skipped
	int exit_code;
	long duration_ms;
	long long started_at_ms;
	long long finished_at_ms;
	int target_count;
	ci_target_result targets[MAX_CI_TARGETS];
} ci_step_result;

typedef struct {
	char id[64];
	char repo[128];
	char slug[64];
	char branch[128];
	char sha[64];
	char event[32];
	char state[32];  // queued, running, success, failure, cancelled, superseded
	char runner[64]; // local runner name (ci_runner_name()) or "host-bench"
	char steps[256];
	long duration_ms;
	long worktree_setup_ms;
	long bwrap_setup_ms;
	long dep_install_ms;
	long long created_at;
	long long started_at;
	long long finished_at;
	int sandboxed;
	char error[256];
	int step_count;
	ci_step_result step_results[MAX_CI_STEPS];
	int target_count;
	ci_target_result targets[MAX_CI_TARGETS];
	uint64_t gh_installation_id;
	uint64_t gh_check_run_id;
	int cancelled;
	pid_t child_pgids[MAX_CI_STEPS];
	// Queue bookkeeping, so the wait is visible instead of silent.
	int priority;        // higher runs first
	long long queued_at; // when the run entered the queue, in seconds
	long long wait_ms;   // how long it waited before a worker took it
	int requeued;        // set when this run was asked for by a person
} ci_run;

#define MAX_SSE_CLIENTS  128
#define MAX_CI_LISTENERS 16

typedef struct {
	int fd;
	time_t last_hb;
} ci_sse_client;

typedef struct {
	hw_ci_event_cb cb;
	void *ud;
} ci_event_listener;

typedef struct {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	ci_run runs[MAX_CI_RUNS];
	int count;
	int active;
	int queued;
	int stop;
	int draining;
	int bwrap_ok;
	int bench_active;
	char ui_dir[512];
	char runs_dir[512];
	ci_secrets secrets;
	hw_ci_ghapp_cfg ghapp;
	pthread_mutex_t sse_mu;
	ci_sse_client sse_clients[MAX_SSE_CLIENTS];
	ci_event_listener listeners[MAX_CI_LISTENERS];
	int nworkers;
	pthread_t *workers;
	int engine_refs;
	long long started_at;
	time_t last_reconcile;
	pthread_t bg_tid;
	int bg_started;
	int bg_stop;
	int reconcile_pending;
	int startup_sweep_pending;
	int startup_reconcile_pending;
	int bench_cache_valid;
	hw_ci_bench_probe_result bench_cache;
	pthread_mutex_t bg_mu;
	pthread_cond_t bg_cv;
} ci_server_state;

static ci_server_state g_ci;

// Collect directory basenames under work/out/wine that belong to active runs (both run
// ids and warm-<slug>-<sha> trees) plus optional caller-supplied active basenames.
static size_t ci_collect_live_work_names(char names[][128], const char *ptrs[], size_t cap, const char *extra1,
                                         const char *extra2) {
	size_t n = 0;
	pthread_mutex_lock(&g_ci.mu);
	for (int i = 0; i < g_ci.count && n < cap; i++) {
		if (strcmp(g_ci.runs[i].state, "running") != 0 && strcmp(g_ci.runs[i].state, "queued") != 0) continue;
		if (g_ci.runs[i].id[0] && n < cap) {
			snprintf(names[n], 128, "%s", g_ci.runs[i].id);
			ptrs[n] = names[n];
			n++;
		}
		if (g_ci.runs[i].slug[0] && g_ci.runs[i].sha[0] && n < cap) {
			snprintf(names[n], 128, "warm-%s-%.40s", g_ci.runs[i].slug, g_ci.runs[i].sha);
			ptrs[n] = names[n];
			n++;
		}
	}
	pthread_mutex_unlock(&g_ci.mu);
	if (extra1 && extra1[0] && n < cap) {
		snprintf(names[n], 128, "%s", extra1);
		ptrs[n] = names[n];
		n++;
	}
	if (extra2 && extra2[0] && n < cap) {
		snprintf(names[n], 128, "%s", extra2);
		ptrs[n] = names[n];
		n++;
	}
	return n;
}

static void ci_git_prune_all_worktrees(void) {
	// The trees that were removed are still listed in the git metadata of the repos they
	// came from, so each one is told to forget them. Without this the metadata grows
	// without bound and a name that was used once can never be used again.
	for (size_t i = 0; i < sizeof(g_pinned_repos) / sizeof(g_pinned_repos[0]); i++) {
		char repo_path[4096];
		hw_ci_resolve_repo_path(&g_pinned_repos[i], repo_path, sizeof(repo_path));
		if (!repo_path[0] || !ci_is_dir(repo_path)) continue;
		const char *prune_argv[] = {"git", "-C", repo_path, "worktree", "prune", NULL};
		(void)run_exec_capture(NULL, prune_argv, NULL, 0, NULL, 0, NULL);
	}
}

static pthread_mutex_t g_ci_prune_mu = PTHREAD_MUTEX_INITIALIZER;

// Prune now, with the run ids and warm worktree names still in flight taken from the run store.
static void ci_prune_worktrees_now(void) {
	if (pthread_mutex_trylock(&g_ci_prune_mu) != 0) return;
	char live_buf[128][128];
	const char *live[128];
	size_t n_live = ci_collect_live_work_names(live_buf, live, 128, NULL, NULL);
	char wdir[512], odir[512], wndir[512];
	ci_work_dir(wdir, sizeof(wdir));
	ci_out_root(odir, sizeof(odir));
	ci_wine_root(wndir, sizeof(wndir));
	unsigned long ttl_sec = hw_ci_work_ttl_sec();
	size_t max_keep = hw_ci_work_max_keep();
	size_t pwt = hw_ci_prune_work_dirs(wdir, live, n_live, ttl_sec, max_keep);
	size_t po = ci_prune_dir_stale(odir, live, n_live, (time_t)ttl_sec);
	size_t pw = ci_prune_dir_stale(wndir, live, n_live, (time_t)ttl_sec);
	if (pwt > 0) ci_git_prune_all_worktrees();
	if (pwt > 0 || po > 0 || pw > 0) {
		fprintf(stderr, "[holywisp-ci] pruned work=%zu out=%zu wine=%zu (ttl=%lus max_keep=%zu)\n", pwt, po, pw,
		        ttl_sec, max_keep);
	}
	pthread_mutex_unlock(&g_ci_prune_mu);
}
static pthread_mutex_t g_ci_life_mu = PTHREAD_MUTEX_INITIALIZER;

static const char *ci_runs_dir(void) {
	if (g_ci.runs_dir[0]) return g_ci.runs_dir;
	const char *env = getenv("HW_CI_RUNS_DIR");
	if (env && env[0]) return env;
	return HW_CI_DEFAULT_RUNS_DIR;
}

static int ci_run_is_cancelled(const char *run_id) {
	if (!run_id || !run_id[0]) return 0;
	int c = 0;
	pthread_mutex_lock(&g_ci.mu);
	for (int i = g_ci.count - 1; i >= 0; i--) {
		if (strcmp(g_ci.runs[i].id, run_id) == 0) {
			c = g_ci.runs[i].cancelled || strcmp(g_ci.runs[i].state, "cancelled") == 0;
			break;
		}
	}
	pthread_mutex_unlock(&g_ci.mu);
	return c;
}

static int ci_run_register_child_pgid(pid_t pgid) {
	if (!t_ci_run_id[0] || pgid <= 0) return 0;
	int cancelled = 0;
	pthread_mutex_lock(&g_ci.mu);
	for (int i = g_ci.count - 1; i >= 0; i--) {
		if (strcmp(g_ci.runs[i].id, t_ci_run_id) == 0) {
			if (g_ci.runs[i].cancelled) {
				cancelled = 1;
			} else {
				for (int k = 0; k < MAX_CI_STEPS; k++) {
					if (g_ci.runs[i].child_pgids[k] == 0) {
						g_ci.runs[i].child_pgids[k] = pgid;
						break;
					}
				}
			}
			break;
		}
	}
	pthread_mutex_unlock(&g_ci.mu);
	return cancelled ? -1 : 0;
}

static void ci_run_unregister_child_pgid(pid_t pgid) {
	if (!t_ci_run_id[0] || pgid <= 0) return;
	pthread_mutex_lock(&g_ci.mu);
	for (int i = g_ci.count - 1; i >= 0; i--) {
		if (strcmp(g_ci.runs[i].id, t_ci_run_id) == 0) {
			for (int k = 0; k < MAX_CI_STEPS; k++) {
				if (g_ci.runs[i].child_pgids[k] == pgid) {
					g_ci.runs[i].child_pgids[k] = 0;
					break;
				}
			}
			break;
		}
	}
	pthread_mutex_unlock(&g_ci.mu);
}

static void sse_init(void) {
	pthread_mutex_init(&g_ci.sse_mu, NULL);
	for (int i = 0; i < MAX_SSE_CLIENTS; i++) g_ci.sse_clients[i].fd = -1;
	memset(g_ci.listeners, 0, sizeof(g_ci.listeners));
}

static int sse_add_client(int fd) {
	int flags = fcntl(fd, F_GETFL, 0);
	if (flags >= 0) (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	pthread_mutex_lock(&g_ci.sse_mu);
	int added = 0;
	for (int i = 0; i < MAX_SSE_CLIENTS; i++) {
		if (g_ci.sse_clients[i].fd < 0) {
			g_ci.sse_clients[i].fd = fd;
			g_ci.sse_clients[i].last_hb = time(NULL);
			added = 1;
			break;
		}
	}
	pthread_mutex_unlock(&g_ci.sse_mu);
	return added;
}

static void sse_broadcast_raw(const char *msg, size_t len) {
	if (!msg || len == 0) return;
	pthread_mutex_lock(&g_ci.sse_mu);
	for (int i = 0; i < MAX_SSE_CLIENTS; i++) {
		int cfd = g_ci.sse_clients[i].fd;
		if (cfd < 0) continue;
		ssize_t w = send(cfd, msg, len, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
			close(cfd);
			g_ci.sse_clients[i].fd = -1;
		} else if (w > 0) {
			g_ci.sse_clients[i].last_hb = time(NULL);
		}
	}
	pthread_mutex_unlock(&g_ci.sse_mu);
}

static void sse_broadcast_event(const char *event_name, const char *json_data) {
	if (!event_name || !json_data) return;
	size_t cap = strlen(event_name) + strlen(json_data) + 64;
	char *buf = malloc(cap);
	if (buf) {
		int n = snprintf(buf, cap, "event: %s\ndata: %s\n\n", event_name, json_data);
		if (n > 0) sse_broadcast_raw(buf, (size_t)n);
		free(buf);
	}
	// Copy active listeners under sse_mu so callbacks can safely touch their own locks.
	ci_event_listener snap[MAX_CI_LISTENERS];
	int nsnap = 0;
	pthread_mutex_lock(&g_ci.sse_mu);
	for (int i = 0; i < MAX_CI_LISTENERS; i++) {
		if (g_ci.listeners[i].cb) snap[nsnap++] = g_ci.listeners[i];
	}
	pthread_mutex_unlock(&g_ci.sse_mu);
	for (int i = 0; i < nsnap; i++) {
		snap[i].cb(event_name, json_data, snap[i].ud);
	}
}

static void *sse_heartbeat_thread(void *arg) {
	(void)arg;
	while (!g_ci.stop) {
		sleep(15);
		if (g_ci.stop) break;
		char hb[64];
		int n = snprintf(hb, sizeof(hb), ": heartbeat %lld\n\n", (long long)time(NULL));
		if (n > 0) sse_broadcast_raw(hb, (size_t)n);
	}
	return NULL;
}

static void ci_sync_run_to_store(const ci_run *src) {
	if (!src || !src->id[0]) return;
	pthread_mutex_lock(&g_ci.mu);
	for (int i = g_ci.count - 1; i >= 0; i--) {
		if (strcmp(g_ci.runs[i].id, src->id) != 0) continue;
		int was_cancelled = g_ci.runs[i].cancelled;
		pid_t pgids[MAX_CI_STEPS];
		memcpy(pgids, g_ci.runs[i].child_pgids, sizeof(pgids));
		g_ci.runs[i] = *src;
		memcpy(g_ci.runs[i].child_pgids, pgids, sizeof(pgids));
		if (was_cancelled) {
			g_ci.runs[i].cancelled = 1;
			if (strcmp(g_ci.runs[i].state, "success") == 0 || strcmp(g_ci.runs[i].state, "running") == 0) {
				snprintf(g_ci.runs[i].state, sizeof(g_ci.runs[i].state), "cancelled");
			}
		}
		break;
	}
	pthread_mutex_unlock(&g_ci.mu);
}

static char *read_file_alloc(const char *path, size_t max_bytes, size_t *out_len) {
	if (out_len) *out_len = 0;
	FILE *f = fopen(path, "r");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	long fsz = ftell(f);
	if (fsz < 0) fsz = 0;
	fseek(f, 0, SEEK_SET);
	size_t to_read = (size_t)fsz > max_bytes ? max_bytes : (size_t)fsz;
	char *buf = malloc(to_read + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	size_t rn = to_read ? fread(buf, 1, to_read, f) : 0;
	fclose(f);
	buf[rn] = '\0';
	if (out_len) *out_len = rn;
	return buf;
}

static int grow_buf_for(char **buf, size_t *cap, size_t used, size_t need) {
	if (used + need <= *cap) return 0;
	size_t ncap = *cap ? *cap * 2 : 65536;
	while (ncap < used + need) ncap *= 2;
	if (ncap > 16u * 1024u * 1024u) return -1;
	char *nb = realloc(*buf, ncap);
	if (!nb) return -1;
	*buf = nb;
	*cap = ncap;
	return 0;
}

static void write_targets_json(FILE *jf, const ci_target_result *tgts, int count) {
	fputc('[', jf);
	for (int i = 0; i < count && i < MAX_CI_TARGETS; i++) {
		char elog[1024];
		json_escape(tgts[i].log, elog, sizeof(elog));
		fprintf(jf, "%s{\"name\":\"%s\",\"status\":\"%s\",\"exitCode\":%d,\"durationMs\":%ld,\"log\":\"%s\"}",
		        i ? "," : "", tgts[i].name, tgts[i].status, tgts[i].exit_code, tgts[i].duration_ms, elog);
	}
	fputc(']', jf);
}

static pthread_mutex_t g_ci_persist_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_ci_worktree_mu = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
	char run_id[64];
	pthread_mutex_t mu;
	pthread_cond_t cv;
	int stop;
} ci_run_hb_ctx;

static void touch_run_heartbeat(const char *run_id) {
	if (!run_id || !run_id[0]) return;
	pthread_mutex_lock(&g_ci_persist_mu);
	char jp[1024], jtmp[1088];
	snprintf(jp, sizeof(jp), "%s/%s.json", ci_runs_dir(), run_id);
	snprintf(jtmp, sizeof(jtmp), "%s/%s.json.hb.%ld", ci_runs_dir(), run_id, (long)getpid());
	size_t len = 0;
	char *buf = read_file_alloc(jp, 2u * 1024u * 1024u, &len);
	if (buf && strstr(buf, "\"state\":\"running\"") != NULL) {
		const char *hp = strstr(buf, "\"heartbeatAt\":");
		if (hp) {
			const char *val_start = hp + 14;
			const char *val_end = val_start;
			while (*val_end >= '0' && *val_end <= '9') val_end++;
			FILE *wf = fopen(jtmp, "w");
			if (wf) {
				fwrite(buf, 1, (size_t)(val_start - buf), wf);
				fprintf(wf, "%lld", (long long)time(NULL));
				fwrite(val_end, 1, len - (size_t)(val_end - buf), wf);
				fclose(wf);
				(void)rename(jtmp, jp);
			}
		}
	}
	free(buf);
	pthread_mutex_unlock(&g_ci_persist_mu);
}

static void *ci_run_hb_thread(void *arg) {
	ci_run_hb_ctx *hb = arg;
	pthread_mutex_lock(&hb->mu);
	while (!hb->stop) {
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_sec += 30;
		(void)pthread_cond_timedwait(&hb->cv, &hb->mu, &ts);
		if (hb->stop) break;
		pthread_mutex_unlock(&hb->mu);
		touch_run_heartbeat(hb->run_id);
		pthread_mutex_lock(&hb->mu);
	}
	pthread_mutex_unlock(&hb->mu);
	return NULL;
}

static void persist_run_files(const ci_run *r, const char *log_text) {
	pthread_mutex_lock(&g_ci_persist_mu);
	const char *rdir = ci_runs_dir();
	mkdir_p(rdir);
	char jp[1024], jtmp[1088], lp[1024];
	snprintf(jp, sizeof(jp), "%s/%s.json", rdir, r->id);
	snprintf(jtmp, sizeof(jtmp), "%s/%s.json.tmp.%ld", rdir, r->id, (long)getpid());
	snprintf(lp, sizeof(lp), "%s/%s.log", rdir, r->id);
	char e_err[512];
	json_escape(r->error, e_err, sizeof(e_err));
	const char *status_str = strcmp(r->state, "queued") == 0
	                             ? "queued"
	                             : (strcmp(r->state, "running") == 0 ? "in_progress" : "completed");
	const char *concl_json = (strcmp(r->state, "success") == 0)
	                             ? "\"success\""
	                             : (strcmp(r->state, "failure") == 0
	                                    ? "\"failure\""
	                                    : (strcmp(r->state, "cancelled") == 0 ? "\"cancelled\"" : "null"));
	long long now_s = (long long)time(NULL);
	long long wstart = g_ci.started_at ? g_ci.started_at : now_s;
	FILE *jf = fopen(jtmp, "w");
	if (jf) {
		fprintf(jf,
		        "{\"id\":\"%s\",\"repo\":\"%s\",\"slug\":\"%s\",\"branch\":\"%s\",\"sha\":\"%s\","
		        "\"event\":\"%s\",\"state\":\"%s\",\"runner\":\"%s\",\"status\":\"%s\",\"conclusion\":%s,"
		        "\"workerPid\":%ld,\"workerStartedAt\":%lld,\"heartbeatAt\":%lld,"
		        "\"ghInstallationId\":%llu,\"ghCheckRunId\":%llu,"
		        "\"sandboxed\":%s,\"hasTargets\":%s,\"durationMs\":%ld,\"worktreeSetupMs\":%ld,\"bwrapSetupMs\":%ld,"
		        "\"depInstallMs\":%ld,\"createdAt\":%lld,\"startedAt\":%lld,\"finishedAt\":%lld,"
		        "\"queueDepth\":%d,\"queueWaitMs\":%lld,\"queuePriority\":%d,\"requeued\":%s,"
		        "\"error\":\"%s\",\"url\":\"%s/runs/%s\",\"targetUrl\":\"%s/runs/%s\",\"steps\":[",
		        r->id, r->repo, r->slug, r->branch, r->sha, r->event, r->state,
		        r->runner[0] ? r->runner : ci_runner_name(),
		        status_str, concl_json, (long)getpid(), wstart, now_s, (unsigned long long)r->gh_installation_id,
		        (unsigned long long)r->gh_check_run_id, r->sandboxed ? "true" : "false",
		        r->target_count > 0 ? "true" : "false", r->duration_ms, r->worktree_setup_ms, r->bwrap_setup_ms,
		        r->dep_install_ms, r->created_at, r->started_at ? r->started_at : r->created_at, r->finished_at,
		        ci_queue_depth(), r->wait_ms, r->priority, r->requeued ? "true" : "false", e_err,
		        g_ci.secrets.public_url, r->id, g_ci.secrets.public_url, r->id);
		for (int i = 0; i < r->step_count && i < MAX_CI_STEPS; i++) {
			const ci_step_result *sr = &r->step_results[i];
			fprintf(jf,
			        "%s{\"name\":\"%s\",\"status\":\"%s\",\"exitCode\":%d,\"durationMs\":%ld,"
			        "\"startedAtMs\":%lld,\"finishedAtMs\":%lld,\"targets\":",
			        i ? "," : "", sr->name, sr->status, sr->exit_code, sr->duration_ms, sr->started_at_ms,
			        sr->finished_at_ms);
			write_targets_json(jf, sr->targets, sr->target_count);
			fputc('}', jf);
		}
		fprintf(jf, "],\"targets\":");
		write_targets_json(jf, r->targets, r->target_count);
		fprintf(jf, ",\"stepResults\":[");
		for (int i = 0; i < r->step_count && i < MAX_CI_STEPS; i++) {
			const ci_step_result *sr = &r->step_results[i];
			fprintf(jf, "%s{\"name\":\"%s\",\"status\":\"%s\",\"exitCode\":%d,\"durationMs\":%ld}", i ? "," : "",
			        sr->name, sr->status, sr->exit_code, sr->duration_ms);
		}
		fprintf(jf, "]}\n");
		fclose(jf);
		(void)rename(jtmp, jp);
	}
	if (log_text) {
		FILE *lf = fopen(lp, "a");
		if (lf) {
			fputs(log_text, lf);
			fclose(lf);
		}
	}
	pthread_mutex_unlock(&g_ci_persist_mu);
}

static int report_gh_status(const ci_run *r, const char *state, const char *desc) {
	if (!r || !r->sha[0] || strlen(r->sha) != 40) return 0;
	const char *dis = getenv("HW_CI_DISABLE_GH_STATUS");
	if (dis && strcmp(dis, "1") == 0) return 0;
	char tok[1024] = "";
	if (g_ci.secrets.gh_token[0]) {
		snprintf(tok, sizeof(tok), "%s", g_ci.secrets.gh_token);
	} else {
		FILE *tp = popen("gh auth token 2>/dev/null", "r");
		if (!tp) return -1;
		if (fgets(tok, sizeof(tok), tp)) {
			size_t tl = strlen(tok);
			while (tl > 0 && (tok[tl - 1] == '\n' || tok[tl - 1] == '\r')) tok[--tl] = '\0';
		}
		pclose(tp);
	}
	if (!tok[0]) return 0;
	char e_desc[256];
	json_escape(desc ? desc : state, e_desc, sizeof(e_desc));
	char url[512], auth_hdr[1200], payload[768];
	snprintf(url, sizeof(url), "https://api.github.com/repos/%s/statuses/%s", r->repo, r->sha);
	snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", tok);
	snprintf(payload, sizeof(payload),
	         "{\"state\":\"%s\",\"context\":\"holywisp-ci\",\"description\":\"%s\",\"target_url\":\"%s/runs/%s\"}",
	         state, e_desc, g_ci.secrets.public_url, r->id);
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
		int dn = open("/dev/null", O_WRONLY);
		if (dn >= 0) {
			dup2(dn, STDERR_FILENO);
			close(dn);
		}
		close(pfd[1]);
		const char *argv[] = {"curl", "-sS",
		                      "-L",
		                      "-m",   "8",
		                      "-o",   "/dev/null",
		                      "-w",   "%{http_code}",
		                      "-X",   "POST",
		                      "-H",   auth_hdr,
		                      "-H",   "Accept: application/vnd.github+json",
		                      "-H",   "Content-Type: application/json",
		                      "-d",   payload,
		                      url,    NULL};
		execvp("curl", (char *const *)(uintptr_t)argv);
		_exit(127);
	}
	close(pfd[1]);
	char code_buf[32] = "";
	ssize_t rn = read(pfd[0], code_buf, sizeof(code_buf) - 1);
	close(pfd[0]);
	if (rn > 0) code_buf[rn] = '\0';
	int st = 0;
	if (waitpid(pid, &st, 0) < 0) return -1;
	int http_code = atoi(code_buf);
	if (!WIFEXITED(st) || WEXITSTATUS(st) != 0 || http_code < 200 || http_code >= 300) {
		char msg[256];
		snprintf(msg, sizeof(msg), "[holywisp-ci] ERROR: github commit status POST failed (state=%s http=%d rc=%d)\n",
		         state, http_code, WIFEXITED(st) ? WEXITSTATUS(st) : -1);
		persist_run_files(r, msg);
		return -1;
	}
	return 0;
}

// --- Pure C11 dlopen(libcurl.so.4) helper for GitHub Releases ---

typedef void hw_ci_curl;
typedef struct hw_ci_curl_slist hw_ci_curl_slist;
typedef size_t (*hw_ci_curl_write_fn)(char *ptr, size_t size, size_t nmemb, void *userdata);

enum {
	HW_CI_CURLE_OK = 0,
	HW_CI_CURLOPT_URL = 10002,
	HW_CI_CURLOPT_WRITEDATA = 10001,
	HW_CI_CURLOPT_POSTFIELDS = 10015,
	HW_CI_CURLOPT_HTTPHEADER = 10023,
	HW_CI_CURLOPT_USERAGENT = 10018,
	HW_CI_CURLOPT_CUSTOMREQUEST = 10036,
	HW_CI_CURLOPT_WRITEFUNCTION = 20011,
	HW_CI_CURLOPT_TIMEOUT = 13,
	HW_CI_CURLOPT_POST = 47,
	HW_CI_CURLOPT_POSTFIELDSIZE_LARGE = 30120,
	HW_CI_CURLINFO_RESPONSE_CODE = 0x200002,
};

typedef struct {
	void *handle;
	int loaded;
	int (*global_init)(long flags);
	hw_ci_curl *(*easy_init)(void);
	void (*easy_cleanup)(hw_ci_curl *c);
	int (*easy_setopt)(hw_ci_curl *c, int opt, ...);
	int (*easy_perform)(hw_ci_curl *c);
	int (*easy_getinfo)(hw_ci_curl *c, int info, ...);
	hw_ci_curl_slist *(*slist_append)(hw_ci_curl_slist *list, const char *s);
	void (*slist_free_all)(hw_ci_curl_slist *list);
} hw_ci_curl_api;

static pthread_once_t g_ci_curl_once = PTHREAD_ONCE_INIT;
static hw_ci_curl_api g_ci_curl;

static void ci_curl_load_once(void) {
	static const char *const libs[] = {"libcurl.so.4", "libcurl.so", NULL};
	void *h = NULL;
	for (int i = 0; libs[i]; i++) {
		h = dlopen(libs[i], RTLD_LAZY | RTLD_LOCAL);
		if (h) break;
	}
	if (!h) return;
#define CI_LOAD_SYM(field, sym)                    \
	do {                                           \
		void *fn = dlsym(h, #sym);                 \
		if (!fn) {                                 \
			dlclose(h);                            \
			return;                                \
		}                                          \
		memcpy(&g_ci_curl.field, &fn, sizeof(fn)); \
	} while (0)
	CI_LOAD_SYM(global_init, curl_global_init);
	CI_LOAD_SYM(easy_init, curl_easy_init);
	CI_LOAD_SYM(easy_cleanup, curl_easy_cleanup);
	CI_LOAD_SYM(easy_setopt, curl_easy_setopt);
	CI_LOAD_SYM(easy_perform, curl_easy_perform);
	CI_LOAD_SYM(easy_getinfo, curl_easy_getinfo);
	CI_LOAD_SYM(slist_append, curl_slist_append);
	CI_LOAD_SYM(slist_free_all, curl_slist_free_all);
#undef CI_LOAD_SYM
	g_ci_curl.handle = h;
	(void)g_ci_curl.global_init(3L);
	g_ci_curl.loaded = 1;
}

typedef struct {
	char *data;
	size_t len;
	size_t cap;
} ci_curl_buf;

static size_t ci_curl_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
	ci_curl_buf *b = (ci_curl_buf *)ud;
	size_t n = size * nmemb;
	if (!b || !b->data || b->cap == 0) return n;
	size_t avail = b->cap - 1 - b->len;
	if (n > avail) n = avail;
	if (n > 0) {
		memcpy(b->data + b->len, ptr, n);
		b->len += n;
		b->data[b->len] = '\0';
	}
	return size * nmemb;
}

static int ci_curl_request(const char *method, const char *url, const char *token, const char *content_type,
                           const void *body, size_t body_len, long timeout_s, char *resp_buf, size_t resp_cap,
                           long *http_code_out) {
	pthread_once(&g_ci_curl_once, ci_curl_load_once);
	if (!g_ci_curl.loaded) return -1;
	hw_ci_curl *c = g_ci_curl.easy_init();
	if (!c) return -1;
	ci_curl_buf cb = {resp_buf, 0, resp_cap};
	if (resp_buf && resp_cap > 0) resp_buf[0] = '\0';
	hw_ci_curl_slist *hdrs = NULL;
	hdrs = g_ci_curl.slist_append(hdrs, "Accept: application/vnd.github+json");
	hdrs = g_ci_curl.slist_append(hdrs, "X-GitHub-Api-Version: 2022-11-28");
	char auth_hdr[320];
	if (token && token[0]) {
		snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", token);
		hdrs = g_ci_curl.slist_append(hdrs, auth_hdr);
	}
	char ct_hdr[128];
	if (content_type && content_type[0]) {
		snprintf(ct_hdr, sizeof(ct_hdr), "Content-Type: %s", content_type);
		hdrs = g_ci_curl.slist_append(hdrs, ct_hdr);
	}
	g_ci_curl.easy_setopt(c, HW_CI_CURLOPT_URL, url);
	g_ci_curl.easy_setopt(c, HW_CI_CURLOPT_USERAGENT, "holywisp-ci/2.0");
	g_ci_curl.easy_setopt(c, HW_CI_CURLOPT_HTTPHEADER, hdrs);
	g_ci_curl.easy_setopt(c, HW_CI_CURLOPT_CUSTOMREQUEST, method);
	g_ci_curl.easy_setopt(c, HW_CI_CURLOPT_TIMEOUT, timeout_s > 0 ? timeout_s : 30L);
	g_ci_curl.easy_setopt(c, HW_CI_CURLOPT_WRITEFUNCTION, (hw_ci_curl_write_fn)ci_curl_write_cb);
	g_ci_curl.easy_setopt(c, HW_CI_CURLOPT_WRITEDATA, &cb);
	if (body && body_len > 0) {
		g_ci_curl.easy_setopt(c, HW_CI_CURLOPT_POSTFIELDS, body);
		g_ci_curl.easy_setopt(c, HW_CI_CURLOPT_POSTFIELDSIZE_LARGE, (long long)body_len);
	}
	int crc = g_ci_curl.easy_perform(c);
	long code = 0;
	if (crc == HW_CI_CURLE_OK) g_ci_curl.easy_getinfo(c, HW_CI_CURLINFO_RESPONSE_CODE, &code);
	if (http_code_out) *http_code_out = code;
	g_ci_curl.slist_free_all(hdrs);
	g_ci_curl.easy_cleanup(c);
	return crc == HW_CI_CURLE_OK ? 0 : -1;
}

static int ci_cmp_cstr(const void *a, const void *b) {
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int ci_url_encode_name(const char *src, char *dst, size_t cap) {
	static const char hex[] = "0123456789ABCDEF";
	size_t o = 0;
	for (const char *p = src; *p && o + 4 < cap; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			dst[o++] = (char)c;
		} else {
			dst[o++] = '%';
			dst[o++] = hex[(c >> 4) & 0xf];
			dst[o++] = hex[c & 0xf];
		}
	}
	dst[o] = '\0';
	return (int)o;
}

static uint64_t json_get_u64_in(const char *json, const char *key) {
	if (!json || !key) return 0;
	char pat[128];
	size_t klen = strlen(key);
	if (klen + 3 > sizeof(pat)) return 0;
	pat[0] = '"';
	memcpy(pat + 1, key, klen);
	pat[1 + klen] = '"';
	pat[2 + klen] = '\0';
	const char *p = strstr(json, pat);
	if (!p) return 0;
	p = strchr(p + klen + 2, ':');
	if (!p) return 0;
	p++;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
	if (!isdigit((unsigned char)*p)) return 0;
	return strtoull(p, NULL, 10);
}

static uint64_t ci_find_asset_id(const char *release_json, const char *filename) {
	if (!release_json || !filename || !filename[0]) return 0;
	const char *asec = strstr(release_json, "\"assets\"");
	if (!asec) return 0;
	const char *p = strchr(asec, '[');
	if (!p) return 0;
	char target[320];
	char target_sp[320];
	size_t flen = strlen(filename);
	if (flen + 10u > sizeof(target) || flen + 11u > sizeof(target_sp)) return 0;
	memcpy(target, "\"name\":\"", 8);
	memcpy(target + 8, filename, flen);
	target[8 + flen] = '"';
	target[9 + flen] = '\0';
	memcpy(target_sp, "\"name\": \"", 9);
	memcpy(target_sp + 9, filename, flen);
	target_sp[9 + flen] = '"';
	target_sp[10 + flen] = '\0';
	// Walk each object in the assets array and match both id and name within the same entry.
	while (*p && *p != ']') {
		const char *obj = strchr(p, '{');
		if (!obj) break;
		int depth = 1;
		const char *q = obj + 1;
		while (*q && depth > 0) {
			if (*q == '{')
				depth++;
			else if (*q == '}')
				depth--;
			q++;
		}
		size_t olen = (size_t)(q - obj);
		char *entry = malloc(olen + 1);
		if (!entry) return 0;
		memcpy(entry, obj, olen);
		entry[olen] = '\0';
		uint64_t found = 0;
		if (strstr(entry, target) || strstr(entry, target_sp)) {
			found = json_get_u64_in(entry, "id");
		}
		free(entry);
		if (found > 0) return found;
		p = q;
	}
	return 0;
}

static int ci_resolve_gh_token(const char *explicit_tok, char *out, size_t cap) {
	if (explicit_tok && explicit_tok[0]) {
		snprintf(out, cap, "%s", explicit_tok);
		return 0;
	}
	const char *env_tok = getenv("HW_CI_GH_TOKEN");
	if (env_tok && env_tok[0]) {
		snprintf(out, cap, "%s", env_tok);
		return 0;
	}
	FILE *tp = popen("gh auth token 2>/dev/null", "r");
	if (!tp) return -1;
	out[0] = '\0';
	if (fgets(out, (int)cap, tp)) {
		size_t tl = strlen(out);
		while (tl > 0 && (out[tl - 1] == '\n' || out[tl - 1] == '\r')) out[--tl] = '\0';
	}
	pclose(tp);
	return out[0] ? 0 : -1;
}

int hw_ci_compute_sha256sums(const char *assets_dir, char *out_sums_path, size_t out_cap) {
	if (!assets_dir || !assets_dir[0]) return -1;
	DIR *d = opendir(assets_dir);
	if (!d) return -1;
	char *names[128];
	int count = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL && count < 128) {
		if (de->d_name[0] == '.') continue;
		if (strcmp(de->d_name, "SHA256SUMS") == 0) continue;
		char fp[1024];
		snprintf(fp, sizeof(fp), "%s/%s", assets_dir, de->d_name);
		struct stat st;
		if (stat(fp, &st) != 0 || !S_ISREG(st.st_mode)) continue;
		names[count] = strdup(de->d_name);
		if (names[count]) count++;
	}
	closedir(d);
	if (count == 0) return 0;
	qsort(names, (size_t)count, sizeof(names[0]), ci_cmp_cstr);
	char sums_path[1024];
	snprintf(sums_path, sizeof(sums_path), "%s/SHA256SUMS", assets_dir);
	FILE *sf = fopen(sums_path, "w");
	if (!sf) {
		for (int i = 0; i < count; i++) free(names[i]);
		return -1;
	}
	int written = 0;
	uint8_t buf[65536];
	for (int i = 0; i < count; i++) {
		char fp[1024];
		snprintf(fp, sizeof(fp), "%s/%s", assets_dir, names[i]);
		FILE *f = fopen(fp, "rb");
		if (f) {
			hw_sha256_ctx ctx;
			hw_sha256_init(&ctx);
			size_t rn;
			while ((rn = fread(buf, 1, sizeof(buf), f)) > 0) {
				hw_sha256_update(&ctx, buf, rn);
			}
			fclose(f);
			uint8_t digest[HW_SHA256_LEN];
			hw_sha256_final(&ctx, digest);
			char hex[HW_SHA256_LEN * 2 + 1];
			hex_encode(digest, HW_SHA256_LEN, hex);
			fprintf(sf, "%s  %s\n", hex, names[i]);
			written++;
		}
		free(names[i]);
	}
	fclose(sf);
	if (out_sums_path && out_cap > 0) snprintf(out_sums_path, out_cap, "%s", sums_path);
	return written;
}

int hw_ci_release_github(const char *repo_full, const char *tag, const char *target_sha, const char *title,
                         const char *notes, const char *assets_dir, int prerelease, int dry_run, const char *gh_token,
                         char *err_buf, size_t err_cap) {
	if (!repo_full || !repo_full[0] || !tag || !tag[0]) {
		if (err_buf && err_cap) snprintf(err_buf, err_cap, "missing repo or tag");
		return -1;
	}
	if (assets_dir && assets_dir[0]) {
		char sums_path[1024] = "";
		if (hw_ci_compute_sha256sums(assets_dir, sums_path, sizeof(sums_path)) < 0) {
			if (err_buf && err_cap) snprintf(err_buf, err_cap, "failed to compute SHA256SUMS in %s", assets_dir);
			return -1;
		}
	}
	char tok[1024] = "";
	if (ci_resolve_gh_token(gh_token, tok, sizeof(tok)) != 0) {
		if (err_buf && err_cap) snprintf(err_buf, err_cap, "no GitHub token (set HW_CI_GH_TOKEN or gh auth login)");
		return -1;
	}
	if (dry_run) return 0;

	char *resp = calloc(1, 262144);
	if (!resp) {
		if (err_buf && err_cap) snprintf(err_buf, err_cap, "out of memory");
		return -1;
	}
	char url[1024];
	long code = 0;
	snprintf(url, sizeof(url), "https://api.github.com/repos/%s/releases/tags/%s", repo_full, tag);
	int rc = ci_curl_request("GET", url, tok, NULL, NULL, 0, 20, resp, 262144, &code);
	if (rc != 0) {
		if (err_buf && err_cap) snprintf(err_buf, err_cap, "libcurl GET %s failed", url);
		free(resp);
		return -1;
	}

	char e_title[512], e_notes[4096], e_tag[128], e_sha[64];
	json_escape(title && title[0] ? title : tag, e_title, sizeof(e_title));
	json_escape(notes ? notes : "", e_notes, sizeof(e_notes));
	json_escape(tag, e_tag, sizeof(e_tag));
	json_escape(target_sha ? target_sha : "", e_sha, sizeof(e_sha));

	char payload[8192];
	if (target_sha && target_sha[0]) {
		snprintf(payload, sizeof(payload),
		         "{\"tag_name\":\"%s\",\"target_commitish\":\"%s\",\"name\":\"%s\",\"body\":\"%s\","
		         "\"prerelease\":%s,\"draft\":false}",
		         e_tag, e_sha, e_title, e_notes, prerelease ? "true" : "false");
	} else {
		snprintf(payload, sizeof(payload),
		         "{\"tag_name\":\"%s\",\"name\":\"%s\",\"body\":\"%s\",\"prerelease\":%s,\"draft\":false}", e_tag,
		         e_title, e_notes, prerelease ? "true" : "false");
	}

	uint64_t rel_id = 0;
	char *existing_assets_json = NULL;
	if (code == 200) {
		rel_id = json_get_u64_in(resp, "id");
		existing_assets_json = strdup(resp);
		snprintf(url, sizeof(url), "https://api.github.com/repos/%s/releases/%llu", repo_full,
		         (unsigned long long)rel_id);
		long pcode = 0;
		if (ci_curl_request("PATCH", url, tok, "application/json", payload, strlen(payload), 20, resp, 262144,
		                    &pcode) != 0 ||
		    pcode < 200 || pcode >= 300) {
			if (err_buf && err_cap) snprintf(err_buf, err_cap, "PATCH release %s failed (http=%ld)", tag, pcode);
			free(existing_assets_json);
			free(resp);
			return -1;
		}
	} else if (code == 404) {
		snprintf(url, sizeof(url), "https://api.github.com/repos/%s/releases", repo_full);
		long pcode = 0;
		if (ci_curl_request("POST", url, tok, "application/json", payload, strlen(payload), 20, resp, 262144, &pcode) !=
		        0 ||
		    pcode < 200 || pcode >= 300) {
			if (err_buf && err_cap) snprintf(err_buf, err_cap, "POST release %s failed (http=%ld)", tag, pcode);
			free(resp);
			return -1;
		}
		rel_id = json_get_u64_in(resp, "id");
	} else {
		if (err_buf && err_cap) snprintf(err_buf, err_cap, "GET release %s failed (http=%ld)", tag, code);
		free(resp);
		return -1;
	}

	if (rel_id == 0) {
		if (err_buf && err_cap) snprintf(err_buf, err_cap, "release %s response missing id", tag);
		free(existing_assets_json);
		free(resp);
		return -1;
	}

	if (assets_dir && assets_dir[0]) {
		DIR *d = opendir(assets_dir);
		if (!d) {
			if (err_buf && err_cap) snprintf(err_buf, err_cap, "cannot open assets dir %s", assets_dir);
			free(existing_assets_json);
			free(resp);
			return -1;
		}
		struct dirent *de;
		while ((de = readdir(d)) != NULL) {
			if (de->d_name[0] == '.') continue;
			char fp[1024];
			snprintf(fp, sizeof(fp), "%s/%s", assets_dir, de->d_name);
			struct stat st;
			if (stat(fp, &st) != 0 || !S_ISREG(st.st_mode)) continue;
			if (existing_assets_json) {
				uint64_t old_id = ci_find_asset_id(existing_assets_json, de->d_name);
				if (old_id > 0) {
					snprintf(url, sizeof(url), "https://api.github.com/repos/%s/releases/assets/%llu", repo_full,
					         (unsigned long long)old_id);
					long dcode = 0;
					(void)ci_curl_request("DELETE", url, tok, NULL, NULL, 0, 20, resp, 262144, &dcode);
				}
			}
			FILE *f = fopen(fp, "rb");
			if (!f) continue;
			size_t fsz = (size_t)st.st_size;
			uint8_t *fbuf = malloc(fsz > 0 ? fsz : 1);
			if (!fbuf) {
				fclose(f);
				closedir(d);
				if (err_buf && err_cap) snprintf(err_buf, err_cap, "OOM reading %s", de->d_name);
				free(existing_assets_json);
				free(resp);
				return -1;
			}
			size_t rn = fsz > 0 ? fread(fbuf, 1, fsz, f) : 0;
			fclose(f);
			char enc_name[320];
			ci_url_encode_name(de->d_name, enc_name, sizeof(enc_name));
			snprintf(url, sizeof(url), "https://uploads.github.com/repos/%s/releases/%llu/assets?name=%s", repo_full,
			         (unsigned long long)rel_id, enc_name);
			long ucode = 0;
			int urc = ci_curl_request("POST", url, tok, "application/octet-stream", fbuf, rn, 120, resp, 262144,
			                          &ucode);
			free(fbuf);
			if (urc != 0 || ucode < 200 || ucode >= 300) {
				if (err_buf && err_cap)
					snprintf(err_buf, err_cap, "upload asset %s failed (http=%ld)", de->d_name, ucode);
				closedir(d);
				free(existing_assets_json);
				free(resp);
				return -1;
			}
		}
		closedir(d);
	}
	free(existing_assets_json);
	free(resp);
	return 0;
}

// The Zig toolchain the cross builds use. It is pinned exactly: Zig 0.17.1 fails the
// darwin-x64 (x86_64-macos) and win32-x64 (x86_64-windows-gnu) cross builds of this
// tree, while 0.16.0 builds all six release targets. A toolchain that is not the pinned
// one is not used at all, so a newer Zig on the box cannot silently produce a broken
// cross build.
//
// The toolchain is cached, not fetched per run: the version is looked for in the cache
// directory first, then on PATH, and a download is only done when neither has it. The
// cached copy is what the next run uses, so a run never re-downloads a toolchain it
// already has.
#define HW_CI_ZIG_VERSION   "0.16.0"
#define HW_CI_ZIG_CACHE_DIR "/var/tmp/holywisp-ci/zig"

// The version of the toolchain at `path`, into `ver` (cap bytes). Returns 0 on success.
static int ci_zig_version_at(const char *path, char *ver, size_t cap) {
	if (!path || !path[0]) return -1;
	const char *argv[] = {path, "version", NULL};
	char vout[128] = "";
	extern char **environ;
	if (run_exec_capture(NULL, argv, (const char *const *)environ, 0, vout, sizeof(vout), NULL) != 0) return -1;
	char *nl = strchr(vout, '\n');
	if (nl) *nl = '\0';
	char *v = vout;
	while (*v == ' ') v++;
	snprintf(ver, cap, "%s", v);
	return 0;
}

// Copy a path into a buffer that may be smaller than the path. Returns 0 when the path
// did not fit, so a caller never gets a truncated path it would then use.
static int ci_copy_path(char *dst, size_t dst_cap, const char *src) {
	if (!dst || dst_cap == 0 || !src) return -1;
	size_t n = strlen(src);
	if (n >= dst_cap) {
		dst[0] = '\0';
		return -1;
	}
	memcpy(dst, src, n + 1);
	return 0;
}

// The pinned Zig toolchain, from the cache if it is there and from PATH otherwise. The
// path is written to `out` and 1 is returned when a toolchain of the pinned version was
// found, 0 when none was.
static int ci_zig_toolchain(char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	char ver[128] = "";

	// The cache first: a toolchain that was already fetched is used as it is.
	char cached[1032];
	snprintf(cached, sizeof(cached), "%s/zig-%s/zig", HW_CI_ZIG_CACHE_DIR, HW_CI_ZIG_VERSION);
	if (file_exists(cached) && ci_zig_version_at(cached, ver, sizeof(ver)) == 0 &&
	    strcmp(ver, HW_CI_ZIG_VERSION) == 0) {
		if (ci_copy_path(out, cap, cached) != 0) return 0;
		return 1;
	}

	// Then PATH.
	char onpath[1024] = "";
	if (find_in_path("zig", onpath, sizeof(onpath)) && ci_zig_version_at(onpath, ver, sizeof(ver)) == 0) {
		if (strcmp(ver, HW_CI_ZIG_VERSION) == 0) {
			if (ci_copy_path(out, cap, onpath) != 0) return 0;
			return 1;
		}
		// A different version is on PATH. It is not used for a cross build, and it is
		// not an error either: the cache may still have the pinned one.
	}

	// And the cache is filled from the pinned release, once, and then reused.
	const char *dl_dir = HW_CI_ZIG_CACHE_DIR;
	mkdir_p(dl_dir);
	char ver_dir[1024];
	snprintf(ver_dir, sizeof(ver_dir), "%s/zig-%s", dl_dir, HW_CI_ZIG_VERSION);
	mkdir_p(ver_dir);
	char archive[1024];
	snprintf(archive, sizeof(archive), "%s/zig-%s.tar.xz", dl_dir, HW_CI_ZIG_VERSION);
	if (!file_exists(archive)) {
		char url[1024];
		snprintf(url, sizeof(url), "https://ziglang.org/download/%s/zig-x86_64-linux-%s.tar.xz", HW_CI_ZIG_VERSION,
		         HW_CI_ZIG_VERSION);
		const char *dl_argv[] = {"curl", "-fsSL", "--retry", "3", "-o", archive, url, NULL};
		extern char **environ;
		if (run_exec_capture(NULL, dl_argv, (const char *const *)environ, 0, NULL, 0, NULL) != 0) {
			(void)unlink(archive);
			return 0;
		}
	}
	char tar_argv[1024];
	snprintf(tar_argv, sizeof(tar_argv), "%s/zig-%s", dl_dir, HW_CI_ZIG_VERSION);
	const char *x_argv[] = {"tar", "-xJf", archive, "-C", tar_argv, "--strip-components=1", NULL};
	extern char **environ;
	if (run_exec_capture(NULL, x_argv, (const char *const *)environ, 0, NULL, 0, NULL) != 0) return 0;
	// The archive unpacks into a directory named zig-<version>-x86_64-linux-<version>.
	char real[1024];
	snprintf(real, sizeof(real), "%s/zig-%s-x86_64-linux-%s/zig", dl_dir, HW_CI_ZIG_VERSION, HW_CI_ZIG_VERSION);
	if (file_exists(real)) {
		if (ci_copy_path(cached, sizeof(cached), real) != 0) return 0;
	} else {
		snprintf(cached, sizeof(cached), "%s/zig", tar_argv);
	}
	if (file_exists(cached) && ci_zig_version_at(cached, ver, sizeof(ver)) == 0 &&
	    strcmp(ver, HW_CI_ZIG_VERSION) == 0) {
		if (ci_copy_path(out, cap, cached) != 0) return 0;
		return 1;
	}
	return 0;
}

static int run_cross_target(const char *run_id, const char *target, const char *const envp[], char *log_buf,
                            size_t log_cap, long *dur_ms) {
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	char out_dir[768], src_path[800], bin_path[800], wine_dir[768], zig_bin[512] = "";
	char out_root[448], wine_root[448], run_out_parent[640];
	ci_out_root(out_root, sizeof(out_root));
	ci_wine_root(wine_root, sizeof(wine_root));
	snprintf(run_out_parent, sizeof(run_out_parent), "%s/%s", out_root, run_id);
	snprintf(out_dir, sizeof(out_dir), "%s/%s", run_out_parent, target);
	snprintf(wine_dir, sizeof(wine_dir), "%s/%s", wine_root, run_id);
	mkdir_p(out_dir);
	(void)hw_ci_touch_dir_lease(run_out_parent, run_id);
	snprintf(src_path, sizeof(src_path), "%s/probe.c", out_dir);
	FILE *sf = fopen(src_path, "w");
	if (!sf) return -1;
	fputs("#include <stdio.h>\nint main(void){puts(\"hw-ci-ok\");return 0;}\n", sf);
	fclose(sf);

	int have_zig = ci_zig_toolchain(zig_bin, sizeof(zig_bin));
	int rc = -1;
	if (strcmp(target, "linux-x64") == 0) {
		snprintf(bin_path, sizeof(bin_path), "%s/probe", out_dir);
		const char *cargv[] = {"cc", "-O2", "-o", bin_path, src_path, NULL};
		rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
	} else if (strcmp(target, "windows-x64") == 0) {
		snprintf(bin_path, sizeof(bin_path), "%s/probe.exe", out_dir);
		char mingw_bin[256] = "", wine_bin[256] = "";
		if (find_in_path("x86_64-w64-mingw32-gcc", mingw_bin, sizeof(mingw_bin))) {
			const char *cargv[] = {"x86_64-w64-mingw32-gcc", "-O2", "-o", bin_path, src_path, NULL};
			rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
		} else if (have_zig) {
			const char *cargv[] = {zig_bin, "cc", "-target", "x86_64-windows-gnu", "-O2", "-o", bin_path, src_path, NULL};
			rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
		}
		if (rc == 0 && (find_in_path("wine", wine_bin, sizeof(wine_bin)) ||
		                find_in_path("wine64", wine_bin, sizeof(wine_bin)))) {
			const char *wine_prefix = "/var/tmp/holywisp-ci/wine-prefix";
			const char *wine_home = "/var/tmp/holywisp-ci/wine-home";
			mkdir_p(wine_prefix);
			mkdir_p(wine_home);
			char work_root[448], xdg_dir[640], xdg_err[512] = "";
			ci_work_dir(work_root, sizeof(work_root));
			if (hw_ci_prepare_wine_runtime_dir(work_root, run_id, xdg_dir, sizeof(xdg_dir), xdg_err, sizeof(xdg_err)) !=
			    0) {
				if (log_buf && log_cap) {
					size_t ul = strlen(log_buf);
					snprintf(log_buf + ul, log_cap - ul, "%s", xdg_err);
				}
				rc = 1;
			} else {
				char sys_reg[512];
				snprintf(sys_reg, sizeof(sys_reg), "%s/system.reg", wine_prefix);
				char wp_env[560], wh_env[560], xdg_env[672];
				snprintf(wp_env, sizeof(wp_env), "WINEPREFIX=%s", wine_prefix);
				snprintf(wh_env, sizeof(wh_env), "HOME=%s", wine_home);
				snprintf(xdg_env, sizeof(xdg_env), "XDG_RUNTIME_DIR=%s", xdg_dir);
				const char *wenv[] = {
				    "PATH=/usr/local/bin:/usr/bin:/bin", wp_env, wh_env, xdg_env, "WINEDEBUG=-all", "DISPLAY=", NULL};
				if (!file_exists(sys_reg)) {
					const char *boot_argv[] = {"wineboot", "--init", NULL};
					(void)run_exec_capture(out_dir, boot_argv, wenv, 0, NULL, 0, NULL);
				}
				const char *wargv[] = {"wine", bin_path, NULL};
				char wlog[4096] = "";
				int wrc = run_exec_capture(out_dir, wargv, wenv, 0, wlog, sizeof(wlog), NULL);
				if (wrc != 0 && (strstr(wlog, "c0000135") != NULL || strstr(wlog, "kernel32.dll") != NULL)) {
					// Stale or arch-mismatched shared wine prefix (for example after a wine upgrade):
					// recreate it cleanly once with the valid XDG_RUNTIME_DIR and retry.
					(void)ci_rm_rf(wine_prefix);
					mkdir_p(wine_prefix);
					const char *boot_argv[] = {"wineboot", "--init", NULL};
					(void)run_exec_capture(out_dir, boot_argv, wenv, 0, NULL, 0, NULL);
					wlog[0] = '\0';
					wrc = run_exec_capture(out_dir, wargv, wenv, 0, wlog, sizeof(wlog), NULL);
				}
				if (log_buf && log_cap) {
					size_t ul = strlen(log_buf);
					snprintf(log_buf + ul, log_cap - ul, "[wine] exit=%d %s\n", wrc, wlog);
				}
				rc = (wrc == 0 && strstr(wlog, "hw-ci-ok") != NULL) ? 0 : 1;
				(void)ci_rm_rf(xdg_dir);
			}
		}
	} else if (have_zig && strcmp(target, "windows-arm64") == 0) {
		snprintf(bin_path, sizeof(bin_path), "%s/probe.exe", out_dir);
		const char *cargv[] = {zig_bin, "cc", "-target", "aarch64-windows-gnu", "-O2", "-o", bin_path, src_path, NULL};
		rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
	} else if (have_zig && strcmp(target, "linux-arm64") == 0) {
		snprintf(bin_path, sizeof(bin_path), "%s/probe", out_dir);
		const char *cargv[] = {zig_bin, "cc", "-target", "aarch64-linux-gnu", "-O2", "-o", bin_path, src_path, NULL};
		rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
	} else if (have_zig && strcmp(target, "macos-x64") == 0) {
		snprintf(bin_path, sizeof(bin_path), "%s/probe", out_dir);
		const char *cargv[] = {zig_bin, "cc", "-target", "x86_64-macos", "-O2", "-o", bin_path, src_path, NULL};
		rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
	} else if (have_zig && strcmp(target, "macos-arm64") == 0) {
		snprintf(bin_path, sizeof(bin_path), "%s/probe", out_dir);
		const char *cargv[] = {zig_bin, "cc", "-target", "aarch64-macos", "-O2", "-o", bin_path, src_path, NULL};
		rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
	} else if (have_zig && strcmp(target, "ios-arm64") == 0) {
		const char *ios_sdk = getenv("IPHONEOS_SDK_ROOT");
		if (ios_sdk && ios_sdk[0] && ci_is_dir(ios_sdk)) {
			snprintf(bin_path, sizeof(bin_path), "%s/probe", out_dir);
			const char *cargv[] = {zig_bin, "cc",  "-target", "aarch64-ios", "-isysroot",
			                       ios_sdk, "-O2", "-o",      bin_path,      src_path, NULL};
			rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
		} else {
			char ios_src[800];
			snprintf(ios_src, sizeof(ios_src), "%s/ios_probe.c", out_dir);
			FILE *isf = fopen(ios_src, "w");
			if (isf) {
				fputs("int hw_ci_ios_probe(void){return 0;}\n", isf);
				fclose(isf);
			}
			snprintf(bin_path, sizeof(bin_path), "%s/probe.o", out_dir);
			const char *cargv[] = {zig_bin, "cc", "-target", "aarch64-ios", "-ffreestanding",
			                       "-O2",   "-c", "-o",      bin_path,      ios_src, NULL};
			rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
			if (rc == 0 && log_buf && log_cap) {
				size_t ul = strlen(log_buf);
				snprintf(log_buf + ul, log_cap - ul,
				         "[ios-arm64] freestanding Mach-O arm64 object ok (set IPHONEOS_SDK_ROOT for full link)\n");
			}
		}
	} else if (have_zig && strcmp(target, "android-arm64") == 0) {
		snprintf(bin_path, sizeof(bin_path), "%s/probe", out_dir);
		const char *cargv[] = {zig_bin, "cc", "-target", "aarch64-linux-musl", "-static",
		                       "-O2",   "-o", bin_path,  src_path,             NULL};
		rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
		if (rc == 0) {
			const char *armd_exec = getenv("HW_CI_ARMD_EXEC");
			const char *armd_host = getenv("HW_CI_ARMD_HOST");
			if (!armd_host || !armd_host[0]) armd_host = "127.0.0.1";
			const char *armd_port_str = getenv("HW_CI_ARMD_PORT");
			if (!armd_port_str || !armd_port_str[0]) armd_port_str = "9477";
			const char *armd_key_env = getenv("HW_CI_ARMD_KEY");
			char armctl[256] = "";
			const char *home = getenv("HOME");
			char key_path[512] = "";
			if (armd_key_env && armd_key_env[0]) {
				snprintf(key_path, sizeof(key_path), "%s", armd_key_env);
			} else if (home && home[0]) {
				snprintf(key_path, sizeof(key_path), "%s/.config/holywisp-armd.key", home);
			}
			if (armd_exec && strcmp(armd_exec, "1") == 0 && find_in_path("holywisp-armctl", armctl, sizeof(armctl)) &&
			    key_path[0] && file_exists(key_path)) {
				char alog[4096] = "";
				const char *aargv[] = {armctl, "--host", armd_host, "--port", armd_port_str, "--key-file", key_path,
				                       "--src",  out_dir,   "--out",  out_dir,       "--job",      "hw-ci-probe",
				                       "--cmd",  "./probe", NULL};
				int arc = run_exec_capture(out_dir, aargv, envp, 0, alog, sizeof(alog), NULL);
				if (log_buf && log_cap) {
					size_t ul = strlen(log_buf);
					snprintf(log_buf + ul, log_cap - ul, "[armd] host=%s:%s exit=%d %s\n", armd_host, armd_port_str,
					         arc, alog);
				}
				rc = (arc == 0 && strstr(alog, "hw-ci-ok") != NULL) ? 0 : 1;
			}
		}
	} else if (have_zig && strcmp(target, "android-x64") == 0) {
		snprintf(bin_path, sizeof(bin_path), "%s/probe", out_dir);
		const char *cargv[] = {zig_bin, "cc", "-target", "x86_64-linux-musl", "-static",
		                       "-O2",   "-o", bin_path,  src_path,            NULL};
		rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
	} else if (log_buf && log_cap) {
		snprintf(log_buf, log_cap, "[cross:%s] toolchain unavailable\n", target);
	}

	if (rc == 0) {
		char flog[2048] = "";
		const char *fargv[] = {"file", bin_path, NULL};
		(void)run_exec_capture(NULL, fargv, envp, 0, flog, sizeof(flog), NULL);
		if (log_buf && log_cap) {
			size_t ul = strlen(log_buf);
			snprintf(log_buf + ul, log_cap - ul, "[file] %s", flog);
		}
	}
	const char *rm_out[] = {"rm", "-rf", out_dir, wine_dir, NULL};
	(void)run_exec_capture(NULL, rm_out, envp, 0, NULL, 0, NULL);
	(void)rmdir(run_out_parent);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	if (dur_ms) *dur_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
	return rc;
}

typedef struct {
	const char *run_id;
	const char *target;
	const char *const *envp;
	int rc;
	long dur_ms;
	char log[8192];
} cross_job;

static void *cross_job_thread(void *arg) {
	cross_job *j = (cross_job *)arg;
	j->log[0] = '\0';
	j->rc = run_cross_target(j->run_id, j->target, j->envp, j->log, sizeof(j->log), &j->dur_ms);
	return NULL;
}

// Copy a bounded log excerpt into a fixed target summary slot with an explicit truncation marker.
static void copy_log_excerpt(char *dst, size_t dst_cap, const char *src) {
	if (!dst || dst_cap == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	size_t len = strlen(src);
	if (len < dst_cap) {
		memcpy(dst, src, len + 1);
		return;
	}
	static const char marker[] = "...[truncated]";
	const size_t mlen = sizeof(marker) - 1;
	if (dst_cap > mlen) {
		size_t keep = dst_cap - 1 - mlen;
		memcpy(dst, src, keep);
		memcpy(dst + keep, marker, mlen + 1);
	} else {
		memcpy(dst, src, dst_cap - 1);
		dst[dst_cap - 1] = '\0';
	}
}

static int run_s22_ci_step(const hw_ci_repo *repo, const char *run_id, const char *cwd, char *log_buf, size_t log_cap,
                           long *dur_ms, ci_step_result *sr_out, ci_run *run_out) {
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	int rc = 1;
	char script_path[1024];
	int sn = snprintf(script_path, sizeof(script_path), "%s/scripts/hw-s22-ci.sh", cwd ? cwd : "");
	if (sn < 0 || (size_t)sn >= sizeof(script_path) || !file_exists(script_path)) {
		if (log_buf && log_cap) {
			snprintf(log_buf, log_cap, "[cross:arm64-s22] scripts/hw-s22-ci.sh not found in %s (repo=%s)\n",
			         cwd ? cwd : "", (repo && repo->slug) ? repo->slug : "unknown");
		}
		goto done;
	}

	char zig_bin[512] = "";
	int have_zig = ci_zig_toolchain(zig_bin, sizeof(zig_bin));
	if (!have_zig) have_zig = find_in_path("zig", zig_bin, sizeof(zig_bin));
	if (!have_zig) {
		if (log_buf && log_cap) {
			snprintf(log_buf, log_cap, "[cross:arm64-s22] zig toolchain unavailable\n");
		}
		goto done;
	}

	char s22_serial[128] = "";
	int have_local_dev = ci_probe_adb_device(s22_serial, sizeof(s22_serial));
	const char *s22_host = getenv("HW_S22_HOST");
	if (!have_local_dev && (!s22_host || !s22_host[0])) {
		if (log_buf && log_cap) {
			snprintf(log_buf, log_cap, "[cross:arm64-s22] no attached ADB device (set HW_S22_HOST or attach phone)\n");
		}
		goto done;
	}

	// Host-side execution so USB/TCP 127.0.0.1:5037 ADB is reachable, with isolated temp/zig dirs
	// and scrubbed environment (no secrets/tokens) cleaned up strictly on return.
	char out_root[448], run_out_parent[640], iso_tmp[704], zig_local[768], zig_global[768];
	ci_out_root(out_root, sizeof(out_root));
	snprintf(run_out_parent, sizeof(run_out_parent), "%s/%s", out_root, run_id);
	snprintf(iso_tmp, sizeof(iso_tmp), "%s/arm64-s22-tmp", run_out_parent);
	snprintf(zig_local, sizeof(zig_local), "%s/zig-local", iso_tmp);
	snprintf(zig_global, sizeof(zig_global), "%s/zig-global", iso_tmp);
	mkdir_p(zig_local);
	mkdir_p(zig_global);
	(void)hw_ci_touch_dir_lease(run_out_parent, run_id);

	const char *s22_env[20];
	char s22_back[20][1024];
	size_t ne = 0;
	const char *home = getenv("HOME");
	const char *cur_path = getenv("PATH");
	snprintf(s22_back[ne], sizeof(s22_back[ne]), "PATH=%s",
	         (cur_path && cur_path[0]) ? cur_path : "/usr/local/bin:/usr/bin:/bin");
	s22_env[ne] = s22_back[ne];
	ne++;
	static const char *const keep_vars[] = {"HOME", "USER", "LANG", "LC_ALL", "TERM", "HW_S22_HOST",
	                                        "HW_S22_TRANSPORT", "ADB_SERVER_SOCKET", "ANDROID_ADB_SERVER_PORT"};
	for (size_t i = 0; i < sizeof(keep_vars) / sizeof(keep_vars[0]) && ne + 6 < 20; i++) {
		const char *v = getenv(keep_vars[i]);
		if (v && v[0]) {
			snprintf(s22_back[ne], sizeof(s22_back[ne]), "%s=%s", keep_vars[i], v);
			s22_env[ne] = s22_back[ne];
			ne++;
		}
	}
	if ((!home || !home[0]) && ne + 5 < 20) {
		snprintf(s22_back[ne], sizeof(s22_back[ne]), "HOME=%s", iso_tmp);
		s22_env[ne] = s22_back[ne];
		ne++;
	}
	snprintf(s22_back[ne], sizeof(s22_back[ne]), "TMPDIR=%s", iso_tmp);
	s22_env[ne] = s22_back[ne];
	ne++;
	snprintf(s22_back[ne], sizeof(s22_back[ne]), "ZIG_LOCAL_CACHE_DIR=%s", zig_local);
	s22_env[ne] = s22_back[ne];
	ne++;
	snprintf(s22_back[ne], sizeof(s22_back[ne]), "ZIG_GLOBAL_CACHE_DIR=%s", zig_global);
	s22_env[ne] = s22_back[ne];
	ne++;
	snprintf(s22_back[ne], sizeof(s22_back[ne]), "HW_S22_CC=%s", zig_bin);
	s22_env[ne] = s22_back[ne];
	ne++;
	if (have_local_dev && s22_serial[0] && ne + 1 < 20) {
		snprintf(s22_back[ne], sizeof(s22_back[ne]), "HW_S22_SERIAL=%s", s22_serial);
		s22_env[ne] = s22_back[ne];
		ne++;
	}
	s22_env[ne] = NULL;

	const char *tests_arg = getenv("HW_S22_TESTS");
	if (!tests_arg || !tests_arg[0]) tests_arg = "all";
	const char *argv[] = {"/bin/sh", script_path, "--repo-dir", cwd, "--tests", tests_arg, NULL};
	rc = run_exec_capture(cwd, argv, s22_env, 0, log_buf, log_cap, NULL);

	(void)ci_rm_rf(iso_tmp);
	(void)rmdir(run_out_parent);

done:
	clock_gettime(CLOCK_MONOTONIC, &t1);
	long d = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
	if (dur_ms) *dur_ms = d;
	ci_target_result tr;
	memset(&tr, 0, sizeof(tr));
	snprintf(tr.name, sizeof(tr.name), "arm64-s22");
	snprintf(tr.status, sizeof(tr.status), "%s", rc == 0 ? "success" : "failure");
	tr.exit_code = rc;
	tr.duration_ms = d;
	if (log_buf) copy_log_excerpt(tr.log, sizeof(tr.log), log_buf);
	if (sr_out && sr_out->target_count < MAX_CI_TARGETS) sr_out->targets[sr_out->target_count++] = tr;
	if (run_out && run_out->target_count < MAX_CI_TARGETS) run_out->targets[run_out->target_count++] = tr;
	return rc;
}

static int run_ci_step(const hw_ci_repo *repo, const hw_ci_runner_cfg *rcfg, const char *run_id, const char *cwd,
                       const char *step, int use_bwrap, const ci_ro_bind *ro_binds, size_t n_ro_binds,
                       const char *const envp[], char *log_buf, size_t log_cap, long *dur_ms, ci_step_result *sr_out,
                       ci_run *run_out) {
	// Approval gate for destructive steps (e.g. infra Ansible apply).
	int is_gated = (strncmp(step, "gated:", 6) == 0) ||
	               (rcfg && rcfg->approval_required && (strcmp(step, "apply") == 0 || strcmp(step, "deploy") == 0));
	if (is_gated) {
		const char *provided = getenv("HW_CI_APPROVAL_INPUT");
		if (!hw_ci_check_approval(g_ci.secrets.approval_token, provided)) {
			if (dur_ms) *dur_ms = 0;
			if (log_buf && log_cap)
				snprintf(log_buf, log_cap, "[holywisp-ci] DENIED: step '%s' requires a matching HW_CI_APPROVAL_TOKEN\n",
				         step);
			return 1;
		}
		if (strncmp(step, "gated:", 6) == 0) step += 6;
	}
	// Credential gate: fail fast with the exact missing secret name rather than running unauthenticated.
	if (strcmp(step, "sign") == 0 && !g_ci.secrets.signing_cert[0]) {
		if (dur_ms) *dur_ms = 0;
		if (log_buf && log_cap)
			snprintf(log_buf, log_cap,
			         "[holywisp-ci] BLOCKED: step 'sign' requires HW_CI_SIGNING_CERT in secrets.env\n");
		return 1;
	}
	if (strcmp(step, "aws-deploy") == 0 && (!g_ci.secrets.aws_key_id[0] || !g_ci.secrets.aws_secret_key[0])) {
		if (dur_ms) *dur_ms = 0;
		if (log_buf && log_cap)
			snprintf(log_buf, log_cap,
			         "[holywisp-ci] BLOCKED: step 'aws-deploy' requires HW_CI_AWS_ACCESS_KEY_ID and "
			         "HW_CI_AWS_SECRET_ACCESS_KEY in secrets.env\n");
		return 1;
	}
	// Prefer explicit per-step commands from .holywisp-ci.json ("commands") over hardcoded/npm fallbacks.
	const char *custom_cmd = hw_ci_runner_cfg_get_cmd(rcfg, step);
	if (custom_cmd) {
		const char *argv[] = {"sh", "-c", custom_cmd, NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (strcmp(step, "release") == 0) {
		if (dur_ms) *dur_ms = 0;
		if (log_buf && log_cap)
			snprintf(log_buf, log_cap,
			         "[holywisp-ci] ERROR: no \"release\" command configured in .holywisp-ci.json for %s\n",
			         repo->full_name);
		return 1;
	}
	if (strcmp(step, "publish") == 0 || strcmp(step, "pm:publish") == 0) {
		const char *pm_dir = (rcfg && rcfg->pm_package_dir[0]) ? rcfg->pm_package_dir : ".";
		const char *argv[] = {"holywisp", "pm", "publish", pm_dir, "--json", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (strcmp(step, "arm64-s22") == 0) {
		return run_s22_ci_step(repo, run_id, cwd, log_buf, log_cap, dur_ms, sr_out, run_out);
	}
	if (strncmp(step, "cross:", 6) == 0) {
		const char *tgt = step + 6;
		if (strcmp(tgt, "arm64-s22") == 0) {
			return run_s22_ci_step(repo, run_id, cwd, log_buf, log_cap, dur_ms, sr_out, run_out);
		}
		if (strcmp(tgt, "all") == 0) {
			static const char *const all_tgts[] = {"linux-x64",   "linux-arm64", "windows-x64",
			                                       "windows-arm64", "macos-x64", "macos-arm64",
			                                       "ios-arm64",   "android-arm64", "android-x64"};
			const size_t n = sizeof(all_tgts) / sizeof(all_tgts[0]);
			struct timespec t0, t1;
			clock_gettime(CLOCK_MONOTONIC, &t0);
			cross_job jobs[9];
			pthread_t tids[9];
			for (size_t i = 0; i < n; i++) {
				memset(&jobs[i], 0, sizeof(jobs[i]));
				jobs[i].run_id = run_id;
				jobs[i].target = all_tgts[i];
				jobs[i].envp = envp;
				pthread_create(&tids[i], NULL, cross_job_thread, &jobs[i]);
			}
			int overall = 0;
			for (size_t i = 0; i < n; i++) {
				pthread_join(tids[i], NULL);
				if (log_buf && log_cap) {
					size_t ul = strlen(log_buf);
					snprintf(log_buf + ul, log_cap - ul, "[cross:%s] exit=%d ms=%ld\n%s", all_tgts[i], jobs[i].rc,
					         jobs[i].dur_ms, jobs[i].log);
				}
				ci_target_result tr;
				memset(&tr, 0, sizeof(tr));
				snprintf(tr.name, sizeof(tr.name), "%s", all_tgts[i]);
				snprintf(tr.status, sizeof(tr.status), "%s", jobs[i].rc == 0 ? "success" : "failure");
				tr.exit_code = jobs[i].rc;
				tr.duration_ms = jobs[i].dur_ms;
				copy_log_excerpt(tr.log, sizeof(tr.log), jobs[i].log);
				if (sr_out && sr_out->target_count < MAX_CI_TARGETS) sr_out->targets[sr_out->target_count++] = tr;
				if (run_out && run_out->target_count < MAX_CI_TARGETS) run_out->targets[run_out->target_count++] = tr;
				if (jobs[i].rc != 0) overall = jobs[i].rc;
			}
			clock_gettime(CLOCK_MONOTONIC, &t1);
			if (dur_ms) *dur_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
			return overall;
		}
		int trc = run_cross_target(run_id, tgt, envp, log_buf, log_cap, dur_ms);
		ci_target_result tr;
		memset(&tr, 0, sizeof(tr));
		snprintf(tr.name, sizeof(tr.name), "%s", tgt);
		snprintf(tr.status, sizeof(tr.status), "%s", trc == 0 ? "success" : "failure");
		tr.exit_code = trc;
		tr.duration_ms = dur_ms ? *dur_ms : 0;
		if (log_buf) copy_log_excerpt(tr.log, sizeof(tr.log), log_buf);
		if (sr_out && sr_out->target_count < MAX_CI_TARGETS) sr_out->targets[sr_out->target_count++] = tr;
		if (run_out && run_out->target_count < MAX_CI_TARGETS) run_out->targets[run_out->target_count++] = tr;
		return trc;
	}
	if (strcmp(step, "format") == 0) {
		if (strcmp(repo->slug, "holywisp") == 0) {
			const char *argv[] = {"make", "check-format", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "fracital") == 0) {
			const char *argv[] = {"holywisp", "exec", "biome", "format", ".", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "kewl") == 0) {
			const char *argv[] = {"holywisp", "exec", "prettier", "--check", ".", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "powermouse") == 0 || strcmp(repo->slug, "estrogen") == 0 ||
		    strcmp(repo->slug, "infra") == 0) {
			const char *argv[] = {"holywisp", "run", "format:check", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		char pkg_path[640];
		snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", cwd);
		if (!file_exists(pkg_path)) {
			if (dur_ms) *dur_ms = 0;
			if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] no root package.json for format step\n");
			return 0;
		}
		const char *argv[] = {"holywisp", "run", "format:check", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (strcmp(step, "lint") == 0) {
		if (strcmp(repo->slug, "krunk") == 0) {
			const char *argv[] = {"make", "lint", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "vibeos") == 0) {
			const char *argv[] = {"node", "tooling/verify-windows-replays.mjs", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "abstractv2") == 0) {
			const char *argv[] = {"sh", "-c", "cd main && holywisp run lint", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "powermouse") == 0) {
			const char *argv[] = {"holywisp", "run", "build:ci", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "kewl") == 0) {
			const char *argv[] = {"holywisp", "run", "lint", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		char pkg_path[640];
		snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", cwd);
		if (!file_exists(pkg_path)) {
			if (dur_ms) *dur_ms = 0;
			if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] no root package.json for lint step\n");
			return 0;
		}
		const char *argv[] = {"holywisp", "run", "lint", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (strcmp(step, "prose") == 0) {
		if (strcmp(repo->slug, "infra") == 0) {
			const char *argv[] = {"node", "scripts/check-prose.mjs", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		char pkg_path[640];
		snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", cwd);
		if (!file_exists(pkg_path)) {
			if (dur_ms) *dur_ms = 0;
			if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] no root package.json for prose step\n");
			return 0;
		}
		const char *argv[] = {"holywisp", "run", "check:prose", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (strcmp(step, "typecheck") == 0) {
		if (strcmp(repo->slug, "fracital") == 0) {
			const char *argv[] = {"holywisp", "exec", "tsc", "-p", "tsconfig.json", "--noEmit", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "vibeos") == 0) {
			const char *argv[] = {"sh", "-c",
			                      "CACHE=\"" HW_CI_DEFAULT_CACHE_DIR "/vibeos\"; "
			                      "if [ -x ./node_modules/.bin/tsc ]; then "
			                      "exec ./node_modules/.bin/tsc --project tsconfig.dom.json --noEmit --incremental "
			                      "--tsBuildInfoFile \"$CACHE/vibeos-tsc.tsbuildinfo\"; "
			                      "else "
			                      "echo '[holywisp-ci] ERROR: ./node_modules/.bin/tsc not found' >&2; exit 1; "
			                      "fi",
			                      NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "abstractv2") == 0) {
			const char *argv[] = {"sh", "-c", "cd main && npx tsc -b", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "powermouse") == 0) {
			const char *argv[] = {"holywisp", "run", "build:ci", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "kewl") == 0) {
			const char *argv[] = {"holywisp", "run", "typecheck", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		char pkg_path[640];
		snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", cwd);
		if (!file_exists(pkg_path)) {
			if (dur_ms) *dur_ms = 0;
			if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] no root package.json for typecheck step\n");
			return 0;
		}
		const char *argv[] = {"holywisp", "run", "check", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (strcmp(step, "build") == 0) {
		char jobs[16];
		snprintf(jobs, sizeof(jobs), "%d", ci_resolve_jobs(rcfg ? rcfg->max_jobs : 0));
		if (strcmp(repo->slug, "holywisp") == 0) {
			char cmd[1024];
			snprintf(cmd, sizeof(cmd),
			         "CCACHE=$(command -v ccache || true); "
			         "cmake -S . -B build-ci -G Ninja -DCMAKE_BUILD_TYPE=Release -DHW_LTO_JOBS=%s "
			         "${CCACHE:+-DCMAKE_C_COMPILER_LAUNCHER=$CCACHE -DCMAKE_CXX_COMPILER_LAUNCHER=$CCACHE} "
			         "&& cmake --build build-ci -j %s",
			         jobs, jobs);
			const char *argv[] = {"sh", "-c", cmd, NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "fg") == 0) {
			const hw_ci_repo *hw_repo = hw_ci_find_repo("Fracital/holyWisp");
			char hw_dir[1024] = "";
			if (hw_repo) hw_ci_resolve_repo_path(hw_repo, hw_dir, sizeof(hw_dir));
			char hw_dir_q[1280];
			if (hw_dir[0]) {
				ci_sh_quote(hw_dir, hw_dir_q, sizeof(hw_dir_q));
			} else {
				snprintf(hw_dir_q, sizeof(hw_dir_q), "\"$HOME/src/holyWisp\"");
			}
			char cmd[2048];
			snprintf(cmd, sizeof(cmd),
			         "cmake -S server -B server/build-ci -DCMAKE_BUILD_TYPE=Release -DFG_WERROR=ON "
			         "-DHOLYWISP_DIR=%s && cmake --build server/build-ci -j %s",
			         hw_dir_q, jobs);
			const char *argv[] = {"sh", "-c", cmd, NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "holt") == 0) {
			char cmd[512];
			snprintf(cmd, sizeof(cmd),
			         "cmake -S . -B build-ci -DCMAKE_BUILD_TYPE=Release && cmake --build build-ci -j %s", jobs);
			const char *argv[] = {"sh", "-c", cmd, NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "krunk") == 0) {
			const char *argv[] = {"make", "build", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "abstractv2") == 0) {
			const char *argv[] = {"make", "site", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "powermouse") == 0) {
			const char *argv[] = {"holywisp", "run", "build:ci", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "kewl") == 0) {
			const char *argv[] = {"holywisp", "run", "build", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "poppytroppy") == 0) {
			char ci_sh[640];
			snprintf(ci_sh, sizeof(ci_sh), "%s/scripts/ci.sh", cwd);
			if (file_exists(ci_sh)) {
				const char *argv[] = {"./scripts/ci.sh", "build", NULL};
				return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap,
				                              dur_ms);
			}
			char pt_dir[1024] = "";
			hw_ci_resolve_repo_path(repo, pt_dir, sizeof(pt_dir));
			char nm_q[1280];
			if (pt_dir[0]) {
				char nm_path[1088];
				snprintf(nm_path, sizeof(nm_path), "%s/loader/node_modules", pt_dir);
				ci_sh_quote(nm_path, nm_q, sizeof(nm_q));
			} else {
				snprintf(nm_q, sizeof(nm_q), "\"$HOME/src/poppytroppy/loader/node_modules\"");
			}
			char cmd[2048];
			snprintf(cmd, sizeof(cmd),
			         "make -C server && make -C client-c HAVE_GTK3=0 && make -C client-c/headless && "
			         "(cd loader && ([ -d node_modules ] || ln -s %s node_modules) && npm run build)",
			         nm_q);
			const char *argv[] = {"sh", "-c", cmd, NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		char pkg_path[640], cargo_path[640];
		snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", cwd);
		snprintf(cargo_path, sizeof(cargo_path), "%s/Cargo.toml", cwd);
		if (!file_exists(pkg_path) && file_exists(cargo_path)) {
			const char *argv[] = {"cargo", "build", NULL};
			return run_exec_capture(cwd, argv, envp, 0, log_buf, log_cap, dur_ms);
		}
		if (!file_exists(pkg_path)) {
			if (dur_ms) *dur_ms = 0;
			if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] no root package.json for build step\n");
			return 0;
		}
		const char *argv[] = {"holywisp", "run", "build", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (strcmp(step, "test") == 0) {
		char tjobs[16];
		snprintf(tjobs, sizeof(tjobs), "%d", ci_resolve_jobs(rcfg ? rcfg->max_jobs : 0));
		if (strcmp(repo->slug, "holywisp") == 0) {
			const char *argv[] = {"ctest", "--test-dir", "build-ci", "--output-on-failure", "-j", tjobs, NULL};
			return run_exec_capture(cwd, argv, envp, 0, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "fg") == 0) {
			char cmd[512];
			snprintf(cmd, sizeof(cmd),
			         "ctest --test-dir server/build-ci --output-on-failure -j %s && node server/deploy/test_cache.cjs",
			         tjobs);
			const char *argv[] = {"sh", "-c", cmd, NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "holt") == 0) {
			const char *argv[] = {"ctest", "--test-dir", "build-ci", "--output-on-failure", "-j", tjobs, NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "krunk") == 0) {
			const char *argv[] = {"make", "test", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "powermouse") == 0) {
			const char *argv[] = {"node", "--test", "test/vdom/remoteWorker.test.mjs", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "abstractv2") == 0) {
			const char *argv[] = {
			    "sh", "-c",
			    "(cd main && node --import tsx --test 'src/**/*.test.mjs') && node --test scripts/obfuscate-build.test.mjs",
			    NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "kewl") == 0) {
			const char *argv[] = {"holywisp", "run", "test", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "wispbaby") == 0) {
			const char *argv[] = {"sh", "-c", "node --test 'test/*.test.mjs'", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "agentic-patches") == 0) {
			const char *argv[] = {
			    "sh", "-c",
			    "node --test tests/pooledQuotaModels.test.mjs tests/agentMailMcp.test.mjs "
			    "tests/prAuditSecurity.test.mjs tests/cosGithubAuditor.test.mjs tests/core.test.mjs "
			    "tests/vibeos-mcp.test.mjs tests/host-desktop-mcp.test.mjs tests/host-diag-mcp.test.mjs "
			    "tests/systemPromptsWin32Minimax.test.mjs tests/backgroundReactive.test.mjs "
			    "tests/tmobileTheme.test.mjs",
			    NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "poppytroppy") == 0) {
			char ci_sh[640];
			snprintf(ci_sh, sizeof(ci_sh), "%s/scripts/ci.sh", cwd);
			if (file_exists(ci_sh)) {
				const char *argv[] = {"./scripts/ci.sh", "test", NULL};
				return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap,
				                              dur_ms);
			}
			const char *argv[] = {
			    "sh", "-c",
			    "set -e; make -C server test; "
			    "DB=\"/tmp/pt-ci-$$.db\"; LOG=\"/tmp/pt-ci-$$.log\"; PORT=18799; "
			    "./server/poppytroppy-server --listen \"127.0.0.1:${PORT}\" --db \"$DB\" >\"$LOG\" 2>&1 & "
			    "PID=$!; trap 'kill $PID 2>/dev/null || true; rm -f \"$DB\" \"$DB-wal\" \"$DB-shm\" \"$LOG\"' EXIT; "
			    "for _ in $(seq 1 30); do bash -c \"exec 3<>/dev/tcp/127.0.0.1/${PORT}\" 2>/dev/null && break; sleep 0.1; done; "
			    "./client-c/headless/poppytroppy-headless --host 127.0.0.1 --port \"${PORT}\"",
			    NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		char pkg_path[640], cargo_path[640];
		snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", cwd);
		snprintf(cargo_path, sizeof(cargo_path), "%s/Cargo.toml", cwd);
		if (!file_exists(pkg_path) && file_exists(cargo_path)) {
			const char *argv[] = {"cargo", "test", NULL};
			return run_exec_capture(cwd, argv, envp, 0, log_buf, log_cap, dur_ms);
		}
		if (!file_exists(pkg_path)) {
			if (dur_ms) *dur_ms = 0;
			if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] no root package.json for test step\n");
			return 0;
		}
		const char *argv[] = {"holywisp", "run", "test", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (dur_ms) *dur_ms = 0;
	if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] unknown step '%s'\n", step);
	return 0;
}

int hw_ci_is_transient_obj_race(const char *log_buf) {
	if (!log_buf || !log_buf[0]) return 0;
	const char *p = log_buf;
	while ((p = strstr(p, "cannot open ")) != NULL) {
		const char *line_start = p + 12;
		const char *eol = strpbrk(line_start, "\r\n");
		size_t len = eol ? (size_t)(eol - line_start) : strlen(line_start);
		const char *dot_o = NULL;
		for (size_t i = 0; i + 2 < len; i++) {
			if (line_start[i] == '.' && line_start[i + 1] == 'o' &&
			    (line_start[i + 2] == ':' || line_start[i + 2] == '\'' || line_start[i + 2] == ' ')) {
				dot_o = line_start + i;
				break;
			}
		}
		if (dot_o) {
			const char *ns = strstr(dot_o, "No such file or directory");
			if (ns && (size_t)(ns - line_start) < len) return 1;
		}
		p = eol ? eol + 1 : line_start + len;
	}
	return 0;
}

static int ci_other_run_active_for_sha(const char *self_id, const char *repo, const char *sha) {
	if (!self_id || !self_id[0] || !repo || !repo[0] || !sha || !sha[0]) return 0;
	int found = 0;
	pthread_mutex_lock(&g_ci.mu);
	for (int i = 0; i < g_ci.count; i++) {
		if (strcmp(g_ci.runs[i].id, self_id) == 0) continue;
		if (strcmp(g_ci.runs[i].state, "running") != 0) continue;
		if (strcmp(g_ci.runs[i].repo, repo) == 0 && strcmp(g_ci.runs[i].sha, sha) == 0) {
			found = 1;
			break;
		}
	}
	pthread_mutex_unlock(&g_ci.mu);
	return found;
}

static int run_ci_step_with_retry(const hw_ci_repo *repo, const hw_ci_runner_cfg *rcfg, ci_run *run, const char *cwd,
                                  const char *step, int use_bwrap, const ci_ro_bind *ro_binds, size_t n_ro_binds,
                                  const char *const envp[], char *log_buf, size_t log_cap, long *dur_ms,
                                  ci_step_result *sr_out) {
	long total_ms = 0;
	int rc = run_ci_step(repo, rcfg, run->id, cwd, step, use_bwrap, ro_binds, n_ro_binds, envp, log_buf, log_cap,
	                     &total_ms, sr_out, run);
	if (rc != 0 && !ci_run_is_cancelled(run->id) && log_buf && hw_ci_is_transient_obj_race(log_buf) &&
	    ci_other_run_active_for_sha(run->id, repo->full_name, run->sha)) {
		char retry_msg[320];
		snprintf(retry_msg, sizeof(retry_msg),
		         "[holywisp-ci] transient .o race detected in step '%s' while another run is active for %s@%.12s; "
		         "retrying once after 2000ms\n",
		         step, repo->full_name, run->sha);
		persist_run_files(run, retry_msg);
		usleep(2000000);
		if (!ci_run_is_cancelled(run->id)) {
			long retry_ms = 0;
			log_buf[0] = '\0';
			if (sr_out) sr_out->target_count = 0;
			rc = run_ci_step(repo, rcfg, run->id, cwd, step, use_bwrap, ro_binds, n_ro_binds, envp, log_buf, log_cap,
			                 &retry_ms, sr_out, run);
			total_ms += retry_ms;
		}
	}
	if (dur_ms) *dur_ms = total_ms;
	return rc;
}

static int is_parallel_ci_step(const char *name) {
	return strcmp(name, "lint") == 0 || strcmp(name, "typecheck") == 0 || strcmp(name, "test") == 0;
}

typedef struct {
	const hw_ci_repo *repo;
	const hw_ci_runner_cfg *rcfg;
	ci_run *run;
	ci_step_result *sr;
	const char *cwd;
	int use_bwrap;
	const ci_ro_bind *ro_binds;
	size_t n_ro_binds;
	const char *const *envp;
	char *log_buf;
	size_t log_cap;
	pthread_mutex_t *mu;
	int *failed;
	int rc;
	long dur_ms;
} ci_step_job;

static void *ci_step_job_thread(void *arg) {
	ci_step_job *j = (ci_step_job *)arg;
	snprintf(t_ci_run_id, sizeof(t_ci_run_id), "%s", j->run->id);
	struct timespec rt1;
	j->rc = run_ci_step_with_retry(j->repo, j->rcfg, j->run, j->cwd, j->sr->name, j->use_bwrap, j->ro_binds,
	                               j->n_ro_binds, j->envp, j->log_buf, j->log_cap, &j->dur_ms, j->sr);
	t_ci_run_id[0] = '\0';
	clock_gettime(CLOCK_REALTIME, &rt1);
	if (j->log_buf) {
		hw_ci_redact_secrets(j->log_buf, g_ci.secrets.webhook_secret, g_ci.secrets.api_token);
	}
	pthread_mutex_lock(j->mu);
	j->sr->finished_at_ms = (long long)rt1.tv_sec * 1000LL + (long long)(rt1.tv_nsec / 1000000L);
	j->sr->exit_code = j->rc;
	j->sr->duration_ms = j->dur_ms;
	snprintf(j->sr->status, sizeof(j->sr->status), "%s", j->rc == 0 ? "success" : "failure");
	if (j->log_buf && j->log_buf[0]) {
		char hdr[256];
		snprintf(hdr, sizeof(hdr), "[step:%s:output exit=%d ms=%ld]\n", j->sr->name, j->rc, j->dur_ms);
		persist_run_files(j->run, hdr);
		persist_run_files(j->run, j->log_buf);
	} else {
		persist_run_files(j->run, NULL);
	}
	if (j->rc != 0 && !(*j->failed)) {
		*j->failed = 1;
		snprintf(j->run->error, sizeof(j->run->error), "step '%s' exited %d", j->sr->name, j->rc);
	}
	pthread_mutex_unlock(j->mu);
	return NULL;
}

#define MAX_NM_BINDS 64

typedef struct {
	char src[MAX_NM_BINDS][640];
	char dst[MAX_NM_BINDS][640];
	ci_ro_bind binds[MAX_NM_BINDS];
	size_t count;
} ci_nm_bind_set;

static void discover_node_modules_rec(const char *repo_root, const char *wt_root, const char *rel, int depth,
                                      int use_bwrap, ci_nm_bind_set *set) {
	if (depth > 3 || set->count + 2 >= MAX_NM_BINDS) return;
	char dir_path[640];
	if (rel[0])
		snprintf(dir_path, sizeof(dir_path), "%s/%s", repo_root, rel);
	else
		snprintf(dir_path, sizeof(dir_path), "%s", repo_root);
	DIR *d = opendir(dir_path);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d)) != NULL && set->count + 2 < MAX_NM_BINDS) {
		const char *nm = de->d_name;
		if (nm[0] == '.') continue;
		if (strcmp(nm, "dist") == 0 || strcmp(nm, "target") == 0 || strncmp(nm, "build", 5) == 0 ||
		    strncmp(nm, "cmake-build", 11) == 0) {
			continue;
		}
		char child_rel[512];
		if (rel[0])
			snprintf(child_rel, sizeof(child_rel), "%s/%s", rel, nm);
		else
			snprintf(child_rel, sizeof(child_rel), "%s", nm);
		char full[640];
		snprintf(full, sizeof(full), "%s/%s", repo_root, child_rel);
		struct stat st;
		if (lstat(full, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
		if (strcmp(nm, "node_modules") == 0) {
			size_t idx = set->count;
			snprintf(set->src[idx], sizeof(set->src[idx]), "%s", full);
			snprintf(set->dst[idx], sizeof(set->dst[idx]), "%s/%s", wt_root, child_rel);
			if (use_bwrap) {
				mkdir_p(set->dst[idx]);
				set->binds[idx].src = set->src[idx];
				set->binds[idx].dst = set->dst[idx];
				set->count++;
			} else if (!file_exists(set->dst[idx])) {
				if (symlink(set->src[idx], set->dst[idx]) != 0) {
				}
			}
			continue;
		}
		discover_node_modules_rec(repo_root, wt_root, child_rel, depth + 1, use_bwrap, set);
	}
	closedir(d);
}

static void format_cfg_step_names(const hw_ci_runner_cfg *cfg, char *out, size_t cap) {
	if (!out || cap == 0) return;
	out[0] = '\0';
	if (!cfg || cfg->cmd_count <= 0) {
		snprintf(out, cap, "(none)");
		return;
	}
	size_t off = 0;
	for (int i = 0; i < cfg->cmd_count && i < HW_CI_MAX_STEP_CMDS && off + 1 < cap; i++) {
		int w = snprintf(out + off, cap - off, "%s%s", i > 0 ? "," : "", cfg->cmd_keys[i]);
		if (w < 0) break;
		if ((size_t)w >= cap - off) {
			off = cap - 1;
			break;
		}
		off += (size_t)w;
	}
}

static int parse_cfg_steps_csv(const char *json, char *out, size_t cap) {
	if (!out || cap == 0) return 0;
	out[0] = '\0';
	if (!json || !json[0]) return 0;
	char items[MAX_CI_STEPS][128];
	int n = json_parse_str_array(json, "steps", items, MAX_CI_STEPS, sizeof(items[0]));
	if (n <= 0) return 0;
	size_t off = 0;
	for (int i = 0; i < n && off + 1 < cap; i++) {
		if (!items[i][0]) continue;
		int w = snprintf(out + off, cap - off, "%s%s", off > 0 ? "," : "", items[i]);
		if (w < 0) break;
		if ((size_t)w >= cap - off) {
			off = cap - 1;
			break;
		}
		off += (size_t)w;
	}
	return off > 0 ? 1 : 0;
}

static int load_repo_runner_cfg_ex(const char *repo_path, hw_ci_runner_cfg *out, char *raw_out, size_t raw_cap,
                                   char *steps_out, size_t steps_cap) {
	hw_ci_parse_runner_config(NULL, out);
	if (raw_out && raw_cap > 0) raw_out[0] = '\0';
	if (steps_out && steps_cap > 0) steps_out[0] = '\0';
	if (!repo_path || !repo_path[0]) return 0;
	char fp[640];
	snprintf(fp, sizeof(fp), "%s/.holywisp-ci.json", repo_path);
	FILE *f = fopen(fp, "r");
	if (!f) return 0;
	char buf[8192];
	size_t rn = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[rn] = '\0';
	hw_ci_parse_runner_config(buf, out);
	if (raw_out && raw_cap > 0) {
		size_t copy_n = rn < raw_cap - 1 ? rn : raw_cap - 1;
		memcpy(raw_out, buf, copy_n);
		raw_out[copy_n] = '\0';
	}
	if (steps_out && steps_cap > 0) (void)parse_cfg_steps_csv(buf, steps_out, steps_cap);
	return 1;
}

static void bench_stream_log_cb(void *ctx, const char *step_name, const char *data, size_t len) {
	(void)step_name;
	if (!ctx || !data || len == 0) return;
	char *chunk = malloc(len + 1);
	if (!chunk) return;
	memcpy(chunk, data, len);
	chunk[len] = '\0';
	persist_run_files((ci_run *)ctx, chunk);
	free(chunk);
}

typedef struct {
	const char *host;
	const char *run_id;
	pid_t last_pgid;
} ci_bench_pgid_ctx;

static void bench_pgid_cb(void *ctx, int pgid) {
	ci_bench_pgid_ctx *pc = ctx;
	if (!pc) return;
	if (pgid > 0) {
		pc->last_pgid = (pid_t)pgid;
		if (ci_run_register_child_pgid((pid_t)pgid) != 0) {
			(void)kill(-(pid_t)pgid, SIGTERM);
			if (pc->run_id && pc->run_id[0]) (void)hw_ci_bench_cancel(pc->host, pc->run_id);
		}
	} else if (pc->last_pgid > 0) {
		ci_run_unregister_child_pgid(pc->last_pgid);
		pc->last_pgid = 0;
	}
}

// Run CI steps on host-bench via hw_ci_bench_run().
// Returns: 0 = completed (check r->state), 1 = transport/OOM/unreachable eligible for local runner fallback.
static int execute_ci_run_remote_bench(const hw_ci_repo *repo, ci_run *r, const hw_ci_runner_cfg *cfg,
                                       const char *const *envp) {
	char bench_cache_dir[512];
	if (hw_ci_bench_cache_dir(HW_CI_BENCH_HOST, repo->slug, bench_cache_dir, sizeof(bench_cache_dir)) != 0) {
		char fb[160];
		snprintf(fb, sizeof(fb), "[holywisp-ci] invalid bench cache dir; falling back to %s\n", ci_runner_name());
		persist_run_files(r, fb);
		return 1;
	}
	char step_list[256];
	snprintf(step_list, sizeof(step_list), "%s", r->steps[0] ? r->steps : repo->default_steps);
	hw_ci_bench_step bsteps[MAX_CI_STEPS];
	const char *bargv_store[MAX_CI_STEPS][4];
	char bcmd_store[MAX_CI_STEPS][2560];
	// Key bench node_modules cache by runner, OS/arch, Node major, and lockfile SHA-256 using
	// hw_ci_bench_cache_dir() (single source of truth with hw_ci_bench.c writable bwrap binds);
	// guard PLAT with ${PLAT:-unknown}, recreate npm_config_cache after rm -rf before retrying,
	// fail loudly on git+ssh:// deps, stage atomically with .complete, and preserve exit 137.
	char nm_prep[2176];
	snprintf(nm_prep, sizeof(nm_prep),
	         "if [ -f package.json ] && [ ! -e node_modules ]; then "
	         "export npm_config_cache=\"%s/npm\"; "
	         "mkdir -p \"$npm_config_cache\"; "
	         "if grep -q 'git+ssh://' package.json package-lock.json 2>/dev/null; then "
	         "echo '[holywisp-ci] ERROR: dependency needs SSH access, not available on this runner' >&2; exit 1; fi; "
	         "PLAT=\"$(uname -s)-$(uname -m)-node$(node -v 2>/dev/null | cut -d. -f1)\"; "
	         "LKH=\"$(sha256sum package-lock.json 2>/dev/null | cut -c1-16)\"; "
	         "CNM=\"%s/${PLAT:-unknown}-${LKH:-nolock}/node_modules\"; "
	         "if [ -f \"$CNM/.complete\" ]; then ln -s \"$CNM\" node_modules; "
	         "elif [ -f package-lock.json ]; then "
	         "mkdir -p \"$(dirname \"$CNM\")\" && rm -rf node_modules \"$CNM.tmp.$$\"; "
	         "npm ci --prefer-offline --no-audit --no-fund; rc=$?; "
	         "if [ \"$rc\" -ne 0 ] && [ \"$rc\" -ne 137 ]; then "
	         "rm -rf \"$npm_config_cache\" node_modules && mkdir -p \"$npm_config_cache\"; "
	         "npm ci --no-audit --no-fund; rc=$?; fi; "
	         "if [ \"$rc\" -ne 0 ]; then rm -rf node_modules; exit \"$rc\"; fi; "
	         "mv node_modules \"$CNM.tmp.$$\" && touch \"$CNM.tmp.$$/.complete\" && "
	         "(mv \"$CNM.tmp.$$\" \"$CNM\" 2>/dev/null || rm -rf \"$CNM.tmp.$$\") && "
	         "ln -s \"$CNM\" node_modules || exit 1; fi; fi; ",
	         bench_cache_dir, bench_cache_dir);
	r->step_count = 0;
	{
		char copy[256];
		snprintf(copy, sizeof(copy), "%s", step_list);
		char *save = NULL;
		for (char *tok = strtok_r(copy, ",", &save); tok && r->step_count < MAX_CI_STEPS;
		     tok = strtok_r(NULL, ",", &save)) {
			while (*tok == ' ') tok++;
			if (!*tok) continue;
			int idx = r->step_count++;
			ci_step_result *sr = &r->step_results[idx];
			memset(sr, 0, sizeof(*sr));
			snprintf(sr->name, sizeof(sr->name), "%s", tok);
			snprintf(sr->status, sizeof(sr->status), "pending");
			const char *custom_cmd = hw_ci_runner_cfg_get_cmd(cfg, tok);
			if (custom_cmd) {
				snprintf(bcmd_store[idx], sizeof(bcmd_store[idx]), "%s", custom_cmd);
			} else if (strcmp(tok, "test") == 0 && strcmp(repo->slug, "wispbaby") == 0) {
				snprintf(bcmd_store[idx], sizeof(bcmd_store[idx]), "node --test \"test/*.test.mjs\"");
			} else if (strcmp(tok, "test") == 0 && strcmp(repo->slug, "agentic-patches") == 0) {
				snprintf(bcmd_store[idx], sizeof(bcmd_store[idx]),
				         "node --test tests/pooledQuotaModels.test.mjs tests/agentMailMcp.test.mjs "
				         "tests/prAuditSecurity.test.mjs tests/cosGithubAuditor.test.mjs tests/core.test.mjs "
				         "tests/vibeos-mcp.test.mjs tests/host-desktop-mcp.test.mjs tests/host-diag-mcp.test.mjs "
				         "tests/systemPromptsWin32Minimax.test.mjs tests/backgroundReactive.test.mjs "
				         "tests/tmobileTheme.test.mjs");
			} else if (strcmp(tok, "test") == 0) {
				snprintf(bcmd_store[idx], sizeof(bcmd_store[idx]),
				         "HW_SLUG='%s'; %sif [ -f package.json ]; then npm test; else make test; fi", repo->slug,
				         nm_prep);
			} else if (strcmp(tok, "format") == 0) {
				snprintf(
				    bcmd_store[idx], sizeof(bcmd_store[idx]),
				    "HW_SLUG='%s'; %sif [ -f package.json ]; then npm run format:check; else make check-format; fi",
				    repo->slug, nm_prep);
			} else if (strcmp(tok, "prose") == 0) {
				snprintf(bcmd_store[idx], sizeof(bcmd_store[idx]), "node scripts/check-prose.mjs");
			} else if (strcmp(tok, "lint") == 0) {
				snprintf(bcmd_store[idx], sizeof(bcmd_store[idx]),
				         "HW_SLUG='%s'; %sif [ -f package.json ]; then npm run lint; else make lint; fi", repo->slug,
				         nm_prep);
			} else if (strcmp(tok, "typecheck") == 0) {
				snprintf(bcmd_store[idx], sizeof(bcmd_store[idx]),
				         "HW_SLUG='%s'; %sif [ -f package.json ]; then npm run typecheck; fi", repo->slug, nm_prep);
			} else if (strcmp(tok, "build") == 0) {
				snprintf(bcmd_store[idx], sizeof(bcmd_store[idx]),
				         "HW_SLUG='%s'; %sif [ -f package.json ]; then npm run build; else make build; fi", repo->slug,
				         nm_prep);
			} else {
				snprintf(bcmd_store[idx], sizeof(bcmd_store[idx]), "echo '[skip] remote step %s'", tok);
			}
			bargv_store[idx][0] = "sh";
			bargv_store[idx][1] = "-c";
			bargv_store[idx][2] = bcmd_store[idx];
			bargv_store[idx][3] = NULL;
			bsteps[idx].name = sr->name;
			bsteps[idx].argv = bargv_store[idx];
			bsteps[idx].cwd_rel = NULL;
		}
	}
	persist_run_files(r, NULL);

	char resolved_repo_path[4096];
	hw_ci_resolve_repo_path(repo, resolved_repo_path, sizeof(resolved_repo_path));
	hw_ci_bench_step_result bstep_res[MAX_CI_STEPS];
	memset(bstep_res, 0, sizeof(bstep_res));
	hw_ci_bench_run_spec spec;
	memset(&spec, 0, sizeof(spec));
	spec.host = HW_CI_BENCH_HOST;
	spec.run_id = r->id;
	spec.repo_slug = repo->slug;
	spec.repo_path = resolved_repo_path;
	spec.commit_sha = r->sha;
	spec.steps = bsteps;
	spec.step_count = (size_t)r->step_count;
	spec.envp = envp;
	spec.max_jobs = cfg->max_jobs;
	spec.memory_high_mb = cfg->memory_high_mb;
	spec.memory_max_mb = cfg->memory_max_mb;
	spec.cpu_quota_pct = HW_CI_BENCH_CPU_QUOTA_PCT;
	spec.nice_level = HW_CI_BENCH_NICE;
	spec.use_bwrap = 1;
	spec.fallback_on_oom = cfg->fallback_on_oom;
	spec.webhook_secret = g_ci.secrets.webhook_secret;
	spec.api_token = g_ci.secrets.api_token;
	ci_bench_pgid_ctx bpgid_ctx = {.host = HW_CI_BENCH_HOST, .run_id = r->id, .last_pgid = 0};
	spec.log_fn = bench_stream_log_cb;
	spec.log_ctx = r;
	spec.pgid_fn = bench_pgid_cb;
	spec.pgid_ctx = &bpgid_ctx;

	hw_ci_bench_run_result bres;
	memset(&bres, 0, sizeof(bres));
	bres.steps = bstep_res;
	bres.steps_cap = MAX_CI_STEPS;

	int rc = hw_ci_bench_run(&spec, &bres);
	if (ci_run_is_cancelled(r->id)) {
		snprintf(r->state, sizeof(r->state), "cancelled");
		return 0;
	}
	if (rc != 0 || bres.disposition == HW_BENCH_DISP_TRANSPORT_FAILURE ||
	    bres.disposition == HW_BENCH_DISP_UNREACHABLE ||
	    (bres.disposition == HW_BENCH_DISP_OOM_KILLED && cfg->fallback_on_oom)) {
		char fb[512];
		snprintf(fb, sizeof(fb), "[holywisp-ci] host-bench disposition=%s (%s); falling back to %s\n",
		         hw_ci_bench_disposition_name(bres.disposition), bres.summary, ci_runner_name());
		persist_run_files(r, fb);
		return 1;
	}

	int failed = 0;
	for (size_t i = 0; i < bres.step_count && i < (size_t)r->step_count; i++) {
		ci_step_result *sr = &r->step_results[i];
		sr->exit_code = bstep_res[i].exit_code;
		sr->duration_ms = bstep_res[i].duration_ms;
		if (bstep_res[i].status == HW_BENCH_STEP_OK) {
			snprintf(sr->status, sizeof(sr->status), "success");
		} else if (bstep_res[i].status == HW_BENCH_STEP_SKIPPED) {
			snprintf(sr->status, sizeof(sr->status), "skipped");
		} else {
			snprintf(sr->status, sizeof(sr->status), "failure");
			if (!failed) {
				failed = 1;
				snprintf(r->error, sizeof(r->error), "step '%s' exited %d", sr->name, sr->exit_code);
			}
		}
	}
	for (size_t i = bres.step_count; i < (size_t)r->step_count; i++) {
		if (strcmp(r->step_results[i].status, "pending") == 0) {
			snprintf(r->step_results[i].status, sizeof(r->step_results[i].status), "skipped");
		}
	}
	snprintf(r->state, sizeof(r->state), "%s", failed ? "failure" : "success");
	return 0;
}

static int ghapp_report_check_run(ci_run *r, const hw_ci_runner_cfg *rcfg, const char *status, const char *conclusion) {
	if (!r || !g_ci.ghapp.configured || r->gh_installation_id == 0 || !is_valid_sha40(r->sha)) return 0;
	const char *dis = getenv("HW_CI_DISABLE_GH_STATUS");
	if (dis && strcmp(dis, "1") == 0) return 0;
	char details_url[384], title[128], summary[2048];
	snprintf(details_url, sizeof(details_url), "%s/runs/%s", g_ci.secrets.public_url, r->id);
	snprintf(title, sizeof(title), "%s on %s", conclusion ? conclusion : status,
	         r->runner[0] ? r->runner : ci_runner_name());
	size_t off = (size_t)snprintf(summary, sizeof(summary), "| Step | Status | Exit | Duration |\n|---|---|---|---|\n");
	for (int i = 0; i < r->step_count && off + 128 < sizeof(summary); i++) {
		const ci_step_result *sr = &r->step_results[i];
		int n = snprintf(summary + off, sizeof(summary) - off, "| %s | %s | %d | %.1fs |\n", sr->name, sr->status,
		                 sr->exit_code, (double)sr->duration_ms / 1000.0);
		if (n > 0) off += (size_t)n;
	}
	hw_ci_ghapp_check_run_req req;
	memset(&req, 0, sizeof(req));
	req.check_name = (rcfg && rcfg->gh_check_name[0]) ? rcfg->gh_check_name : HW_CI_GHAPP_DEFAULT_NAME;
	req.head_sha = r->sha;
	req.external_id = r->id;
	req.status = status;
	req.conclusion = conclusion;
	req.details_url = details_url;
	req.title = title;
	req.summary = summary;
	req.environment_url = (rcfg && rcfg->gh_env_url[0]) ? rcfg->gh_env_url : NULL;
	int failed = 0;
	if (r->gh_check_run_id == 0) {
		uint64_t cid = 0;
		if (hw_ci_ghapp_check_run_create(&g_ci.ghapp, r->gh_installation_id, r->repo, &req, &cid) == 0 && cid > 0) {
			r->gh_check_run_id = cid;
		} else {
			failed = 1;
			persist_run_files(r, "[holywisp-ci] ERROR: failed to create GitHub check run\n");
		}
	} else {
		if (hw_ci_ghapp_check_run_update(&g_ci.ghapp, r->gh_installation_id, r->repo, r->gh_check_run_id, &req) != 0) {
			failed = 1;
			persist_run_files(r, "[holywisp-ci] ERROR: failed to update GitHub check run\n");
		}
	}
	if (conclusion && rcfg && rcfg->gh_env_url[0]) {
		const char *dstate = strcmp(conclusion, "success") == 0 ? "success" : "failure";
		if (hw_ci_ghapp_deploy_status(&g_ci.ghapp, r->gh_installation_id, r->repo, r->sha, dstate, rcfg->gh_env_url,
		                              details_url) != 0) {
			failed = 1;
			persist_run_files(r, "[holywisp-ci] ERROR: failed to report GitHub deployment status\n");
		}
	}
	return failed ? -1 : 0;
}

static void broadcast_run_finished_file(const char *run_id) {
	char jp[1024];
	snprintf(jp, sizeof(jp), "%s/%s.json", ci_runs_dir(), run_id);
	FILE *jf = fopen(jp, "r");
	if (!jf) return;
	char rbuf[16384];
	size_t rn = fread(rbuf, 1, sizeof(rbuf) - 1, jf);
	fclose(jf);
	while (rn > 0 && (rbuf[rn - 1] == '\n' || rbuf[rn - 1] == '\r')) rn--;
	rbuf[rn] = '\0';
	if (rn > 2) sse_broadcast_event("run_finished", rbuf);
}

static pthread_mutex_t g_ci_clone_mu = PTHREAD_MUTEX_INITIALIZER;
static unsigned long g_ci_clone_seq = 0;

static int ci_is_safe_repo_component(const char *s) {
	if (!s || !s[0]) return 0;
	if (s[0] == '-') return 0;
	if (strcmp(s, ".") == 0 || strcmp(s, "..") == 0) return 0;
	size_t len = 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		      c == '.')) {
			return 0;
		}
		if (++len >= 128) return 0;
	}
	return 1;
}

static int ci_ensure_repo_cloned(const hw_ci_repo *repo, ci_run *r, char *repo_dir, size_t repo_dir_cap) {
	if (!repo || !repo->full_name || !repo->repo_path || !repo_dir || repo_dir_cap == 0) return -1;
	const char *dis = getenv("HW_CI_DISABLE_AUTO_CLONE");
	if (dis && strcmp(dis, "1") == 0) return -1;

	const char *slash = strchr(repo->full_name, '/');
	if (!slash || strchr(slash + 1, '/') != NULL) return -1;
	size_t olen = (size_t)(slash - repo->full_name);
	char owner[128], name[128];
	if (olen == 0 || olen >= sizeof(owner)) return -1;
	memcpy(owner, repo->full_name, olen);
	owner[olen] = '\0';
	if (strlen(slash + 1) >= sizeof(name)) return -1;
	snprintf(name, sizeof(name), "%s", slash + 1);
	if (!ci_is_safe_repo_component(owner) || !ci_is_safe_repo_component(name)) return -1;

	static const char prefix[] = "/home/dev/src/";
	const size_t plen = sizeof(prefix) - 1;
	if (strncmp(repo->repo_path, prefix, plen) != 0) return -1;
	const char *tail = repo->repo_path + plen;
	if (!ci_is_safe_repo_component(tail)) return -1;

	const char *home = getenv("HOME");
	if (!home || home[0] != '/') return -1;

	char src_root[1024], dst[1280];
	int sn = snprintf(src_root, sizeof(src_root), "%s/src", home);
	int dn = snprintf(dst, sizeof(dst), "%s/src/%s", home, tail);
	if (sn <= 0 || (size_t)sn >= sizeof(src_root) || dn <= 0 || (size_t)dn >= sizeof(dst)) return -1;

	pthread_mutex_lock(&g_ci_clone_mu);
	if (ci_is_dir(repo_dir)) {
		pthread_mutex_unlock(&g_ci_clone_mu);
		return 0;
	}
	if (ci_is_dir(dst)) {
		snprintf(repo_dir, repo_dir_cap, "%s", dst);
		pthread_mutex_unlock(&g_ci_clone_mu);
		return 0;
	}

	mkdir_p(src_root);
	if (!ci_is_dir(src_root)) {
		pthread_mutex_unlock(&g_ci_clone_mu);
		if (r) persist_run_files(r, "[holywisp-ci] auto-clone failed: cannot create $HOME/src\n");
		return -1;
	}

	unsigned long seq = ++g_ci_clone_seq;
	char tmp_dst[1408];
	int tn = snprintf(tmp_dst, sizeof(tmp_dst), "%s/.%s.clone.%ld.%lu", src_root, tail, (long)getpid(), seq);
	if (tn <= 0 || (size_t)tn >= sizeof(tmp_dst)) {
		pthread_mutex_unlock(&g_ci_clone_mu);
		return -1;
	}
	if (file_exists(tmp_dst)) (void)ci_rm_rf(tmp_dst);

	char url[320];
	snprintf(url, sizeof(url), "https://github.com/%s/%s.git", owner, name);

	// Copy safe environment entries from environ; never leak CI server secrets into git helpers.
	extern char **environ;
	const char *cenv[256];
	size_t en = 0;
	if (environ) {
		for (size_t i = 0; environ[i] && en + 6 < 256; i++) {
			const char *e = environ[i];
			if (strncmp(e, "HW_CI_API_TOKEN=", 16) == 0 || strncmp(e, "HW_CI_WEBHOOK_SECRET=", 21) == 0 ||
			    strncmp(e, "HW_CI_APPROVAL_TOKEN=", 21) == 0 || strncmp(e, "HW_CI_AWS_ACCESS_KEY_ID=", 24) == 0 ||
			    strncmp(e, "HW_CI_AWS_SECRET_ACCESS_KEY=", 28) == 0 ||
			    strncmp(e, "HW_CI_GH_OAUTH_CLIENT_SECRET=", 29) == 0 ||
			    strncmp(e, "GIT_TERMINAL_PROMPT=", 20) == 0 || strncmp(e, "GIT_CONFIG_COUNT=", 17) == 0 ||
			    strncmp(e, "GIT_CONFIG_KEY_0=", 17) == 0 || strncmp(e, "GIT_CONFIG_VALUE_0=", 19) == 0) {
				continue;
			}
			cenv[en++] = e;
		}
	}
	cenv[en++] = "GIT_TERMINAL_PROMPT=0";

	char auth_val_env[1024] = "";
	const char *gh_tok = g_ci.secrets.gh_token[0] ? g_ci.secrets.gh_token : getenv("HW_CI_GH_TOKEN");
	if (gh_tok && gh_tok[0]) {
		char raw_auth[512];
		int ran = snprintf(raw_auth, sizeof(raw_auth), "x-access-token:%s", gh_tok);
		if (ran > 0 && (size_t)ran < sizeof(raw_auth)) {
			char b64[768] = "";
			if (hw_base64_encode((const uint8_t *)raw_auth, (size_t)ran, b64, sizeof(b64)) > 0) {
				snprintf(auth_val_env, sizeof(auth_val_env), "GIT_CONFIG_VALUE_0=AUTHORIZATION: basic %s", b64);
				cenv[en++] = "GIT_CONFIG_COUNT=1";
				cenv[en++] = "GIT_CONFIG_KEY_0=http.https://github.com/.extraheader";
				cenv[en++] = auth_val_env;
			}
			memset(b64, 0, sizeof(b64));
		}
		memset(raw_auth, 0, sizeof(raw_auth));
	}
	cenv[en] = NULL;

	const char *clone_argv[] = {"git", "clone", "--quiet", url, tmp_dst, NULL};
	char clone_log[2048] = "";
	int rc = run_exec_capture(NULL, clone_argv, cenv, 0, clone_log, sizeof(clone_log), NULL);
	memset(auth_val_env, 0, sizeof(auth_val_env));

	if (rc == 0) {
		if (rename(tmp_dst, dst) == 0) {
			snprintf(repo_dir, repo_dir_cap, "%s", dst);
			pthread_mutex_unlock(&g_ci_clone_mu);
			if (r) {
				char msg[1536];
				snprintf(msg, sizeof(msg), "[holywisp-ci] auto-cloned %s -> %s\n", repo->full_name, dst);
				persist_run_files(r, msg);
			}
			return 0;
		}
		if (ci_is_dir(dst)) {
			(void)ci_rm_rf(tmp_dst);
			snprintf(repo_dir, repo_dir_cap, "%s", dst);
			pthread_mutex_unlock(&g_ci_clone_mu);
			return 0;
		}
		(void)ci_rm_rf(tmp_dst);
		pthread_mutex_unlock(&g_ci_clone_mu);
		if (r) {
			char msg[1536];
			snprintf(msg, sizeof(msg), "[holywisp-ci] auto-clone rename failed for %s: %s\n", repo->full_name,
			         strerror(errno));
			persist_run_files(r, msg);
		}
		return -1;
	}

	(void)ci_rm_rf(tmp_dst);
	pthread_mutex_unlock(&g_ci_clone_mu);
	if (r) {
		hw_ci_redact_secrets(clone_log, gh_tok, g_ci.secrets.api_token);
		char msg[2304];
		snprintf(msg, sizeof(msg), "[holywisp-ci] auto-clone failed for %s (exit %d): %s\n", repo->full_name, rc,
		         clone_log[0] ? clone_log : "git clone failed");
		persist_run_files(r, msg);
	}
	return -1;
}

static void execute_ci_run(ci_run *r) {
	snprintf(t_ci_run_id, sizeof(t_ci_run_id), "%s", r->id);
	const hw_ci_repo *repo = hw_ci_find_repo(r->repo);
	char repo_dir[4096] = "";
	if (repo) hw_ci_resolve_repo_path(repo, repo_dir, sizeof(repo_dir));
	if (repo && !ci_is_dir(repo_dir)) {
		(void)ci_ensure_repo_cloned(repo, r, repo_dir, sizeof(repo_dir));
	}
	if (!repo || !ci_is_dir(repo_dir)) {
		snprintf(r->state, sizeof(r->state), "failure");
		snprintf(r->error, sizeof(r->error), "repo path unavailable");
		r->finished_at = (long long)time(NULL);
		persist_run_files(r, "[error] repo path unavailable\n");
		broadcast_run_finished_file(r->id);
		t_ci_run_id[0] = '\0';
		return;
	}
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	r->started_at = (long long)time(NULL);

	ci_run_hb_ctx hb;
	memset(&hb, 0, sizeof(hb));
	snprintf(hb.run_id, sizeof(hb.run_id), "%s", r->id);
	pthread_mutex_init(&hb.mu, NULL);
	pthread_cond_init(&hb.cv, NULL);
	pthread_t hb_tid;
	int hb_started = (pthread_create(&hb_tid, NULL, ci_run_hb_thread, &hb) == 0);

	char cache_dir[512], npm_cache_dir[544];
	snprintf(cache_dir, sizeof(cache_dir), "%s/%s", HW_CI_DEFAULT_CACHE_DIR, repo->slug);
	snprintf(npm_cache_dir, sizeof(npm_cache_dir), "%s/npm", cache_dir);
	mkdir_p(HW_CI_DEFAULT_CACHE_DIR);
	mkdir_p(cache_dir);
	mkdir_p(npm_cache_dir);

	const char *env_store[24];
	char env_back[24][512];
	build_scrubbed_env(env_store, 24, env_back, cache_dir);

	// Resolve HEAD sha for manual/API triggers when sha was not supplied.
	if (!r->sha[0]) {
		const char *rev_argv[] = {"git", "-C", repo_dir, "rev-parse", "HEAD", NULL};
		char rev_out[128] = "";
		if (run_exec_capture(NULL, rev_argv, env_store, 0, rev_out, sizeof(rev_out), NULL) == 0) {
			size_t rl = strlen(rev_out);
			while (rl > 0 && (rev_out[rl - 1] == '\n' || rev_out[rl - 1] == '\r')) rev_out[--rl] = '\0';
			if (is_valid_sha40(rev_out)) snprintf(r->sha, sizeof(r->sha), "%.40s", rev_out);
		}
	}

	(void)report_gh_status(r, "pending", "holywisp-ci running (C11)");

	// 3-way scheduler: prefer host-bench when up & uncongested (slot=1), else fall back to local runner.
	hw_ci_runner_cfg rcfg;
	char repo_cfg_steps[256] = "";
	char *repo_cfg_raw = calloc(1, 8192);
	int has_repo_cfg = load_repo_runner_cfg_ex(repo_dir, &rcfg, repo_cfg_raw, repo_cfg_raw ? 8192 : 0, repo_cfg_steps,
	                                           sizeof(repo_cfg_steps));
	(void)ghapp_report_check_run(r, &rcfg, "in_progress", NULL);
	ci_copy_runner_name(r->runner, sizeof(r->runner));
	ci_sync_run_to_store(r);
	const char *eff_steps = r->steps[0] ? r->steps : repo->default_steps;
	int has_cross = (strstr(eff_steps, "cross:") != NULL || strstr(eff_steps, "arm64-s22") != NULL);
	if (!has_cross && strcmp(rcfg.prefer, "bench") == 0 && r->sha[0] && strlen(r->sha) == 40) {
		hw_ci_bench_probe_result bi = hw_ci_bench_probe(0);
		int claimed = 0;
		if (bi.state == HW_BENCH_OK) {
			pthread_mutex_lock(&g_ci.mu);
			if (g_ci.bench_active < HW_CI_BENCH_MAX_CONCURRENT) {
				g_ci.bench_active++;
				claimed = 1;
			}
			pthread_mutex_unlock(&g_ci.mu);
		}
		if (claimed) {
			snprintf(r->runner, sizeof(r->runner), "host-bench");
			ci_sync_run_to_store(r);
			int fb = execute_ci_run_remote_bench(repo, r, &rcfg, env_store);
			pthread_mutex_lock(&g_ci.mu);
			if (g_ci.bench_active > 0) g_ci.bench_active--;
			pthread_mutex_unlock(&g_ci.mu);
			if (fb == 0 || ci_run_is_cancelled(r->id)) {
				clock_gettime(CLOCK_MONOTONIC, &t1);
				r->duration_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
				r->finished_at = (long long)time(NULL);
				int was_cancelled = ci_run_is_cancelled(r->id);
				t_ci_run_id[0] = '\0';
				if (was_cancelled) {
					r->cancelled = 1;
					snprintf(r->state, sizeof(r->state), "cancelled");
					if (!r->error[0]) snprintf(r->error, sizeof(r->error), "cancelled by user");
				}
				int failed = (strcmp(r->state, "success") != 0);
				if (r->target_count == 0) {
					ci_target_result *tr = &r->targets[r->target_count++];
					memset(tr, 0, sizeof(*tr));
					snprintf(tr->name, sizeof(tr->name), "linux-x64");
					snprintf(tr->status, sizeof(tr->status), "%s",
					         was_cancelled ? "cancelled" : (failed ? "failure" : "success"));
					tr->exit_code = was_cancelled ? 143 : (failed ? 1 : 0);
					tr->duration_ms = r->duration_ms;
					snprintf(tr->log, sizeof(tr->log), "%s on host-bench", r->state);
				}
				char done_line[256];
				snprintf(done_line, sizeof(done_line),
				         "[holywisp-ci] finished runner=host-bench state=%s durationMs=%ld\n", r->state,
				         r->duration_ms);
				persist_run_files(r, done_line);
				char desc[128];
				snprintf(desc, sizeof(desc), "%s in %.1fs on host-bench (C11)", r->state,
				         (double)r->duration_ms / 1000.0);
				int gh_cr_rc = ghapp_report_check_run(r, &rcfg, "completed",
				                                      was_cancelled ? "cancelled" : (failed ? "failure" : "success"));
				if (gh_cr_rc != 0 && !was_cancelled && !failed) {
					persist_run_files(
					    r, "[holywisp-ci] WARN: GitHub check-run write failed; keeping build state=success\n");
				}
				(void)report_gh_status(r, was_cancelled ? "error" : (failed ? "failure" : "success"), desc);
				broadcast_run_finished_file(r->id);
				if (hb_started) {
					pthread_mutex_lock(&hb.mu);
					hb.stop = 1;
					pthread_cond_signal(&hb.cv);
					pthread_mutex_unlock(&hb.mu);
					pthread_join(hb_tid, NULL);
				}
				pthread_cond_destroy(&hb.cv);
				pthread_mutex_destroy(&hb.mu);
				free(repo_cfg_raw);
				return;
			}
			// Reset state for clean local runner retry.
			ci_copy_runner_name(r->runner, sizeof(r->runner));
			r->error[0] = '\0';
			r->step_count = 0;
			r->target_count = 0;
		} else {
			char why[320];
			snprintf(why, sizeof(why),
			         "[holywisp-ci] runner=%s bench_state=%s load1=%.2f memAvailGiB=%.2f reason=%s\n",
			         ci_runner_name(), hw_ci_bench_state_name(bi.state), bi.load1, bi.mem_available_gib, bi.reason);
			persist_run_files(r, why);
		}
	}

	char ci_wdir[448];
	ci_work_dir(ci_wdir, sizeof(ci_wdir));
	mkdir_p(ci_wdir);
	{
		char pre_live_buf[128][128];
		const char *pre_live[128];
		char pre_warm_name[128] = "";
		if (r->sha[0]) snprintf(pre_warm_name, sizeof(pre_warm_name), "warm-%s-%.40s", repo->slug, r->sha);
		size_t n_pre_live = ci_collect_live_work_names(pre_live_buf, pre_live, 128, r->id, pre_warm_name);
		if (hw_ci_prune_work_dirs(ci_wdir, pre_live, n_pre_live, hw_ci_work_ttl_sec(), hw_ci_work_max_keep()) > 0) {
			ci_git_prune_all_worktrees();
		}
	}
	char wt_path[512];
	snprintf(wt_path, sizeof(wt_path), "%s/%s", ci_wdir, r->id);

	int use_bwrap = g_ci.bwrap_ok;
	r->sandboxed = use_bwrap;
	int created_wt = 0;
	int warm_wt = 0;
	int used_fallback_wt = 0;
	char warm_path[512];
	warm_path[0] = '\0';
	const char *cwd = repo_dir;

	// Auto-discover all node_modules directories (up to depth 3, e.g. pnpm workspaces like kewl)
	// and bind-mount them inside bwrap so realpathSync stays inside the worktree root.
	ci_nm_bind_set *nm_set = calloc(1, sizeof(*nm_set));
	ci_ro_bind *ro_binds = nm_set ? nm_set->binds : NULL;
	size_t n_ro_binds = 0;

	if (r->sha[0] && strlen(r->sha) == 40) {
		struct timespec wt0, wt1;
		clock_gettime(CLOCK_MONOTONIC, &wt0);
		char obj_ref[80];
		snprintf(obj_ref, sizeof(obj_ref), "%s^{commit}", r->sha);
		int sha_in_repo = 0;
		const char *cat_argv[] = {"git", "-C", repo_dir, "cat-file", "-e", obj_ref, NULL};
		if (run_exec_capture(NULL, cat_argv, env_store, 0, NULL, 0, NULL) == 0) {
			sha_in_repo = 1;
		} else {
			const char *fetch_argv[] = {"git", "-C", repo_dir, "fetch", "--quiet", "origin", NULL};
			extern char **environ;
			(void)run_exec_capture(NULL, fetch_argv, (const char *const *)environ, 0, NULL, 0, NULL);
			if (run_exec_capture(NULL, cat_argv, env_store, 0, NULL, 0, NULL) == 0) sha_in_repo = 1;
		}
		const char *wt_argv[] = {"git", "-C", repo_dir, "worktree", "add", "--detach", wt_path, r->sha, NULL};
		char wt_log[2048] = "";
		// A warm worktree is one the engine already built at this exact commit for this repo.
		// Re-running the same commit should not pay for the checkout again, and it should keep
		// the build directory the last run filled, because that is where the speed comes from.
		// Key by both repo slug and commit sha so one repo can never reuse another repo's tree
		// if a trigger supplies a mismatched sha.
		// Serialize warm-worktree lookup and creation only (not step execution) so two
		// concurrent cold runs for the same commit never race inside `git worktree add`.
		char warm_path_local[512];
		int wn = snprintf(warm_path_local, sizeof(warm_path_local), "%s/warm-%s-%.40s", ci_wdir, repo->slug, r->sha);
		if (wn < 0 || (size_t)wn >= sizeof(warm_path_local)) {
			warm_path_local[0] = '\0';
			warm_path[0] = '\0';
		} else {
			snprintf(warm_path, sizeof(warm_path), "%s", warm_path_local);
		}
		int need_dep_scan = 0;
		pthread_mutex_lock(&g_ci_worktree_mu);
		int warm_ok = 0;
		if (!sha_in_repo) {
			snprintf(wt_log, sizeof(wt_log), "commit %.40s not found in repo %s", r->sha, repo->full_name);
		} else if (warm_path[0] && file_exists(warm_path)) {
			// Confirm the warm tree really is at this commit before using it.
			const char *rev_argv[] = {"git", "-C", warm_path, "rev-parse", "HEAD", NULL};
			char rev_out[128] = "";
			if (run_exec_capture(NULL, rev_argv, env_store, 0, rev_out, sizeof(rev_out), NULL) == 0) {
				char *nl = strchr(rev_out, '\n');
				if (nl) *nl = '\0';
				if (strncmp(rev_out, r->sha, 40) == 0) warm_ok = 1;
			}
		}
		if (!sha_in_repo) {
			// Refuse to reuse another repo's worktree or check out a missing commit.
			cwd = NULL;
		} else if (warm_ok) {
			// Reuse it: the build directory inside it is already filled.
			// Claim the lease and refresh mtime immediately under g_ci_worktree_mu so a
			// concurrent prune measures age from this run's claim time, never the prior run.
			warm_wt = 1;
			cwd = warm_path;
			(void)hw_ci_touch_dir_lease(cwd, r->id);
			need_dep_scan = 1;
			clock_gettime(CLOCK_MONOTONIC, &wt1);
			r->worktree_setup_ms = (wt1.tv_sec - wt0.tv_sec) * 1000L + (wt1.tv_nsec - wt0.tv_nsec) / 1000000L;
		} else {
			// Cold: check the commit out at the repo+sha-keyed path, so the next run of this
			// same commit finds the tree and the build directory inside it.
			char warm_wt_argv[512];
			const char *warm_argv[9];
			int wi = 0;
			snprintf(warm_wt_argv, sizeof(warm_wt_argv), "%s", warm_path);
			warm_argv[wi++] = "git";
			warm_argv[wi++] = "-C";
			warm_argv[wi++] = repo_dir;
			warm_argv[wi++] = "worktree";
			warm_argv[wi++] = "add";
			warm_argv[wi++] = "--detach";
			warm_argv[wi++] = warm_wt_argv;
			warm_argv[wi++] = r->sha;
			warm_argv[wi] = NULL;
			if (warm_path[0] && run_exec_capture(NULL, warm_argv, env_store, 0, wt_log, sizeof(wt_log), NULL) == 0) {
				created_wt = 1;
				cwd = warm_path;
				(void)hw_ci_touch_dir_lease(cwd, r->id);
				need_dep_scan = 1;
				clock_gettime(CLOCK_MONOTONIC, &wt1);
				r->worktree_setup_ms = (wt1.tv_sec - wt0.tv_sec) * 1000L + (wt1.tv_nsec - wt0.tv_nsec) / 1000000L;
			} else if (run_exec_capture(NULL, wt_argv, env_store, 0, wt_log, sizeof(wt_log), NULL) == 0) {
				// The repo+sha-keyed path could not be used, so fall back to a tree named
				// after the run, which is removed immediately when the run ends.
				used_fallback_wt = 1;
				cwd = wt_path;
				(void)hw_ci_touch_dir_lease(cwd, r->id);
				need_dep_scan = 1;
				clock_gettime(CLOCK_MONOTONIC, &wt1);
				r->worktree_setup_ms = (wt1.tv_sec - wt0.tv_sec) * 1000L + (wt1.tv_nsec - wt0.tv_nsec) / 1000000L;
			}
		}
		pthread_mutex_unlock(&g_ci_worktree_mu);
		if (need_dep_scan) {
			struct timespec dep0, dep1;
			clock_gettime(CLOCK_MONOTONIC, &dep0);
			if (nm_set) {
				discover_node_modules_rec(repo_dir, cwd, "", 0, use_bwrap, nm_set);
				n_ro_binds = nm_set->count;
			}
			clock_gettime(CLOCK_MONOTONIC, &dep1);
			r->dep_install_ms = (dep1.tv_sec - dep0.tv_sec) * 1000L + (dep1.tv_nsec - dep0.tv_nsec) / 1000000L;
		}
	}

	if (use_bwrap && nm_set && nm_set->count < MAX_NM_BINDS) {
		size_t idx = nm_set->count++;
		snprintf(nm_set->src[idx], sizeof(nm_set->src[idx]), "%s", cache_dir);
		snprintf(nm_set->dst[idx], sizeof(nm_set->dst[idx]), "%s", cache_dir);
		nm_set->binds[idx].src = nm_set->src[idx];
		nm_set->binds[idx].dst = nm_set->dst[idx];
		n_ro_binds = nm_set->count;
	}

	// Re-load .holywisp-ci.json from the checked-out worktree so the commit under test
	// controls its own step commands and step list, falling back to repo_dir when absent.
	char wt_cfg_steps[256] = "";
	int has_wt_cfg = 0;
	if (strcmp(cwd, repo_dir) != 0) {
		hw_ci_runner_cfg *wt_rcfg = calloc(1, sizeof(*wt_rcfg));
		char *wt_cfg_raw = calloc(1, 8192);
		if (wt_rcfg) {
			has_wt_cfg = load_repo_runner_cfg_ex(cwd, wt_rcfg, wt_cfg_raw, wt_cfg_raw ? 8192 : 0, wt_cfg_steps,
			                                     sizeof(wt_cfg_steps));
			if (has_wt_cfg) {
				int raw_diff = (repo_cfg_raw && wt_cfg_raw) ? (strcmp(repo_cfg_raw, wt_cfg_raw) != 0) : 0;
				int cfg_diff = (!has_repo_cfg || raw_diff || memcmp(&rcfg, wt_rcfg, sizeof(rcfg)) != 0 ||
				                strcmp(repo_cfg_steps, wt_cfg_steps) != 0);
				if (cfg_diff) {
					char repo_cmds[256], wt_cmds[256];
					format_cfg_step_names(&rcfg, repo_cmds, sizeof(repo_cmds));
					format_cfg_step_names(wt_rcfg, wt_cmds, sizeof(wt_cmds));
					char cfg_msg[2048];
					snprintf(cfg_msg, sizeof(cfg_msg),
					         "[holywisp-ci] runner-config repo=%s sha=%s source=worktree "
					         "worktree_steps=%s repo_steps=%s worktree_cmds=%s repo_cmds=%s\n",
					         r->repo, r->sha[0] ? r->sha : "(none)", wt_cfg_steps[0] ? wt_cfg_steps : "(none)",
					         repo_cfg_steps[0] ? repo_cfg_steps : "(none)", wt_cmds, repo_cmds);
					fprintf(stderr, "%s", cfg_msg);
					fflush(stderr);
					persist_run_files(r, cfg_msg);
				}
				rcfg = *wt_rcfg;
			} else if (has_repo_cfg) {
				char repo_cmds[256];
				format_cfg_step_names(&rcfg, repo_cmds, sizeof(repo_cmds));
				char cfg_msg[2048];
				snprintf(cfg_msg, sizeof(cfg_msg),
				         "[holywisp-ci] runner-config repo=%s sha=%s source=repo-fallback "
				         "worktree_steps=(missing) repo_steps=%s repo_cmds=%s\n",
				         r->repo, r->sha[0] ? r->sha : "(none)", repo_cfg_steps[0] ? repo_cfg_steps : "(none)",
				         repo_cmds);
				fprintf(stderr, "%s", cfg_msg);
				fflush(stderr);
				persist_run_files(r, cfg_msg);
			}
		}
		free(wt_cfg_raw);
		free(wt_rcfg);
	}
	free(repo_cfg_raw);

	// Isolate <warm_path>/target per run under /tmp/holywisp-ci/out/<runId>/target so concurrent
	// runs on the same commit keep reusing the warm checkout and CARGO_TARGET_DIR without racing
	// on deterministic rustc/linker intermediates (e.g. target/check_fidelity.*.rcgu.o).
	char run_out_dir[512] = "";
	char run_target_dir[544] = "";
	int created_run_target = 0;
	if (use_bwrap && nm_set && nm_set->count < MAX_NM_BINDS && warm_path[0] && strcmp(cwd, warm_path) == 0) {
		char cargo_toml[544];
		char target_dst[544];
		snprintf(cargo_toml, sizeof(cargo_toml), "%s/Cargo.toml", warm_path);
		snprintf(target_dst, sizeof(target_dst), "%s/target", warm_path);
		struct stat tst;
		int target_is_dir = (stat(target_dst, &tst) == 0 && S_ISDIR(tst.st_mode));
		int cmds_use_target = 0;
		for (int i = 0; i < rcfg.cmd_count && i < HW_CI_MAX_STEP_CMDS; i++) {
			if (strstr(rcfg.cmd_vals[i], "target/") != NULL) {
				cmds_use_target = 1;
				break;
			}
		}
		if (file_exists(cargo_toml) || target_is_dir || cmds_use_target) {
			int dst_ok = target_is_dir;
			if (!dst_ok && stat(target_dst, &tst) != 0 && errno == ENOENT) {
				if (mkdir(target_dst, 0755) == 0 ||
				    (errno == EEXIST && stat(target_dst, &tst) == 0 && S_ISDIR(tst.st_mode))) {
					dst_ok = 1;
				}
			}
			if (dst_ok) {
				char out_root[448];
				ci_out_root(out_root, sizeof(out_root));
				snprintf(run_out_dir, sizeof(run_out_dir), "%s/%s", out_root, r->id);
				snprintf(run_target_dir, sizeof(run_target_dir), "%s/target", run_out_dir);
				mkdir_p(run_target_dir);
				if (file_exists(run_target_dir)) {
					size_t idx = nm_set->count++;
					snprintf(nm_set->src[idx], sizeof(nm_set->src[idx]), "%s", run_target_dir);
					snprintf(nm_set->dst[idx], sizeof(nm_set->dst[idx]), "%s", target_dst);
					nm_set->binds[idx].src = nm_set->src[idx];
					nm_set->binds[idx].dst = nm_set->dst[idx];
					n_ro_binds = nm_set->count;
					created_run_target = 1;
					char tmsg[1280];
					snprintf(tmsg, sizeof(tmsg), "[holywisp-ci] target-isolation run=%s host=%s mount=%s\n", r->id,
					         run_target_dir, target_dst);
					persist_run_files(r, tmsg);
				}
			}
		}
	}

	char step_list[256];
	const char *selected_steps = r->steps[0] ? r->steps : repo->default_steps;
	if (has_wt_cfg && wt_cfg_steps[0] && (!r->steps[0] || strcmp(r->steps, repo->default_steps) == 0)) {
		selected_steps = wt_cfg_steps;
	}
	snprintf(step_list, sizeof(step_list), "%s", selected_steps);
	r->step_count = 0;
	{
		char copy[256];
		snprintf(copy, sizeof(copy), "%s", step_list);
		char *save = NULL;
		for (char *tok = strtok_r(copy, ",", &save); tok && r->step_count < MAX_CI_STEPS;
		     tok = strtok_r(NULL, ",", &save)) {
			while (*tok == ' ') tok++;
			if (!*tok) continue;
			ci_step_result *sr = &r->step_results[r->step_count++];
			memset(sr, 0, sizeof(*sr));
			snprintf(sr->name, sizeof(sr->name), "%s", tok);
			snprintf(sr->status, sizeof(sr->status), "pending");
		}
	}
	persist_run_files(r, NULL);
	{
		char ev[1024];
		snprintf(ev, sizeof(ev),
		         "{\"id\":\"%s\",\"repo\":\"%s\",\"slug\":\"%s\",\"sha\":\"%s\",\"branch\":\"%s\","
		         "\"status\":\"queued\",\"conclusion\":null,\"startedAt\":0,\"durationMs\":0,"
		         "\"url\":\"%s/runs/%s\"}",
		         r->id, r->repo, r->slug, r->sha, r->branch, g_ci.secrets.public_url, r->id);
		sse_broadcast_event("run_queued", ev);
	}

	int has_build_step = 0;
	int parallel_count = 0;
	for (int i = 0; i < r->step_count; i++) {
		if (strcmp(r->step_results[i].name, "build") == 0) has_build_step = 1;
		if (is_parallel_ci_step(r->step_results[i].name)) parallel_count++;
	}
	int use_parallel = (!has_build_step && parallel_count > 1);

	int cwd_in_work_root = (cwd && strncmp(cwd, ci_wdir, strlen(ci_wdir)) == 0 && cwd[strlen(ci_wdir)] == '/');
	if (cwd_in_work_root) (void)hw_ci_touch_dir_lease(cwd, r->id);
	if (run_out_dir[0]) (void)hw_ci_touch_dir_lease(run_out_dir, r->id);

	int failed = 0;
	char disk_err[512] = "";
	{
		char live_buf[128][128];
		const char *live_ptrs[128];
		char cur_warm_name[128] = "";
		if (r->sha[0]) snprintf(cur_warm_name, sizeof(cur_warm_name), "warm-%s-%.40s", repo->slug, r->sha);
		size_t n_live = ci_collect_live_work_names(live_buf, live_ptrs, 128, r->id, cur_warm_name);
		unsigned long ttl_sec = hw_ci_work_ttl_sec();

		char odir[512], wndir[512];
		ci_out_root(odir, sizeof(odir));
		ci_wine_root(wndir, sizeof(wndir));
		(void)hw_ci_prune_stale_work_dirs(odir, live_ptrs, n_live, ttl_sec);
		(void)hw_ci_prune_stale_work_dirs(wndir, live_ptrs, n_live, ttl_sec);

		char ccache_dir[512] = "";
		const char *home = getenv("HOME");
		if (home && home[0]) snprintf(ccache_dir, sizeof(ccache_dir), "%s/.cache/ccache", home);

		size_t pruned_work = 0;
		int space_rc = hw_ci_preflight_disk_space(ci_wdir, cache_dir, ccache_dir, live_ptrs, n_live, ci_min_free_mb(),
		                                          ttl_sec, &pruned_work, disk_err, sizeof(disk_err));
		if (pruned_work > 0) {
			char pmsg[640];
			snprintf(pmsg, sizeof(pmsg), "[holywisp-ci] pruned %zu stale work dir(s) under %s (ttl=%lus)\n",
			         pruned_work, ci_wdir, ttl_sec);
			persist_run_files(r, pmsg);
			ci_git_prune_all_worktrees();
		}
		if (space_rc != 0) {
			failed = 1;
			snprintf(r->error, sizeof(r->error), "%.*s", (int)(sizeof(r->error) - 1), disk_err);
			size_t elen = strlen(r->error);
			while (elen > 0 && (r->error[elen - 1] == '\n' || r->error[elen - 1] == '\r')) r->error[--elen] = '\0';
			persist_run_files(r, disk_err);
			for (int i = 0; i < r->step_count; i++) {
				snprintf(r->step_results[i].status, sizeof(r->step_results[i].status), "skipped");
			}
		}
	}
	if (failed) {
		/* Steps already marked skipped after disk space preflight failure. */
	} else if (!use_parallel) {
		char *log_buf = calloc(1, 262144);
		for (int i = 0; i < r->step_count; i++) {
			ci_step_result *sr = &r->step_results[i];
			if (failed || ci_run_is_cancelled(r->id)) {
				snprintf(sr->status, sizeof(sr->status), "skipped");
				continue;
			}
			snprintf(sr->status, sizeof(sr->status), "running");
			if (cwd_in_work_root) (void)hw_ci_touch_dir_lease(cwd, r->id);
			if (run_out_dir[0]) (void)hw_ci_touch_dir_lease(run_out_dir, r->id);
			struct timespec rt0, rt1;
			clock_gettime(CLOCK_REALTIME, &rt0);
			sr->started_at_ms = (long long)rt0.tv_sec * 1000LL + (long long)(rt0.tv_nsec / 1000000L);
			long sdur = 0;
			char hdr[PATH_MAX + 256];
			snprintf(hdr, sizeof(hdr), "[step:%s] sandbox=%s cwd=%s\n", sr->name, use_bwrap ? "bwrap" : "env-scrub",
			         cwd);
			persist_run_files(r, hdr);
			if (log_buf) log_buf[0] = '\0';
			int rc = run_ci_step_with_retry(repo, &rcfg, r, cwd, sr->name, use_bwrap, ro_binds, n_ro_binds, env_store,
			                                log_buf, 262144, &sdur, sr);
			clock_gettime(CLOCK_REALTIME, &rt1);
			sr->finished_at_ms = (long long)rt1.tv_sec * 1000LL + (long long)(rt1.tv_nsec / 1000000L);
			sr->exit_code = rc;
			sr->duration_ms = sdur;
			snprintf(sr->status, sizeof(sr->status), "%s", rc == 0 ? "success" : "failure");
			if (log_buf) {
				hw_ci_redact_secrets(log_buf, g_ci.secrets.webhook_secret, g_ci.secrets.api_token);
				persist_run_files(r, log_buf);
			}
			if (rc != 0) {
				failed = 1;
				snprintf(r->error, sizeof(r->error), "step '%s' exited %d", sr->name, rc);
			}
		}
		free(log_buf);
	} else {
		// Run non-parallel steps first sequentially, then launch lint/typecheck/test concurrently.
		char *seq_log = calloc(1, 262144);
		for (int i = 0; i < r->step_count; i++) {
			ci_step_result *sr = &r->step_results[i];
			if (is_parallel_ci_step(sr->name)) continue;
			if (failed) {
				snprintf(sr->status, sizeof(sr->status), "skipped");
				continue;
			}
			snprintf(sr->status, sizeof(sr->status), "running");
			if (cwd_in_work_root) (void)hw_ci_touch_dir_lease(cwd, r->id);
			if (run_out_dir[0]) (void)hw_ci_touch_dir_lease(run_out_dir, r->id);
			struct timespec rt0, rt1;
			clock_gettime(CLOCK_REALTIME, &rt0);
			sr->started_at_ms = (long long)rt0.tv_sec * 1000LL + (long long)(rt0.tv_nsec / 1000000L);
			long sdur = 0;
			char hdr[PATH_MAX + 256];
			snprintf(hdr, sizeof(hdr), "[step:%s] sandbox=%s cwd=%s\n", sr->name, use_bwrap ? "bwrap" : "env-scrub",
			         cwd);
			persist_run_files(r, hdr);
			if (seq_log) seq_log[0] = '\0';
			int rc = run_ci_step_with_retry(repo, &rcfg, r, cwd, sr->name, use_bwrap, ro_binds, n_ro_binds, env_store,
			                                seq_log, 262144, &sdur, sr);
			clock_gettime(CLOCK_REALTIME, &rt1);
			sr->finished_at_ms = (long long)rt1.tv_sec * 1000LL + (long long)(rt1.tv_nsec / 1000000L);
			sr->exit_code = rc;
			sr->duration_ms = sdur;
			snprintf(sr->status, sizeof(sr->status), "%s", rc == 0 ? "success" : "failure");
			if (seq_log) {
				hw_ci_redact_secrets(seq_log, g_ci.secrets.webhook_secret, g_ci.secrets.api_token);
				persist_run_files(r, seq_log);
			}
			{
				char ev[1024];
				snprintf(ev, sizeof(ev),
				         "{\"id\":\"%s\",\"repo\":\"%s\",\"slug\":\"%s\",\"status\":\"in_progress\","
				         "\"step\":{\"name\":\"%s\",\"status\":\"%s\",\"exitCode\":%d,\"durationMs\":%ld,"
				         "\"startedAtMs\":%lld,\"finishedAtMs\":%lld}}",
				         r->id, r->repo, r->slug, sr->name, sr->status, sr->exit_code, sr->duration_ms,
				         sr->started_at_ms, sr->finished_at_ms);
				sse_broadcast_event("run_progress", ev);
			}
			if (rc != 0) {
				failed = 1;
				snprintf(r->error, sizeof(r->error), "step '%s' exited %d", sr->name, rc);
			}
		}
		free(seq_log);

		if (failed) {
			for (int i = 0; i < r->step_count; i++) {
				if (is_parallel_ci_step(r->step_results[i].name)) {
					snprintf(r->step_results[i].status, sizeof(r->step_results[i].status), "skipped");
				}
			}
		} else {
			pthread_mutex_t step_mu;
			pthread_mutex_init(&step_mu, NULL);
			ci_step_job jobs[MAX_CI_STEPS];
			pthread_t tids[MAX_CI_STEPS];
			int started[MAX_CI_STEPS];
			int njobs = 0;

			pthread_mutex_lock(&step_mu);
			for (int i = 0; i < r->step_count && njobs < MAX_CI_STEPS; i++) {
				ci_step_result *sr = &r->step_results[i];
				if (!is_parallel_ci_step(sr->name)) continue;
				snprintf(sr->status, sizeof(sr->status), "running");
				if (cwd_in_work_root) (void)hw_ci_touch_dir_lease(cwd, r->id);
				if (run_out_dir[0]) (void)hw_ci_touch_dir_lease(run_out_dir, r->id);
				struct timespec rt0;
				clock_gettime(CLOCK_REALTIME, &rt0);
				sr->started_at_ms = (long long)rt0.tv_sec * 1000LL + (long long)(rt0.tv_nsec / 1000000L);
				char hdr[PATH_MAX + 256];
				snprintf(hdr, sizeof(hdr), "[step:%s] sandbox=%s cwd=%s parallel=1\n", sr->name,
				         use_bwrap ? "bwrap" : "env-scrub", cwd);
				persist_run_files(r, hdr);

				ci_step_job *j = &jobs[njobs];
				memset(j, 0, sizeof(*j));
				j->repo = repo;
				j->rcfg = &rcfg;
				j->run = r;
				j->sr = sr;
				j->cwd = cwd;
				j->use_bwrap = use_bwrap;
				j->ro_binds = ro_binds;
				j->n_ro_binds = n_ro_binds;
				j->envp = env_store;
				j->log_cap = 262144;
				j->log_buf = calloc(1, j->log_cap);
				j->mu = &step_mu;
				j->failed = &failed;
				started[njobs] = 0;
				if (pthread_create(&tids[njobs], NULL, ci_step_job_thread, j) == 0) {
					started[njobs] = 1;
				} else {
					j->rc = run_ci_step_with_retry(repo, &rcfg, r, cwd, sr->name, use_bwrap, ro_binds, n_ro_binds,
					                               env_store, j->log_buf, j->log_cap, &j->dur_ms, sr);
					struct timespec rt1;
					clock_gettime(CLOCK_REALTIME, &rt1);
					sr->finished_at_ms = (long long)rt1.tv_sec * 1000LL + (long long)(rt1.tv_nsec / 1000000L);
					sr->exit_code = j->rc;
					sr->duration_ms = j->dur_ms;
					snprintf(sr->status, sizeof(sr->status), "%s", j->rc == 0 ? "success" : "failure");
					if (j->log_buf && j->log_buf[0]) {
						hw_ci_redact_secrets(j->log_buf, g_ci.secrets.webhook_secret, g_ci.secrets.api_token);
						char out_hdr[256];
						snprintf(out_hdr, sizeof(out_hdr), "[step:%s:output exit=%d ms=%ld]\n", sr->name, j->rc,
						         j->dur_ms);
						persist_run_files(r, out_hdr);
						persist_run_files(r, j->log_buf);
					}
					if (j->rc != 0 && !failed) {
						failed = 1;
						snprintf(r->error, sizeof(r->error), "step '%s' exited %d", sr->name, j->rc);
					}
				}
				njobs++;
			}
			pthread_mutex_unlock(&step_mu);

			for (int i = 0; i < njobs; i++) {
				if (started[i]) pthread_join(tids[i], NULL);
				free(jobs[i].log_buf);
			}
			pthread_mutex_destroy(&step_mu);
		}
	}

	if (cwd_in_work_root) hw_ci_release_dir_lease(cwd, r->id);
	if (run_out_dir[0]) hw_ci_release_dir_lease(run_out_dir, r->id);

	if (used_fallback_wt && wt_path[0]) {
		// Single-use fallback run-id worktree: always remove immediately on run completion.
		if (ci_rm_rf(wt_path) == 0) ci_git_prune_all_worktrees();
	} else if (created_wt || warm_wt) {
		// Keep the warm tree's mtime fresh only when warm retention is enabled.
		if (hw_ci_work_max_keep() > 0) (void)touch_path(warm_path);
	}
	if (created_run_target && run_target_dir[0]) {
		(void)ci_rm_rf(run_target_dir);
		(void)rmdir(run_out_dir);
	}
	{
		char out_root[448], wine_root[448], p_out[512], p_wine[512];
		ci_out_root(out_root, sizeof(out_root));
		ci_wine_root(wine_root, sizeof(wine_root));
		snprintf(p_out, sizeof(p_out), "%s/%s", out_root, r->id);
		snprintf(p_wine, sizeof(p_wine), "%s/%s", wine_root, r->id);
		(void)ci_rm_rf(p_out);
		(void)ci_rm_rf(p_wine);
	}
	free(nm_set);

	clock_gettime(CLOCK_MONOTONIC, &t1);
	r->duration_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
	r->finished_at = (long long)time(NULL);
	int was_cancelled = ci_run_is_cancelled(r->id);
	t_ci_run_id[0] = '\0';
	if (was_cancelled) {
		r->cancelled = 1;
		snprintf(r->state, sizeof(r->state), "cancelled");
		if (!r->error[0]) snprintf(r->error, sizeof(r->error), "cancelled by user");
	} else {
		snprintf(r->state, sizeof(r->state), "%s", failed ? "failure" : "success");
		// Remember whether this repo is red, so the queue can put a fix for a broken
		// repo ahead of a fresh run of a healthy one. Red is cleared by a green run.
		ci_repo_set_red(r->repo, failed ? 1 : 0);
	}
	if (r->target_count == 0) {
		ci_target_result *tr = &r->targets[r->target_count++];
		memset(tr, 0, sizeof(*tr));
		snprintf(tr->name, sizeof(tr->name), "linux-x64");
		snprintf(tr->status, sizeof(tr->status), "%s", was_cancelled ? "cancelled" : (failed ? "failure" : "success"));
		tr->exit_code = was_cancelled ? 143 : (failed ? 1 : 0);
		for (int i = 0; i < r->step_count; i++) {
			if (strcmp(r->step_results[i].status, "failure") == 0) {
				tr->exit_code = r->step_results[i].exit_code ? r->step_results[i].exit_code : 1;
				break;
			}
		}
		tr->duration_ms = r->duration_ms;
		snprintf(tr->log, sizeof(tr->log), "%s",
		         r->error[0]
		             ? r->error
		             : (was_cancelled ? "cancelled" : (failed ? "failed on linux-x64" : "success on linux-x64")));
	}
	char done_line[256];
	snprintf(done_line, sizeof(done_line), "[holywisp-ci] finished state=%s durationMs=%ld\n", r->state,
	         r->duration_ms);
	persist_run_files(r, done_line);
	{
		char jp[1024];
		snprintf(jp, sizeof(jp), "%s/%s.json", ci_runs_dir(), r->id);
		FILE *jf = fopen(jp, "r");
		if (jf) {
			char rbuf[16384];
			size_t rn = fread(rbuf, 1, sizeof(rbuf) - 1, jf);
			fclose(jf);
			while (rn > 0 && (rbuf[rn - 1] == '\n' || rbuf[rn - 1] == '\r')) rn--;
			rbuf[rn] = '\0';
			if (rn > 2) sse_broadcast_event("run_finished", rbuf);
		}
	}

	char desc[128];
	snprintf(desc, sizeof(desc), "%s in %.1fs on %s (C11)", r->state, (double)r->duration_ms / 1000.0,
	         r->runner[0] ? r->runner : ci_runner_name());
	int gh_cr_rc = ghapp_report_check_run(r, &rcfg, "completed",
	                                      was_cancelled ? "cancelled" : (failed ? "failure" : "success"));
	if (gh_cr_rc != 0 && !was_cancelled && !failed) {
		persist_run_files(r, "[holywisp-ci] WARN: GitHub check-run write failed; keeping build state=success\n");
	}
	(void)report_gh_status(r, was_cancelled ? "error" : (failed ? "failure" : "success"), desc);
	if (hb_started) {
		pthread_mutex_lock(&hb.mu);
		hb.stop = 1;
		pthread_cond_signal(&hb.cv);
		pthread_mutex_unlock(&hb.mu);
		pthread_join(hb_tid, NULL);
	}
	pthread_cond_destroy(&hb.cv);
	pthread_mutex_destroy(&hb.mu);
}

// The priority of a queued run. A run of a repo that is currently red outranks a run of
// a repo that was green, so a broken repo never sits behind nine healthy ones, and a
// person re-triggering a red repo outranks everything else. Among equal priorities the
// one that has waited longest goes first, which is the fairness rule.
#define HW_CI_PRIO_REQUEUED_RED 100
#define HW_CI_PRIO_REQUEUED     90
#define HW_CI_PRIO_RED          70
#define HW_CI_PRIO_NORMAL       50

// The last known state of a repo, so a run knows whether it is fixing something broken.
// Red is remembered until a run of that repo succeeds.
static int g_ci_repo_red[64];
static char g_ci_repo_red_name[64][128];

// How many runs are waiting for a slot. Reported in each run's JSON so the wait is
// visible instead of silent.
static int ci_queue_depth(void) {
	int n = 0;
	for (int i = 0; i < g_ci.count; i++) {
		if (strcmp(g_ci.runs[i].state, "queued") == 0) n++;
	}
	return n;
}

static int ci_repo_is_red(const char *repo) {
	if (!repo || !repo[0]) return 0;
	for (int i = 0; i < 64; i++) {
		if (g_ci_repo_red[i] && strcmp(g_ci_repo_red_name[i], repo) == 0) return 1;
	}
	return 0;
}

static void ci_repo_set_red(const char *repo, int red) {
	if (!repo || !repo[0]) return;
	for (int i = 0; i < 64; i++) {
		if (g_ci_repo_red_name[i][0] && strcmp(g_ci_repo_red_name[i], repo) == 0) {
			g_ci_repo_red[i] = red;
			return;
		}
	}
	if (!red) return;
	for (int i = 0; i < 64; i++) {
		if (!g_ci_repo_red_name[i][0]) {
			snprintf(g_ci_repo_red_name[i], sizeof(g_ci_repo_red_name[i]), "%s", repo);
			g_ci_repo_red[i] = red;
			return;
		}
	}
}

// The priority a fresh run of this repo gets.
static int ci_priority_for(const char *repo, int requeued) {
	int red = ci_repo_is_red(repo);
	if (requeued && red) return HW_CI_PRIO_REQUEUED_RED;
	if (requeued) return HW_CI_PRIO_REQUEUED;
	if (red) return HW_CI_PRIO_RED;
	return HW_CI_PRIO_NORMAL;
}

// Pick the queued run that should go next: the highest priority, and among equal
// priorities the one that has waited longest. Returns the index into g_ci.runs, or -1
// when nothing is queued. The caller holds g_ci.mu.
static int ci_pick_next_queued(void) {
	int best = -1;
	for (int i = 0; i < g_ci.count; i++) {
		if (strcmp(g_ci.runs[i].state, "queued") != 0) continue;
		if (g_ci.runs[i].cancelled) continue;
		if (best < 0) {
			best = i;
			continue;
		}
		if (g_ci.runs[i].priority > g_ci.runs[best].priority) {
			best = i;
			continue;
		}
		if (g_ci.runs[i].priority < g_ci.runs[best].priority) continue;
		// Equal priority: the one that has waited longest goes first.
		long long a = g_ci.runs[i].queued_at ? g_ci.runs[i].queued_at : g_ci.runs[i].created_at;
		long long b = g_ci.runs[best].queued_at ? g_ci.runs[best].queued_at : g_ci.runs[best].created_at;
		if (a < b) best = i;
	}
	return best;
}

static void *ci_worker_thread(void *arg) {
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&g_ci.mu);
		int idx = -1;
		while (!g_ci.stop && !g_ci.draining) {
			idx = ci_pick_next_queued();
			if (idx >= 0) break;
			pthread_cond_wait(&g_ci.cv, &g_ci.mu);
		}
		if (g_ci.stop || g_ci.draining) {
			pthread_mutex_unlock(&g_ci.mu);
			break;
		}
		snprintf(g_ci.runs[idx].state, sizeof(g_ci.runs[idx].state), "running");
		g_ci.queued = g_ci.queued > 0 ? g_ci.queued - 1 : 0;
		g_ci.active++;
		// Record how long this run waited for a slot, so the wait is visible in the
		// run's own JSON and on the run page.
		{
			long long q = g_ci.runs[idx].queued_at ? g_ci.runs[idx].queued_at : g_ci.runs[idx].created_at;
			g_ci.runs[idx].wait_ms = ((long long)time(NULL) - q) * 1000L;
			if (g_ci.runs[idx].wait_ms < 0) g_ci.runs[idx].wait_ms = 0;
		}
		ci_run local = g_ci.runs[idx];
		pthread_mutex_unlock(&g_ci.mu);

		execute_ci_run(&local);

		pthread_mutex_lock(&g_ci.mu);
		int was_cancelled = g_ci.runs[idx].cancelled;
		g_ci.runs[idx] = local;
		if (was_cancelled) {
			g_ci.runs[idx].cancelled = 1;
			snprintf(g_ci.runs[idx].state, sizeof(g_ci.runs[idx].state), "cancelled");
		}
		g_ci.active = g_ci.active > 0 ? g_ci.active - 1 : 0;
		pthread_mutex_unlock(&g_ci.mu);

		// Enforce work-dir TTL and LRU cap immediately after each run finishes.
		ci_prune_worktrees_now();
	}
	return NULL;
}

static int enqueue_ci_run(const char *repo_name, const char *branch, const char *sha, const char *event,
                          const char *steps, ci_run *out_run) {
	const hw_ci_repo *repo = hw_ci_find_repo(repo_name);
	if (!repo) return -1;
	pthread_mutex_lock(&g_ci.mu);
	if (g_ci.draining || g_ci.stop) {
		pthread_mutex_unlock(&g_ci.mu);
		return -2;
	}
	const char *br = (branch && branch[0]) ? branch : repo->default_branch;
	const char *eff_steps = (steps && steps[0]) ? steps : repo->default_steps;
	// Deduplicate identical queued runs (for example, duplicate webhook deliveries for the
	// same commit with different ghInstallationId values) instead of superseding the first.
	for (int i = 0; i < g_ci.count; i++) {
		if (strcmp(g_ci.runs[i].repo, repo->full_name) != 0 || strcmp(g_ci.runs[i].branch, br) != 0 ||
		    strcmp(g_ci.runs[i].state, "queued") != 0) {
			continue;
		}
		int same_sha = (sha && sha[0] && strcmp(g_ci.runs[i].sha, sha) == 0);
		int same_steps = (strcmp(g_ci.runs[i].steps, eff_steps) == 0);
		if (same_sha && same_steps) {
			int incoming_requeued = (event && (strcmp(event, "api") == 0 || strcmp(event, "manual") == 0)) ? 1 : 0;
			if (incoming_requeued && !g_ci.runs[i].requeued) {
				g_ci.runs[i].requeued = 1;
				g_ci.runs[i].priority = ci_priority_for(repo->full_name, 1);
			}
			if (out_run) *out_run = g_ci.runs[i];
			pthread_mutex_unlock(&g_ci.mu);
			return 0;
		}
	}
	char removed_ev[8][320];
	int nremoved = 0;
	for (int i = 0; i < g_ci.count; i++) {
		if (strcmp(g_ci.runs[i].repo, repo->full_name) == 0 && strcmp(g_ci.runs[i].branch, br) == 0 &&
		    strcmp(g_ci.runs[i].state, "queued") == 0) {
			// Do not let an empty-sha trigger wipe out a queued run that carries a real sha.
			if (!(sha && sha[0]) && g_ci.runs[i].sha[0]) continue;
			snprintf(g_ci.runs[i].state, sizeof(g_ci.runs[i].state), "superseded");
			if (g_ci.queued > 0) g_ci.queued--;
			persist_run_files(&g_ci.runs[i], "[holywisp-ci] superseded by newer run\n");
			if (nremoved < 8) {
				snprintf(removed_ev[nremoved++], sizeof(removed_ev[0]),
				         "{\"id\":\"%s\",\"repo\":\"%s\",\"slug\":\"%s\",\"status\":\"superseded\"}", g_ci.runs[i].id,
				         g_ci.runs[i].repo, g_ci.runs[i].slug);
			}
		}
	}
	int slot = -1;
	if (g_ci.count < MAX_CI_RUNS) {
		slot = g_ci.count++;
	} else {
		// Evict the oldest terminal slot so active/queued runs are never overwritten.
		for (int i = 0; i < MAX_CI_RUNS; i++) {
			if (strcmp(g_ci.runs[i].state, "queued") != 0 && strcmp(g_ci.runs[i].state, "running") != 0) {
				slot = i;
				break;
			}
		}
		if (slot < 0) {
			pthread_mutex_unlock(&g_ci.mu);
			return -1;
		}
	}
	ci_run *r = &g_ci.runs[slot];
	memset(r, 0, sizeof(*r));
	snprintf(r->id, sizeof(r->id), "%lx-%x", (unsigned long)time(NULL), (unsigned int)(rand() & 0xffff));
	snprintf(r->repo, sizeof(r->repo), "%s", repo->full_name);
	snprintf(r->slug, sizeof(r->slug), "%s", repo->slug);
	snprintf(r->branch, sizeof(r->branch), "%s", br);
	if (sha && sha[0]) snprintf(r->sha, sizeof(r->sha), "%s", sha);
	snprintf(r->event, sizeof(r->event), "%s", event ? event : "manual");
	snprintf(r->state, sizeof(r->state), "queued");
	snprintf(r->steps, sizeof(r->steps), "%s", (steps && steps[0]) ? steps : repo->default_steps);
	r->created_at = (long long)time(NULL);
	r->queued_at = r->created_at;
	// A run asked for by a person outranks a run that arrived on a webhook, and a run
	// of a repo that is currently red outranks a run of a repo that was green.
	r->requeued = (event && (strcmp(event, "api") == 0 || strcmp(event, "manual") == 0)) ? 1 : 0;
	r->priority = ci_priority_for(repo->full_name, r->requeued);
	g_ci.queued++;
	persist_run_files(r, NULL);
	char queued_ev[1024];
	snprintf(queued_ev, sizeof(queued_ev),
	         "{\"id\":\"%s\",\"repo\":\"%s\",\"slug\":\"%s\",\"sha\":\"%s\",\"branch\":\"%s\","
	         "\"status\":\"queued\",\"conclusion\":null,\"startedAt\":0,\"durationMs\":0,"
	         "\"url\":\"%s/runs/%s\"}",
	         r->id, r->repo, r->slug, r->sha, r->branch, g_ci.secrets.public_url, r->id);
	if (out_run) *out_run = *r;
	pthread_cond_signal(&g_ci.cv);
	pthread_mutex_unlock(&g_ci.mu);

	// Broadcast outside g_ci.mu so slow SSE/WS listeners never stall enqueue or webhooks.
	for (int i = 0; i < nremoved; i++) {
		sse_broadcast_event("run_removed", removed_ev[i]);
	}
	sse_broadcast_event("run_queued", queued_ev);
	return 0;
}

// --- HTTP/1.1 API & static Astro UI server ---

#define HW_CI_HTTP_RCVTIMEO_S       5
#define HW_CI_HTTP_SNDTIMEO_S       5
#define HW_CI_HTTP_READ_DEADLINE_S  10
#define HW_CI_HTTP_WRITE_DEADLINE_S 10
#define HW_CI_HTTP_IDLE_MS          5000
#define HW_CI_HTTP_WORKERS          16
#define HW_CI_HTTP_QUEUE_CAP        64
#define HW_CI_HTTP_MAX_PENDING      128

static long long ci_monotonic_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000LL);
}

static int write_all_fd(int fd, const void *buf, size_t len) {
	const char *p = (const char *)buf;
	size_t off = 0;
	long long deadline_ms = ci_monotonic_ms() + HW_CI_HTTP_WRITE_DEADLINE_S * 1000LL;
	while (off < len) {
		if (ci_monotonic_ms() >= deadline_ms) return -1;
		ssize_t w = send(fd, p + off, len - off, MSG_NOSIGNAL);
		if (w < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (w == 0) return -1;
		off += (size_t)w;
	}
	return 0;
}

static void send_http_typed_cc(int fd, int status, const char *status_text, const char *content_type,
                               const char *cache_control, const void *body, size_t blen) {
	char hdr[640];
	int hlen = snprintf(hdr, sizeof(hdr),
	                    "HTTP/1.1 %d %s\r\n"
	                    "Content-Type: %s\r\n"
	                    "Content-Length: %zu\r\n"
	                    "%s%s%s"
	                    "X-Content-Type-Options: nosniff\r\n"
	                    "Connection: close\r\n\r\n",
	                    status, status_text, content_type, blen, cache_control ? "Cache-Control: " : "",
	                    cache_control ? cache_control : "", cache_control ? "\r\n" : "");
	if (hlen > 0 && write_all_fd(fd, hdr, (size_t)hlen) == 0 && blen > 0) {
		(void)write_all_fd(fd, body, blen);
	}
}

static void send_http_typed(int fd, int status, const char *status_text, const char *content_type, const void *body,
                            size_t blen) {
	send_http_typed_cc(fd, status, status_text, content_type, NULL, body, blen);
}

static void send_http(int fd, int status, const char *status_text, const char *body) {
	send_http_typed(fd, status, status_text, "application/json; charset=utf-8", body, strlen(body));
}

static const char *mime_type_for_path(const char *path) {
	const char *dot = strrchr(path, '.');
	if (!dot) return "application/octet-stream";
	if (strcmp(dot, ".html") == 0) return "text/html; charset=utf-8";
	if (strcmp(dot, ".css") == 0) return "text/css; charset=utf-8";
	if (strcmp(dot, ".js") == 0 || strcmp(dot, ".mjs") == 0) return "application/javascript; charset=utf-8";
	if (strcmp(dot, ".json") == 0 || strcmp(dot, ".map") == 0) return "application/json; charset=utf-8";
	if (strcmp(dot, ".svg") == 0) return "image/svg+xml";
	if (strcmp(dot, ".png") == 0) return "image/png";
	if (strcmp(dot, ".ico") == 0) return "image/x-icon";
	if (strcmp(dot, ".woff2") == 0) return "font/woff2";
	if (strcmp(dot, ".woff") == 0) return "font/woff";
	if (strcmp(dot, ".txt") == 0) return "text/plain; charset=utf-8";
	return "application/octet-stream";
}

static int send_http_file(int fd, const char *filepath) {
	struct stat st;
	if (stat(filepath, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > 16 * 1024 * 1024) return 0;
	FILE *f = fopen(filepath, "rb");
	if (!f) return 0;
	size_t sz = (size_t)st.st_size;
	char *buf = malloc(sz ? sz : 1);
	if (!buf) {
		fclose(f);
		return 0;
	}
	size_t rn = sz ? fread(buf, 1, sz, f) : 0;
	fclose(f);
	const char *cc = (strstr(filepath, "/_astro/") != NULL || strstr(filepath, "/github-css/") != NULL)
	                     ? "public, max-age=31536000, immutable"
	                     : "no-cache";
	send_http_typed_cc(fd, 200, "OK", mime_type_for_path(filepath), cc, buf, rn);
	free(buf);
	return 1;
}

typedef struct {
	char path[512];
	time_t mtime;
} run_file_entry;

static int cmp_run_file_desc(const void *a, const void *b) {
	const run_file_entry *ra = (const run_file_entry *)a;
	const run_file_entry *rb = (const run_file_entry *)b;
	if (rb->mtime > ra->mtime) return 1;
	if (rb->mtime < ra->mtime) return -1;
	return strcmp(rb->path, ra->path);
}

static int get_query_param(const char *qs, const char *key, char *out, size_t cap) {
	if (!qs || !qs[0] || !key || !out || cap == 0) return 0;
	size_t klen = strlen(key);
	const char *p = qs;
	while (*p) {
		const char *amp = strchr(p, '&');
		size_t plen = amp ? (size_t)(amp - p) : strlen(p);
		if (plen > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
			size_t vlen = plen - klen - 1;
			if (vlen >= cap) vlen = cap - 1;
			memcpy(out, p + klen + 1, vlen);
			out[vlen] = '\0';
			return 1;
		}
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static size_t collect_sorted_run_files(run_file_entry *entries, size_t max_entries) {
	const char *rdir = ci_runs_dir();
	DIR *d = opendir(rdir);
	if (!d) return 0;
	size_t nent = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL && nent < max_entries) {
		size_t len = strlen(de->d_name);
		if (len <= 5 || strcmp(de->d_name + len - 5, ".json") != 0) continue;
		char fp[1024];
		snprintf(fp, sizeof(fp), "%s/%s", rdir, de->d_name);
		struct stat st;
		if (stat(fp, &st) != 0 || !S_ISREG(st.st_mode)) continue;
		snprintf(entries[nent].path, sizeof(entries[nent].path), "%.*s", (int)(sizeof(entries[nent].path) - 1), fp);
		entries[nent].mtime = st.st_mtime;
		nent++;
	}
	closedir(d);
	if (nent > 1) qsort(entries, nent, sizeof(entries[0]), cmp_run_file_desc);
	return nent;
}

static int build_runs_list_json(const char *qs, char **out_buf, size_t *out_len) {
	char f_repo[128] = "", f_target[64] = "", f_status[32] = "", f_limit[16] = "";
	(void)get_query_param(qs, "repo", f_repo, sizeof(f_repo));
	(void)get_query_param(qs, "target", f_target, sizeof(f_target));
	(void)get_query_param(qs, "status", f_status, sizeof(f_status));
	int limit = 60;
	if (get_query_param(qs, "limit", f_limit, sizeof(f_limit))) {
		int lv = atoi(f_limit);
		if (lv > 0 && lv <= 200) limit = lv;
	}

	run_file_entry entries[256];
	size_t nent = collect_sorted_run_files(entries, 256);
	size_t cap = 524288;
	char *out = malloc(cap);
	if (!out) return -1;
	size_t o = (size_t)snprintf(out, cap, "{\"ok\":true,\"runs\":[");
	int emitted = 0;
	for (size_t i = 0; i < nent && emitted < limit; i++) {
		size_t rn = 0;
		char *tmp = read_file_alloc(entries[i].path, 2u * 1024u * 1024u, &rn);
		if (!tmp) continue;
		while (rn > 0 && (tmp[rn - 1] == '\n' || tmp[rn - 1] == '\r' || tmp[rn - 1] == ' ')) rn--;
		tmp[rn] = '\0';
		if (rn < 2 || tmp[0] != '{') {
			free(tmp);
			continue;
		}
		if (f_repo[0]) {
			char rslug[64] = "", rrepo[128] = "";
			(void)json_get_str_in(tmp, "slug", rslug, sizeof(rslug));
			(void)json_get_str_in(tmp, "repo", rrepo, sizeof(rrepo));
			if (strcasecmp(rslug, f_repo) != 0 && strcasecmp(rrepo, f_repo) != 0) {
				free(tmp);
				continue;
			}
		}
		if (f_status[0]) {
			char rstate[32] = "", rstatus[32] = "", rconcl[32] = "";
			(void)json_get_str_in(tmp, "state", rstate, sizeof(rstate));
			(void)json_get_str_in(tmp, "status", rstatus, sizeof(rstatus));
			(void)json_get_str_in(tmp, "conclusion", rconcl, sizeof(rconcl));
			if (strcasecmp(rstate, f_status) != 0 && strcasecmp(rstatus, f_status) != 0 &&
			    strcasecmp(rconcl, f_status) != 0) {
				free(tmp);
				continue;
			}
		}
		if (f_target[0]) {
			char needle[96];
			size_t ftl = strlen(f_target);
			if (ftl + 10u > sizeof(needle)) {
				free(tmp);
				continue;
			}
			memcpy(needle, "\"name\":\"", 8);
			memcpy(needle + 8, f_target, ftl);
			needle[8 + ftl] = '"';
			needle[9 + ftl] = '\0';
			const char *tsec = strstr(tmp, "\"targets\"");
			if (!tsec || !strstr(tsec, needle)) {
				free(tmp);
				continue;
			}
		}
		if (grow_buf_for(&out, &cap, o, rn + 64) != 0) {
			free(tmp);
			break;
		}
		if (emitted) out[o++] = ',';
		memcpy(out + o, tmp, rn);
		o += rn;
		out[o] = '\0';
		free(tmp);
		emitted++;
	}
	if (grow_buf_for(&out, &cap, o, 16) == 0) {
		o += (size_t)snprintf(out + o, cap - o, "]}\n");
	}
	*out_buf = out;
	*out_len = o;
	return 0;
}

static int cmp_long_asc(const void *a, const void *b) {
	long la = *(const long *)a;
	long lb = *(const long *)b;
	return (la > lb) - (la < lb);
}

static long json_get_long_in(const char *json, const char *key) {
	char pat[128];
	size_t klen = strlen(key);
	if (klen + 4 > sizeof(pat)) return 0;
	pat[0] = '"';
	memcpy(pat + 1, key, klen);
	memcpy(pat + 1 + klen, "\":", 3);
	const char *p = strstr(json, pat);
	if (!p) return 0;
	p += klen + 3;
	while (*p == ' ' || *p == '\t') p++;
	return strtol(p, NULL, 10);
}

static int build_repos_enriched_json(char **out_buf, size_t *out_len) {
	run_file_entry entries[256];
	size_t nent = collect_sorted_run_files(entries, 256);
	int counts[32] = {0};
	char latest_id[32][64];
	char latest_state[32][32];
	memset(latest_id, 0, sizeof(latest_id));
	memset(latest_state, 0, sizeof(latest_state));
	for (size_t i = 0; i < nent; i++) {
		FILE *f = fopen(entries[i].path, "r");
		if (!f) continue;
		char tmp[2048];
		size_t rn = fread(tmp, 1, sizeof(tmp) - 1, f);
		fclose(f);
		tmp[rn] = '\0';
		char rslug[64] = "", rid[64] = "", rstate[32] = "";
		(void)json_get_str_in(tmp, "slug", rslug, sizeof(rslug));
		(void)json_get_str_in(tmp, "id", rid, sizeof(rid));
		(void)json_get_str_in(tmp, "state", rstate, sizeof(rstate));
		for (size_t k = 0; k < g_pinned_repo_count && k < 32; k++) {
			if (strcasecmp(g_pinned_repos[k].slug, rslug) == 0) {
				if (counts[k] == 0) {
					snprintf(latest_id[k], sizeof(latest_id[k]), "%s", rid);
					snprintf(latest_state[k], sizeof(latest_state[k]), "%s", rstate);
				}
				counts[k]++;
				break;
			}
		}
	}
	size_t cap = 32768;
	char *out = malloc(cap);
	if (!out) return -1;
	size_t o = (size_t)snprintf(out, cap, "{\"ok\":true,\"repos\":[");
	for (size_t i = 0; i < g_pinned_repo_count && i < 32 && o + 512 < cap; i++) {
		const hw_ci_repo *r = &g_pinned_repos[i];
		char rpath[4096];
		hw_ci_resolve_repo_path(r, rpath, sizeof(rpath));
		o += (size_t)snprintf(out + o, cap - o,
		                      "%s{\"fullName\":\"%s\",\"slug\":\"%s\",\"repoPath\":\"%s\",\"exists\":%s,"
		                      "\"defaultBranch\":\"%s\",\"steps\":\"%s\",\"autoShip\":%s,"
		                      "\"runCount\":%d,\"latestRunId\":\"%s\",\"latestConclusion\":\"%s\"}",
		                      i ? "," : "", r->full_name, r->slug, rpath, ci_is_dir(rpath) ? "true" : "false",
		                      r->default_branch, r->default_steps, r->auto_ship ? "true" : "false", counts[i],
		                      latest_id[i], latest_state[i]);
	}
	o += (size_t)snprintf(out + o, cap - o, "]}\n");
	*out_buf = out;
	*out_len = o;
	return 0;
}

static int build_targets_enriched_json(char **out_buf, size_t *out_len) {
	int tcounts[10] = {0};
	run_file_entry entries[256];
	size_t nent = collect_sorted_run_files(entries, 256);
	for (size_t i = 0; i < nent; i++) {
		size_t rn = 0;
		char *tmp = read_file_alloc(entries[i].path, 2u * 1024u * 1024u, &rn);
		if (!tmp) continue;
		const char *tsec = strstr(tmp, "\"targets\"");
		if (tsec) {
			static const char *const tneedles[10] = {
			    "\"name\":\"linux-x64\"",   "\"name\":\"linux-arm64\"",  "\"name\":\"windows-x64\"",
			    "\"name\":\"windows-arm64\"", "\"name\":\"macos-x64\"", "\"name\":\"macos-arm64\"",
			    "\"name\":\"ios-arm64\"",   "\"name\":\"android-arm64\"", "\"name\":\"android-x64\"",
			    "\"name\":\"arm64-s22\""};
			for (size_t k = 0; k < 10; k++) {
				if (strstr(tsec, tneedles[k])) tcounts[k]++;
			}
		}
		free(tmp);
	}
	char base[8192];
	hw_ci_targets_json(base, sizeof(base));
	// Inject counts object before the single closing "}\n".
	size_t bl = strlen(base);
	while (bl > 0 && (base[bl - 1] == '\n' || base[bl - 1] == '\r')) bl--;
	if (bl > 0 && base[bl - 1] == '}') bl--;
	base[bl] = '\0';
	size_t cap = 12288;
	char *out = malloc(cap);
	if (!out) return -1;
	int len = snprintf(out, cap,
	                   "%s,\"counts\":{\"linux-x64\":%d,\"linux-arm64\":%d,\"windows-x64\":%d,\"windows-arm64\":%d,"
	                   "\"macos-x64\":%d,\"macos-arm64\":%d,\"ios-arm64\":%d,\"android-arm64\":%d,"
	                   "\"android-x64\":%d,\"arm64-s22\":%d}}\n",
	                   base, tcounts[0], tcounts[1], tcounts[2], tcounts[3], tcounts[4], tcounts[5], tcounts[6],
	                   tcounts[7], tcounts[8], tcounts[9]);
	*out_buf = out;
	*out_len = len > 0 ? (size_t)len : 0;
	return 0;
}

static size_t format_stats_json(char *out, size_t cap) {
	int tcounts[10] = {0};
	int rcounts[32] = {0};
	long durs[256];
	size_t ndurs = 0;
	int total = 0, passed = 0, failed = 0;
	run_file_entry entries[256];
	size_t nent = collect_sorted_run_files(entries, 256);
	for (size_t i = 0; i < nent; i++) {
		size_t rn = 0;
		char *tmp = read_file_alloc(entries[i].path, 2u * 1024u * 1024u, &rn);
		if (!tmp) continue;
		total++;
		char rstate[32] = "", rslug[64] = "";
		(void)json_get_str_in(tmp, "state", rstate, sizeof(rstate));
		(void)json_get_str_in(tmp, "slug", rslug, sizeof(rslug));
		if (strcmp(rstate, "success") == 0)
			passed++;
		else if (strcmp(rstate, "failure") == 0)
			failed++;
		long dms = json_get_long_in(tmp, "durationMs");
		if (dms > 0 && ndurs < 256) durs[ndurs++] = dms;
		for (size_t k = 0; k < g_pinned_repo_count && k < 32; k++) {
			if (strcasecmp(g_pinned_repos[k].slug, rslug) == 0) {
				rcounts[k]++;
				break;
			}
		}
		const char *tsec = strstr(tmp, "\"targets\"");
		if (tsec) {
			static const char *const tneedles[10] = {
			    "\"name\":\"linux-x64\"",   "\"name\":\"linux-arm64\"",  "\"name\":\"windows-x64\"",
			    "\"name\":\"windows-arm64\"", "\"name\":\"macos-x64\"", "\"name\":\"macos-arm64\"",
			    "\"name\":\"ios-arm64\"",   "\"name\":\"android-arm64\"", "\"name\":\"android-x64\"",
			    "\"name\":\"arm64-s22\""};
			for (size_t k = 0; k < 10; k++) {
				if (strstr(tsec, tneedles[k])) tcounts[k]++;
			}
		}
		free(tmp);
	}
	long median_ms = 0;
	if (ndurs > 0) {
		qsort(durs, ndurs, sizeof(durs[0]), cmp_long_asc);
		median_ms = durs[ndurs / 2];
	}
	pthread_mutex_lock(&g_ci.mu);
	int active = g_ci.active, queued = g_ci.queued;
	pthread_mutex_unlock(&g_ci.mu);

	size_t o = (size_t)snprintf(out, cap,
	                            "{\"ok\":true,\"totalRuns\":%d,\"passed\":%d,\"failed\":%d,\"active\":%d,\"queued\":%d,"
	                            "\"medianDurationMs\":%ld,\"byRepo\":{",
	                            total, passed, failed, active, queued, median_ms);
	for (size_t k = 0; k < g_pinned_repo_count && k < 32; k++) {
		o += (size_t)snprintf(out + o, cap - o, "%s\"%s\":%d", k ? "," : "", g_pinned_repos[k].slug, rcounts[k]);
	}
	o += (size_t)snprintf(out + o, cap - o,
	                      "},\"byTarget\":{\"linux-x64\":%d,\"linux-arm64\":%d,\"windows-x64\":%d,"
	                      "\"windows-arm64\":%d,\"macos-x64\":%d,\"macos-arm64\":%d,"
	                      "\"ios-arm64\":%d,\"android-arm64\":%d,\"android-x64\":%d,\"arm64-s22\":%d}}",
	                      tcounts[0], tcounts[1], tcounts[2], tcounts[3], tcounts[4], tcounts[5], tcounts[6],
	                      tcounts[7], tcounts[8], tcounts[9]);
	return o;
}

static int set_heap_resp(int status, const char *ct, const char *data, size_t len, int *out_status, char *out_ct,
                         size_t ct_cap, char **out_body, size_t *out_body_len) {
	char *dup = malloc(len + 1);
	if (!dup) return -1;
	if (len > 0 && data) memcpy(dup, data, len);
	dup[len] = '\0';
	*out_status = status;
	if (out_ct && ct_cap) snprintf(out_ct, ct_cap, "%s", ct);
	*out_body = dup;
	*out_body_len = len;
	return 1;
}

static int set_json_resp(int status, const char *json, int *out_status, char *out_ct, size_t ct_cap, char **out_body,
                         size_t *out_body_len) {
	return set_heap_resp(status, "application/json; charset=utf-8", json, strlen(json), out_status, out_ct, ct_cap,
	                     out_body, out_body_len);
}

int hw_ci_engine_snapshot_json(char **out_json, size_t *out_len) {
	if (!out_json || !out_len) return -1;
	*out_json = NULL;
	*out_len = 0;
	run_file_entry entries[256];
	size_t nent = collect_sorted_run_files(entries, 256);
	size_t scap = 524288;
	char *sbuf = malloc(scap);
	if (!sbuf) return -1;
	char stats_json[16384];
	(void)format_stats_json(stats_json, sizeof(stats_json));
	pthread_mutex_lock(&g_ci.mu);
	int act = g_ci.active, qd = g_ci.queued;
	pthread_mutex_unlock(&g_ci.mu);
	int emitted = 0;
	size_t rcap = 524288;
	char *rbuf = malloc(rcap);
	size_t ro = 0;
	if (rbuf) {
		rbuf[0] = '\0';
		for (size_t i = 0; i < nent && emitted < 60; i++) {
			size_t rn = 0;
			char *tmp = read_file_alloc(entries[i].path, 2u * 1024u * 1024u, &rn);
			if (!tmp) continue;
			while (rn > 0 && (tmp[rn - 1] == '\n' || tmp[rn - 1] == '\r' || tmp[rn - 1] == ' ')) rn--;
			tmp[rn] = '\0';
			if (rn < 2 || tmp[0] != '{') {
				free(tmp);
				continue;
			}
			if (grow_buf_for(&rbuf, &rcap, ro, rn + 16) != 0) {
				free(tmp);
				break;
			}
			if (emitted) rbuf[ro++] = ',';
			memcpy(rbuf + ro, tmp, rn);
			ro += rn;
			rbuf[ro] = '\0';
			free(tmp);
			emitted++;
		}
	}
	size_t need_s = strlen(stats_json) + ro + 256;
	if (need_s > scap) {
		char *ns = realloc(sbuf, need_s);
		if (ns) {
			sbuf = ns;
			scap = need_s;
		}
	}
	int so = snprintf(sbuf, scap,
	                  "{\"complete\":%s,\"count\":%d,\"total\":%zu,\"active\":%d,\"queued\":%d,"
	                  "\"stats\":%s,\"runs\":[%s]}",
	                  (size_t)emitted == nent ? "true" : "false", emitted, nent, act, qd, stats_json, rbuf ? rbuf : "");
	free(rbuf);
	if (so < 0) {
		free(sbuf);
		return -1;
	}
	*out_json = sbuf;
	*out_len = (size_t)so < scap ? (size_t)so : scap - 1;
	return 0;
}

static int reconcile_orphaned_runs(int force_legacy);

static void maybe_reconcile_stale_runs(void) {
	time_t now = time(NULL);
	pthread_mutex_lock(&g_ci.bg_mu);
	if (now - g_ci.last_reconcile >= 10 && !g_ci.reconcile_pending) {
		g_ci.last_reconcile = now;
		g_ci.reconcile_pending = 1;
		pthread_cond_signal(&g_ci.bg_cv);
	}
	pthread_mutex_unlock(&g_ci.bg_mu);
}

int hw_ci_engine_handle_http(const char *method, const char *path, const char *query, const char *auth_hdr,
                             const char *gh_sig_hdr, const char *gh_event_hdr, const uint8_t *body, size_t body_len,
                             int *out_status, char *out_ct, size_t ct_cap, char *out_location, size_t loc_cap,
                             char **out_body, size_t *out_body_len) {
	return hw_ci_engine_handle_http_ex(method, path, query, auth_hdr, NULL, gh_sig_hdr, gh_event_hdr, body, body_len,
	                                   out_status, out_ct, ct_cap, out_location, loc_cap, out_body, out_body_len);
}

int hw_ci_engine_handle_http_ex(const char *method, const char *path, const char *query, const char *auth_hdr,
                                const char *cookie_hdr, const char *gh_sig_hdr, const char *gh_event_hdr,
                                const uint8_t *body, size_t body_len, int *out_status, char *out_ct, size_t ct_cap,
                                char *out_location, size_t loc_cap, char **out_body, size_t *out_body_len) {
	if (!method || !path || !out_status || !out_body || !out_body_len) return -1;
	*out_body = NULL;
	*out_body_len = 0;
	if (out_ct && ct_cap) out_ct[0] = '\0';
	if (out_location && loc_cap) out_location[0] = '\0';
	const char *qs = query ? query : "";
	const char *body_str = body ? (const char *)body : "";
	char resp[65536];

	if (strcmp(method, "GET") == 0 &&
	    (strcmp(path, "/health") == 0 || strcmp(path, "/api/health") == 0 || strcmp(path, "/api/status") == 0)) {
		char pub_url[512];
		pthread_mutex_lock(&g_ci.mu);
		int active = g_ci.active, queued = g_ci.queued, bwrap = g_ci.bwrap_ok, b_act = g_ci.bench_active;
		int draining = g_ci.draining || g_ci.stop;
		int wh_ok = strlen(g_ci.secrets.webhook_secret) >= 16;
		int api_ok = strlen(g_ci.secrets.api_token) >= 16;
		snprintf(pub_url, sizeof(pub_url), "%s", g_ci.secrets.public_url);
		hw_ci_bench_probe_result bi = g_ci.bench_cache;
		int b_cached = g_ci.bench_cache_valid;
		pthread_mutex_unlock(&g_ci.mu);
		if (hw_ci_engine_check_auth(auth_hdr, cookie_hdr)) {
			char r_esc[256];
			json_escape(bi.reason, r_esc, sizeof(r_esc));
			long long age_s = (b_cached && bi.checked_at > 0) ? ((long long)time(NULL) - (long long)bi.checked_at) : -1;
			snprintf(resp, sizeof(resp),
			         "{\"ok\":true,\"service\":\"holywisp-ci\",\"engine\":\"c11\",\"draining\":%s,\"publicUrl\":\"%s\","
			         "\"sandbox\":{\"bwrapAvailable\":%s},"
			         "\"concurrency\":{\"active\":%d,\"queued\":%d},"
			         "\"bench\":{\"available\":%s,\"state\":\"%s\",\"active\":%d,\"max\":%d,"
			         "\"cached\":true,\"cacheAgeSec\":%lld,"
			         "\"load1\":%.2f,\"memAvailGiB\":%.2f,\"diskFreeGiB\":%.0f,\"checkedAt\":%lld,\"reason\":\"%s\"},"
			         "\"repos\":%zu,\"webhookConfigured\":%s,\"apiAuthConfigured\":%s}\n",
			         draining ? "true" : "false", pub_url, bwrap ? "true" : "false", active, queued,
			         (b_cached && bi.state == HW_BENCH_OK) ? "true" : "false",
			         b_cached ? hw_ci_bench_state_name(bi.state) : "unknown", b_act, HW_CI_BENCH_MAX_CONCURRENT, age_s,
			         bi.load1, bi.mem_available_gib, bi.disk_free_gib, (long long)bi.checked_at, r_esc,
			         g_pinned_repo_count, wh_ok ? "true" : "false", api_ok ? "true" : "false");
		} else {
			// Trim host telemetry (load1, memAvailGiB, diskFreeGiB, bench.reason) for unauthenticated callers.
			snprintf(resp, sizeof(resp),
			         "{\"ok\":true,\"service\":\"holywisp-ci\",\"engine\":\"c11\",\"draining\":%s,\"publicUrl\":\"%s\","
			         "\"sandbox\":{\"bwrapAvailable\":%s},"
			         "\"concurrency\":{\"active\":%d,\"queued\":%d},"
			         "\"bench\":{\"available\":%s,\"state\":\"%s\",\"active\":%d,\"max\":%d,\"cached\":true},"
			         "\"repos\":%zu,\"webhookConfigured\":%s,\"apiAuthConfigured\":%s}\n",
			         draining ? "true" : "false", pub_url, bwrap ? "true" : "false", active, queued,
			         (b_cached && bi.state == HW_BENCH_OK) ? "true" : "false",
			         b_cached ? hw_ci_bench_state_name(bi.state) : "unknown", b_act, HW_CI_BENCH_MAX_CONCURRENT,
			         g_pinned_repo_count, wh_ok ? "true" : "false", api_ok ? "true" : "false");
		}
		return set_json_resp(200, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
	}
	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/repos") == 0) {
		if (build_repos_enriched_json(out_body, out_body_len) != 0) return -1;
		*out_status = 200;
		if (out_ct && ct_cap) snprintf(out_ct, ct_cap, "application/json; charset=utf-8");
		return 1;
	}
	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/targets") == 0) {
		if (build_targets_enriched_json(out_body, out_body_len) != 0) return -1;
		*out_status = 200;
		if (out_ct && ct_cap) snprintf(out_ct, ct_cap, "application/json; charset=utf-8");
		return 1;
	}
	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/stats") == 0) {
		char out[16384];
		size_t o = format_stats_json(out, sizeof(out) - 2);
		out[o++] = '\n';
		out[o] = '\0';
		return set_heap_resp(200, "application/json; charset=utf-8", out, o, out_status, out_ct, ct_cap, out_body,
		                     out_body_len);
	}
	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/runs") == 0) {
		maybe_reconcile_stale_runs();
		if (build_runs_list_json(qs, out_body, out_body_len) != 0) return -1;
		*out_status = 200;
		if (out_ct && ct_cap) snprintf(out_ct, ct_cap, "application/json; charset=utf-8");
		return 1;
	}
	if (strcmp(method, "GET") == 0 && strncmp(path, "/api/runs/", 10) == 0) {
		// Watchers poll a single run, not the list, so the orphan reconciliation has to be armed
		// here too. Without it a run orphaned by an engine restart stays "queued" for every
		// client that only ever asks for that one run, and the queue counter reads 0.
		maybe_reconcile_stale_runs();
		char id[256] = "";
		snprintf(id, sizeof(id), "%s", path + 10);
		int want_logs = 0;
		char *sl = strstr(id, "/logs");
		if (sl) {
			if (strcmp(sl, "/logs") != 0 && strcmp(sl, "/logs/raw") != 0) {
				return set_json_resp(404, "{\"ok\":false,\"error\":\"not found\"}\n", out_status, out_ct, ct_cap,
				                     out_body, out_body_len);
			}
			*sl = '\0';
			want_logs = 1;
		}
		if (!id[0] || strstr(id, "..") != NULL || strchr(id, '/') != NULL) {
			return set_json_resp(400, "{\"ok\":false,\"error\":\"invalid run id\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		char fp[1024];
		snprintf(fp, sizeof(fp), "%s/%s.%s", ci_runs_dir(), id, want_logs ? "log" : "json");
		FILE *f = fopen(fp, "r");
		if (!f) {
			return set_json_resp(404, "{\"ok\":false,\"error\":\"run not found\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		if (!want_logs) {
			size_t rn = 0;
			char *raw_json = read_file_alloc(fp, 2u * 1024u * 1024u, &rn);
			fclose(f);
			if (!raw_json) {
				return set_json_resp(500, "{\"ok\":false,\"error\":\"oom\"}\n", out_status, out_ct, ct_cap, out_body,
				                     out_body_len);
			}
			*out_status = 200;
			if (out_ct && ct_cap) snprintf(out_ct, ct_cap, "application/json; charset=utf-8");
			*out_body = raw_json;
			*out_body_len = rn;
			return 1;
		}
		fseek(f, 0, SEEK_END);
		long fsz = ftell(f);
		if (fsz < 0) fsz = 0;
		size_t max_raw = 1048576;
		size_t to_read = (size_t)fsz > max_raw ? max_raw : (size_t)fsz;
		fseek(f, (size_t)fsz > max_raw ? (long)((size_t)fsz - max_raw) : 0, SEEK_SET);
		char *raw = malloc(to_read + 1);
		if (!raw) {
			fclose(f);
			return set_json_resp(500, "{\"ok\":false,\"error\":\"oom\"}\n", out_status, out_ct, ct_cap, out_body,
			                     out_body_len);
		}
		size_t rn = to_read ? fread(raw, 1, to_read, f) : 0;
		raw[rn] = '\0';
		fclose(f);
		*out_status = 200;
		if (out_ct && ct_cap) snprintf(out_ct, ct_cap, "text/plain; charset=utf-8");
		*out_body = raw;
		*out_body_len = rn;
		return 1;
	}
	if (strcmp(method, "GET") == 0 && (strcmp(path, "/runs") == 0 || strcmp(path, "/runs/") == 0)) {
		*out_status = 302;
		if (out_ct && ct_cap) snprintf(out_ct, ct_cap, "text/plain; charset=utf-8");
		if (out_location && loc_cap) snprintf(out_location, loc_cap, "/");
		return 1;
	}
	if (strcmp(method, "GET") == 0 && strncmp(path, "/runs/", 6) == 0) {
		if (path[6] != '\0') {
			char rid[256] = "";
			snprintf(rid, sizeof(rid), "%s", path + 6);
			char *sl = strchr(rid, '/');
			if (sl) *sl = '\0';
			char rjp[1024];
			snprintf(rjp, sizeof(rjp), "%s/%s.json", ci_runs_dir(), rid);
			if (strstr(rid, "..") != NULL || !file_exists(rjp)) {
				char esc_rid[512];
				size_t ei = 0;
				for (const char *p = rid; *p && ei + 6 < sizeof(esc_rid); p++) {
					if (*p == '<') {
						memcpy(esc_rid + ei, "&lt;", 4);
						ei += 4;
					} else if (*p == '>') {
						memcpy(esc_rid + ei, "&gt;", 4);
						ei += 4;
					} else if (*p == '&') {
						memcpy(esc_rid + ei, "&amp;", 5);
						ei += 5;
					} else if (*p == '"') {
						memcpy(esc_rid + ei, "&quot;", 6);
						ei += 6;
					} else {
						esc_rid[ei++] = *p;
					}
				}
				esc_rid[ei] = '\0';
				char not_found_html[1280];
				int nflen = snprintf(
				    not_found_html, sizeof(not_found_html),
				    "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
				    "<title>404 Run Not Found - holywisp-ci</title></head>"
				    "<body style=\"font-family:system-ui,sans-serif;background:#0d1117;color:#e6edf3;padding:48px\">"
				    "<h1>404 - Run not found</h1><p>No CI run exists with ID <code>%s</code>.</p>"
				    "<p><a href=\"/\" style=\"color:#58a6ff\">Back to all runs</a></p></body></html>\n",
				    esc_rid);
				return set_heap_resp(404, "text/html; charset=utf-8", not_found_html, nflen > 0 ? (size_t)nflen : 0,
				                     out_status, out_ct, ct_cap, out_body, out_body_len);
			}
		}
		return 2;
	}
	if (strcmp(method, "GET") == 0 && strcmp(path, "/github/app/setup") == 0) {
		char org[128] = "Fracital";
		const char *op = strstr(qs, "org=");
		if (op) {
			op += 4;
			size_t oi = 0;
			while (op[oi] && op[oi] != '&' && oi + 1 < sizeof(org)) {
				char ch = op[oi];
				if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' ||
				    ch == '_') {
					org[oi] = ch;
					oi++;
				} else {
					break;
				}
			}
			org[oi] = '\0';
		}
		char html[8192];
		int hlen = hw_ci_ghapp_setup_html_org(HW_CI_GHAPP_DEFAULT_NAME, g_ci.secrets.public_url, org, html,
		                                      sizeof(html));
		if (hlen > 0) {
			return set_heap_resp(200, "text/html; charset=utf-8", html, (size_t)hlen, out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		return set_json_resp(500, "{\"ok\":false,\"error\":\"setup render failed\"}\n", out_status, out_ct, ct_cap,
		                     out_body, out_body_len);
	}
	if (strcmp(method, "GET") == 0 && strcmp(path, "/github/app/callback") == 0) {
		char code[256] = "";
		const char *cp = strstr(qs, "code=");
		if (cp) {
			cp += 5;
			size_t ci = 0;
			while (cp[ci] && cp[ci] != '&' && ci + 1 < sizeof(code)) {
				code[ci] = cp[ci];
				ci++;
			}
			code[ci] = '\0';
		}
		if (!code[0]) {
			return set_json_resp(400, "{\"ok\":false,\"error\":\"missing manifest code\"}\n", out_status, out_ct,
			                     ct_cap, out_body, out_body_len);
		}
		char err_buf[256] = "";
		hw_ci_ghapp_cfg new_cfg;
		if (hw_ci_ghapp_exchange_manifest(code, NULL, g_ci.secrets.public_url, &new_cfg, err_buf, sizeof(err_buf)) ==
		    0) {
			pthread_mutex_lock(&g_ci.mu);
			g_ci.ghapp = new_cfg;
			pthread_mutex_unlock(&g_ci.mu);
			char html[4096];
			int hlen = snprintf(
			    html, sizeof(html),
			    "<!doctype html><html><head><meta charset=\"utf-8\">"
			    "<title>holywisp-ci GitHub App Ready</title></head>"
			    "<body style=\"font-family:system-ui,sans-serif;background:#0d1117;color:#e6edf3;padding:48px;max-width:680px\">"
			    "<h1>holywisp-ci GitHub App created</h1>"
			    "<p>App ID: <code>%llu</code> &middot; Slug: <code>%s</code></p>"
			    "<p>Credentials saved to <code>~/.config/holywisp-ci/ghapp.env</code> and <code>ghapp.pem</code> (mode 0600).</p>"
			    "<ol style=\"line-height:1.8\">"
			    "<li><a style=\"color:#58a6ff\" href=\"https://github.com/apps/%s/installations/new\">Install %s on Fracital</a></li>"
			    "<li><a style=\"color:#58a6ff\" href=\"https://github.com/organizations/Fracital/settings/apps/%s\">Upload the holyWisp logo</a></li>"
			    "</ol>"
			    "<p><a style=\"color:#58a6ff\" href=\"/\">Back to holywisp-ci</a></p>"
			    "</body></html>\n",
			    (unsigned long long)new_cfg.app_id, new_cfg.app_slug, new_cfg.app_slug, new_cfg.app_slug,
			    new_cfg.app_slug);
			if (hlen > 0 && (size_t)hlen < sizeof(html)) {
				return set_heap_resp(200, "text/html; charset=utf-8", html, (size_t)hlen, out_status, out_ct, ct_cap,
				                     out_body, out_body_len);
			}
			snprintf(resp, sizeof(resp), "{\"ok\":true,\"appId\":%llu,\"slug\":\"%s\"}\n",
			         (unsigned long long)new_cfg.app_id, new_cfg.app_slug);
			return set_json_resp(200, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
		}
		snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}\n",
		         err_buf[0] ? err_buf : "manifest exchange failed");
		return set_json_resp(502, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
	}
	if (strcmp(method, "POST") == 0 && strcmp(path, "/webhook/github") == 0) {
		const char *sig = gh_sig_hdr ? gh_sig_hdr : "";
		const char *evt = gh_event_hdr ? gh_event_hdr : "";
		char *wh_buf = malloc(body_len + 1);
		if (!wh_buf) {
			return set_json_resp(500, "{\"ok\":false,\"error\":\"oom\"}\n", out_status, out_ct, ct_cap, out_body,
			                     out_body_len);
		}
		if (body && body_len > 0) memcpy(wh_buf, body, body_len);
		wh_buf[body_len] = '\0';
		body_str = wh_buf;
		if (g_ci.ghapp.configured &&
		    hw_ci_ghapp_verify_webhook(&g_ci.ghapp, sig, body_str, body_len, (long long)time(NULL), 0,
		                               HW_CI_GHAPP_DEFAULT_MAX_AGE)) {
			hw_ci_ghapp_event gev;
			int gk = hw_ci_ghapp_parse_webhook(evt, body_str, &gev);
			free(wh_buf);
			if (gk == HW_GHAPP_EVT_PING) {
				return set_json_resp(200, "{\"ok\":true,\"pong\":true,\"app\":true}\n", out_status, out_ct, ct_cap,
				                     out_body, out_body_len);
			}
			if (gk == HW_GHAPP_EVT_PUSH || gk == HW_GHAPP_EVT_PR || gk == HW_GHAPP_EVT_CHECK_RERUN) {
				if (gk == HW_GHAPP_EVT_PR && gev.is_fork) {
					return set_json_resp(403, "{\"ok\":false,\"error\":\"untrusted fork pull_request rejected\"}\n",
					                     out_status, out_ct, ct_cap, out_body, out_body_len);
				}
				if (!hw_ci_find_repo(gev.repo)) {
					return set_json_resp(403, "{\"ok\":false,\"error\":\"repo not pinned\"}\n", out_status, out_ct,
					                     ct_cap, out_body, out_body_len);
				}
				ci_run r;
				int eq_rc = enqueue_ci_run(gev.repo, gev.branch, gev.sha, evt, NULL, &r);
				if (eq_rc == 0) {
					pthread_mutex_lock(&g_ci.mu);
					for (int i = g_ci.count - 1; i >= 0; i--) {
						if (strcmp(g_ci.runs[i].id, r.id) == 0) {
							g_ci.runs[i].gh_installation_id = gev.installation_id;
							break;
						}
					}
					pthread_mutex_unlock(&g_ci.mu);
					snprintf(resp, sizeof(resp),
					         "{\"ok\":true,\"queued\":true,\"runId\":\"%s\",\"targetUrl\":\"%s/runs/%s\"}\n", r.id,
					         g_ci.secrets.public_url, r.id);
					return set_json_resp(202, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
				}
				if (eq_rc == -2) {
					return set_json_resp(503, "{\"ok\":false,\"error\":\"ci engine draining\"}\n", out_status, out_ct,
					                     ct_cap, out_body, out_body_len);
				}
				return set_json_resp(400, "{\"ok\":false,\"error\":\"enqueue failed\"}\n", out_status, out_ct, ct_cap,
				                     out_body, out_body_len);
			}
			if (gk < 0) {
				return set_json_resp(400, "{\"ok\":false,\"error\":\"malformed webhook\"}\n", out_status, out_ct,
				                     ct_cap, out_body, out_body_len);
			}
			snprintf(resp, sizeof(resp), "{\"ok\":true,\"ignored\":true,\"reason\":\"%s\"}\n", gev.reason);
			return set_json_resp(200, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
		}
		if (!hw_ci_verify_signature(g_ci.secrets.webhook_secret, body_str, body_len, sig)) {
			free(wh_buf);
			return set_json_resp(401, "{\"ok\":false,\"error\":\"invalid or missing webhook signature\"}\n", out_status,
			                     out_ct, ct_cap, out_body, out_body_len);
		}
		char repo[128] = "", branch[128] = "", sha[64] = "", reason[256] = "";
		int v = hw_ci_evaluate_webhook(evt, body_str, repo, sizeof(repo), branch, sizeof(branch), sha, sizeof(sha),
		                               reason, sizeof(reason));
		free(wh_buf);
		if (v < 0) {
			snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}\n", reason);
			return set_json_resp(-v == 400 ? 400 : 403, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
		}
		if (v == 1) {
			snprintf(resp, sizeof(resp), "{\"ok\":true,\"pong\":true,\"repo\":\"%s\"}\n", repo);
			return set_json_resp(200, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
		}
		if (v == 0) {
			snprintf(resp, sizeof(resp), "{\"ok\":true,\"ignored\":true,\"reason\":\"%s\"}\n", reason);
			return set_json_resp(200, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
		}
		ci_run r;
		int eq_rc = enqueue_ci_run(repo, branch, sha, evt, NULL, &r);
		if (eq_rc == -2) {
			return set_json_resp(503, "{\"ok\":false,\"error\":\"ci engine draining\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		if (eq_rc != 0) {
			return set_json_resp(500, "{\"ok\":false,\"error\":\"enqueue failed\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		snprintf(resp, sizeof(resp), "{\"ok\":true,\"queued\":true,\"runId\":\"%s\",\"targetUrl\":\"%s/runs/%s\"}\n",
		         r.id, g_ci.secrets.public_url, r.id);
		return set_json_resp(202, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
	}
	if (strcmp(method, "POST") == 0 && strcmp(path, "/api/trigger") == 0) {
		if (!hw_ci_engine_check_auth(auth_hdr, cookie_hdr)) {
			return set_json_resp(401, "{\"ok\":false,\"error\":\"unauthorized\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		// Copy body[0..body_len) into a NUL-terminated buffer so json_get_str_in() never reads
		// stale bytes past body_len (e.g. a previous request's "steps" field).
		char *tbuf = malloc(body_len + 1);
		if (!tbuf) {
			return set_json_resp(500, "{\"ok\":false,\"error\":\"oom\"}\n", out_status, out_ct, ct_cap, out_body,
			                     out_body_len);
		}
		if (body && body_len > 0) memcpy(tbuf, body, body_len);
		tbuf[body_len] = '\0';
		char repo[128] = "", branch[128] = "", sha[64] = "", steps[256] = "";
		(void)json_get_str_in(tbuf, "repo", repo, sizeof(repo));
		(void)json_get_str_in(tbuf, "branch", branch, sizeof(branch));
		(void)json_get_str_in(tbuf, "sha", sha, sizeof(sha));
		(void)json_get_str_in(tbuf, "steps", steps, sizeof(steps));
		free(tbuf);
		ci_run r;
		int eq_rc = enqueue_ci_run(repo, branch, sha, "api", steps, &r);
		if (eq_rc == -2) {
			return set_json_resp(503, "{\"ok\":false,\"error\":\"ci engine draining\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		if (eq_rc != 0) {
			return set_json_resp(400, "{\"ok\":false,\"error\":\"unknown repo\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		snprintf(resp, sizeof(resp),
		         "{\"ok\":true,\"runId\":\"%s\",\"state\":\"queued\",\"targetUrl\":\"%s/runs/%s\"}\n", r.id,
		         g_ci.secrets.public_url, r.id);
		return set_json_resp(202, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
	}
	if (strcmp(method, "POST") == 0 && strncmp(path, "/api/cancel/", 12) == 0) {
		if (!hw_ci_engine_check_auth(auth_hdr, cookie_hdr)) {
			return set_json_resp(401, "{\"ok\":false,\"error\":\"unauthorized\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		const char *rid = path + 12;
		int crc = hw_ci_engine_cancel(rid);
		if (crc < 0) {
			return set_json_resp(400, "{\"ok\":false,\"error\":\"invalid run id\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		if (crc == 0) {
			return set_json_resp(404, "{\"ok\":false,\"error\":\"run not found\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		if (crc == 2) {
			return set_json_resp(409, "{\"ok\":false,\"error\":\"run already finished\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		snprintf(resp, sizeof(resp), "{\"ok\":true,\"runId\":\"%s\",\"state\":\"cancelled\"}\n", rid);
		return set_json_resp(200, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
	}
	return 0;
}

static const char *status_reason_text(int code) {
	switch (code) {
	case 200:
		return "OK";
	case 202:
		return "Accepted";
	case 302:
		return "Found";
	case 400:
		return "Bad Request";
	case 401:
		return "Unauthorized";
	case 403:
		return "Forbidden";
	case 404:
		return "Not Found";
	case 409:
		return "Conflict";
	case 408:
		return "Request Timeout";
	case 413:
		return "Payload Too Large";
	case 500:
		return "Internal Server Error";
	case 502:
		return "Bad Gateway";
	case 503:
		return "Service Unavailable";
	default:
		return "OK";
	}
}

static int get_hdr(const char *hdrs, const char *name, char *out, size_t cap) {
	size_t nlen = strlen(name);
	const char *p = hdrs;
	while (*p) {
		const char *eol = strstr(p, "\r\n");
		if (!eol) eol = p + strlen(p);
		if ((size_t)(eol - p) > nlen + 1 && strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
			const char *v = p + nlen + 1;
			while (*v == ' ' || *v == '\t') v++;
			size_t vlen = (size_t)(eol - v);
			if (vlen >= cap) vlen = cap - 1;
			memcpy(out, v, vlen);
			out[vlen] = '\0';
			return 1;
		}
		if (!*eol) break;
		p = eol + 2;
	}
	return 0;
}

static int decode_chunked_body(const char *src, size_t src_len, size_t max_bytes, char **out_buf, size_t *out_len) {
	if (!src || !out_buf || !out_len) return -1;
	size_t cap = src_len + 1;
	if (cap > max_bytes) cap = max_bytes;
	char *dst = malloc(cap);
	if (!dst) return -1;
	size_t pos = 0, used = 0;
	for (;;) {
		if (pos >= src_len) {
			free(dst);
			return 1; // incomplete chunked body
		}
		const char *line_end = NULL;
		for (size_t i = pos; i + 1 < src_len; i++) {
			if (src[i] == '\r' && src[i + 1] == '\n') {
				line_end = src + i;
				break;
			}
		}
		if (!line_end) {
			free(dst);
			return 1;
		}
		char len_tok[32] = "";
		size_t llen = (size_t)(line_end - (src + pos));
		if (llen >= sizeof(len_tok)) llen = sizeof(len_tok) - 1;
		memcpy(len_tok, src + pos, llen);
		len_tok[llen] = '\0';
		char *semi = strchr(len_tok, ';');
		if (semi) *semi = '\0';
		char *endp = NULL;
		unsigned long chunk_sz = strtoul(len_tok, &endp, 16);
		if (endp == len_tok) {
			free(dst);
			return -1;
		}
		pos = (size_t)((line_end + 2) - src);
		if (chunk_sz == 0) {
			if (pos + 2 > src_len) {
				free(dst);
				return 1;
			}
			dst[used] = '\0';
			*out_buf = dst;
			*out_len = used;
			return 0;
		}
		if (used + chunk_sz + 1 > max_bytes) {
			free(dst);
			return -2; // payload too large
		}
		if (pos + chunk_sz + 2 > src_len) {
			free(dst);
			return 1;
		}
		if (used + chunk_sz + 1 > cap) {
			size_t ncap = cap * 2;
			while (ncap < used + chunk_sz + 1) ncap *= 2;
			if (ncap > max_bytes) ncap = max_bytes;
			char *nd = realloc(dst, ncap);
			if (!nd) {
				free(dst);
				return -1;
			}
			dst = nd;
			cap = ncap;
		}
		memcpy(dst + used, src + pos, chunk_sz);
		used += chunk_sz;
		pos += chunk_sz + 2;
	}
}

static void handle_http_conn(int fd) {
	size_t cap = 262144;
	const size_t max_cap = (4u * 1024u * 1024u) + 65536u;
	char *req = calloc(1, cap);
	if (!req) {
		close(fd);
		return;
	}
	size_t total = 0;
	ssize_t n;
	size_t content_len = 0;
	int have_cl = 0;
	int is_chunked = 0;
	int sent_100 = 0;
	int too_large = 0;
	int oom_grow = 0;
	char *hdr_end = NULL;
	long long read_deadline_ms = ci_monotonic_ms() + HW_CI_HTTP_READ_DEADLINE_S * 1000LL;
	while (total + 1 < cap) {
		if (ci_monotonic_ms() >= read_deadline_ms) break;
		n = read(fd, req + total, cap - 1 - total);
		if (n < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (n == 0) break;
		total += (size_t)n;
		req[total] = '\0';
		if (!hdr_end) {
			hdr_end = strstr(req, "\r\n\r\n");
			if (hdr_end) {
				char cl[32] = "";
				if (get_hdr(req, "Content-Length", cl, sizeof(cl))) {
					content_len = (size_t)strtoul(cl, NULL, 10);
					have_cl = 1;
				}
				char te[64] = "";
				if (get_hdr(req, "Transfer-Encoding", te, sizeof(te)) && strcasestr(te, "chunked") != NULL) {
					is_chunked = 1;
				}
				char exp_hdr[64] = "";
				if (!sent_100 && get_hdr(req, "Expect", exp_hdr, sizeof(exp_hdr)) &&
				    strcasecmp(exp_hdr, "100-continue") == 0) {
					static const char c100[] = "HTTP/1.1 100 Continue\r\n\r\n";
					if (write_all_fd(fd, c100, sizeof(c100) - 1) != 0) break;
					sent_100 = 1;
				}
				size_t hdr_bytes = (size_t)((hdr_end + 4) - req);
				size_t need = hdr_bytes + content_len + 1;
				if (have_cl && need > max_cap) {
					too_large = 1;
					break;
				}
				if (have_cl && need > cap) {
					char *grown = realloc(req, need);
					if (grown) {
						req = grown;
						cap = need;
						hdr_end = req + (hdr_bytes - 4);
					} else {
						fprintf(stderr, "holywisp-ci: realloc failed for request body (%zu bytes)\n", need);
						oom_grow = 1;
						break;
					}
				}
			}
		}
		if (hdr_end && !is_chunked && (total - (size_t)((hdr_end + 4) - req)) >= content_len) break;
		if (hdr_end && is_chunked) {
			const char *b = hdr_end + 4;
			size_t bl = total - (size_t)(b - req);
			// Complete when body ends with final chunk "0\r\n\r\n" or "\r\n0\r\n...trailers...\r\n\r\n".
			if (bl >= 5 && memcmp(b + bl - 5, "0\r\n\r\n", 5) == 0) break;
			if (bl >= 9 && memcmp(b + bl - 4, "\r\n\r\n", 4) == 0 &&
			    (memcmp(b, "0\r\n", 3) == 0 || strstr(b, "\r\n0\r\n") != NULL)) {
				break;
			}
			if (total + 65536 >= cap && cap < max_cap) {
				size_t ncap = cap * 2;
				if (ncap > max_cap) ncap = max_cap;
				size_t hdr_bytes = (size_t)((hdr_end + 4) - req);
				char *grown = realloc(req, ncap);
				if (grown) {
					req = grown;
					cap = ncap;
					hdr_end = req + (hdr_bytes - 4);
				} else {
					fprintf(stderr, "holywisp-ci: realloc failed for chunked body (%zu bytes)\n", ncap);
					oom_grow = 1;
					break;
				}
			}
		}
	}
	if (oom_grow) {
		send_http(fd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"out of memory\"}\n");
		free(req);
		close(fd);
		return;
	}
	if (too_large) {
		send_http(fd, 413, "Payload Too Large", "{\"ok\":false,\"error\":\"request body too large\"}\n");
		free(req);
		close(fd);
		return;
	}
	if (!hdr_end) {
		free(req);
		close(fd);
		return;
	}
	const char *body = hdr_end + 4;
	size_t body_len = total - (size_t)(body - req);
	char *decoded_body = NULL;
	if (is_chunked) {
		int drc = decode_chunked_body(body, body_len, max_cap, &decoded_body, &body_len);
		if (drc == -2) {
			send_http(fd, 413, "Payload Too Large", "{\"ok\":false,\"error\":\"chunked body too large\"}\n");
			free(req);
			close(fd);
			return;
		}
		if (drc == 1) {
			send_http(fd, 408, "Request Timeout", "{\"ok\":false,\"error\":\"incomplete chunked body\"}\n");
			free(req);
			close(fd);
			return;
		}
		if (drc != 0) {
			send_http(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid chunked encoding\"}\n");
			free(req);
			close(fd);
			return;
		}
		body = decoded_body;
	} else {
		if (have_cl && body_len < content_len) {
			send_http(fd, 408, "Request Timeout", "{\"ok\":false,\"error\":\"incomplete request body\"}\n");
			free(req);
			close(fd);
			return;
		}
		if (have_cl && body_len > content_len) body_len = content_len;
	}

	char method[16] = "", path[256] = "";
	if (sscanf(req, "%15s %255s", method, path) != 2) {
		send_http(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad request\"}\n");
		free(req);
		close(fd);
		return;
	}
	char *qmark = strchr(path, '?');
	char query[256] = "";
	if (qmark) {
		snprintf(query, sizeof(query), "%s", qmark + 1);
		*qmark = '\0';
	}

	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/events") == 0) {
		static const char sse_hdr[] = "HTTP/1.1 200 OK\r\n"
		                              "Content-Type: text/event-stream; charset=utf-8\r\n"
		                              "Cache-Control: no-cache, no-transform\r\n"
		                              "Connection: keep-alive\r\n"
		                              "X-Accel-Buffering: no\r\n\r\n";
		int sse_ok = (write_all_fd(fd, sse_hdr, sizeof(sse_hdr) - 1) == 0);
		if (sse_ok) {
			char *snap_json = NULL;
			size_t snap_len = 0;
			if (hw_ci_engine_snapshot_json(&snap_json, &snap_len) == 0 && snap_json) {
				static const char pre[] = "event: snapshot\ndata: ";
				static const char suf[] = "\n\n";
				if (write_all_fd(fd, pre, sizeof(pre) - 1) != 0 || write_all_fd(fd, snap_json, snap_len) != 0 ||
				    write_all_fd(fd, suf, sizeof(suf) - 1) != 0) {
					sse_ok = 0;
				}
				free(snap_json);
			}
		}
		if (sse_ok && sse_add_client(fd)) {
			free(req);
			return; // Keep socket open in non-blocking SSE subscriber pool.
		}
		free(req);
		close(fd);
		return;
	}

	char auth[320] = "", cookie[2048] = "", sig[128] = "", evt[64] = "";
	(void)get_hdr(req, "Authorization", auth, sizeof(auth));
	(void)get_hdr(req, "Cookie", cookie, sizeof(cookie));
	(void)get_hdr(req, "X-Hub-Signature-256", sig, sizeof(sig));
	(void)get_hdr(req, "X-GitHub-Event", evt, sizeof(evt));

	{
		int ostatus = 0, ncookies = 0;
		char oct[128] = "", oloc[768] = "";
		char ocookies[3][512];
		char *obody = NULL;
		size_t obody_len = 0;
		int ohr = hw_ci_engine_handle_oauth(method, path, query, cookie, auth, &ostatus, oct, sizeof(oct), oloc,
		                                    sizeof(oloc), ocookies, &ncookies, &obody, &obody_len);
		if (ohr == 1) {
			char hdr[4096];
			int off = snprintf(hdr, sizeof(hdr),
			                   "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nCache-Control: no-store\r\n"
			                   "Content-Length: %zu\r\nConnection: close\r\n",
			                   ostatus, status_reason_text(ostatus), oct[0] ? oct : "application/json; charset=utf-8",
			                   obody_len);
			if (oloc[0] && off > 0 && (size_t)off < sizeof(hdr)) {
				off += snprintf(hdr + off, sizeof(hdr) - (size_t)off, "Location: %s\r\n", oloc);
			}
			for (int i = 0; i < ncookies && off > 0 && (size_t)off < sizeof(hdr); i++) {
				off += snprintf(hdr + off, sizeof(hdr) - (size_t)off, "Set-Cookie: %s\r\n", ocookies[i]);
			}
			if (off > 0 && (size_t)off < sizeof(hdr)) {
				off += snprintf(hdr + off, sizeof(hdr) - (size_t)off, "\r\n");
				if (write_all_fd(fd, hdr, (size_t)off) == 0 && obody && obody_len > 0) {
					(void)write_all_fd(fd, obody, obody_len);
				}
			}
			free(obody);
			free(decoded_body);
			free(req);
			close(fd);
			return;
		}
	}

	// Fail closed unconditionally on standalone `ci serve`: raw CI logs and /api/repos + /api/targets
	// require Bearer auth or a valid GitHub OAuth session cookie. /api/status stays readable trimmed.
	if (strcmp(method, "GET") == 0) {
		int need_bearer = (strcmp(path, "/api/repos") == 0 || strcmp(path, "/api/targets") == 0);
		if (!need_bearer && strncmp(path, "/api/runs/", 10) == 0) {
			const char *sl = strstr(path + 10, "/logs");
			if (sl && (strcmp(sl, "/logs") == 0 || strcmp(sl, "/logs/raw") == 0)) need_bearer = 1;
		}
		if (need_bearer && !hw_ci_engine_check_auth(auth, cookie)) {
			static const char unauth[] = "{\"ok\":false,\"error\":\"unauthorized: bearer auth required\"}\n";
			send_http_typed_cc(fd, 401, "Unauthorized", "application/json; charset=utf-8", "no-store", unauth,
			                   sizeof(unauth) - 1);
			free(decoded_body);
			free(req);
			close(fd);
			return;
		}
	}

	int status = 0;
	char ct[128] = "", loc[256] = "";
	char *rbody = NULL;
	size_t rlen = 0;
	int hr = hw_ci_engine_handle_http_ex(method, path, query, auth, cookie, sig, evt, (const uint8_t *)body, body_len,
	                                     &status, ct, sizeof(ct), loc, sizeof(loc), &rbody, &rlen);
	if (hr == 1) {
		if (status == 302 && loc[0]) {
			char redir[512];
			int nrd = snprintf(redir, sizeof(redir),
			                   "HTTP/1.1 302 Found\r\nLocation: %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
			                   loc);
			if (nrd > 0) write_all_fd(fd, redir, (size_t)nrd);
		} else {
			send_http_typed(fd, status, status_reason_text(status), ct[0] ? ct : "application/json; charset=utf-8",
			                rbody ? rbody : "", rlen);
		}
		free(rbody);
	} else if (hr == 2) {
		char rp[640];
		snprintf(rp, sizeof(rp), "%s/runs/index.html", g_ci.ui_dir);
		if (!send_http_file(fd, rp)) {
			snprintf(rp, sizeof(rp), "%s/index.html", g_ci.ui_dir);
			if (!send_http_file(fd, rp)) {
				send_http(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"ci ui not built\"}\n");
			}
		}
	} else if (hr < 0) {
		send_http(fd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"internal error\"}\n");
	} else if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
		char idx[640];
		snprintf(idx, sizeof(idx), "%s/index.html", g_ci.ui_dir);
		if (!send_http_file(fd, idx)) {
			char resp[4096];
			char pub_url[512];
			pthread_mutex_lock(&g_ci.mu);
			int active = g_ci.active, queued = g_ci.queued, bwrap = g_ci.bwrap_ok;
			int wh_ok = strlen(g_ci.secrets.webhook_secret) >= 16;
			int api_ok = strlen(g_ci.secrets.api_token) >= 16;
			snprintf(pub_url, sizeof(pub_url), "%s", g_ci.secrets.public_url);
			pthread_mutex_unlock(&g_ci.mu);
			hw_ci_status_json(pub_url, bwrap, wh_ok, api_ok, active, queued, resp, sizeof(resp));
			send_http(fd, 200, "OK", resp);
		}
	} else if (strcmp(method, "GET") == 0 && path[0] == '/' && strstr(path, "..") == NULL) {
		char sp[1024];
		snprintf(sp, sizeof(sp), "%s%s", g_ci.ui_dir, path);
		if (!send_http_file(fd, sp)) {
			snprintf(sp, sizeof(sp), "%s%s/index.html", g_ci.ui_dir, path);
			if (!send_http_file(fd, sp)) {
				send_http(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not found\"}\n");
			}
		}
	} else {
		send_http(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"not found\"}\n");
	}
	free(decoded_body);
	free(req);
	close(fd);
}

static pthread_mutex_t g_ci_reconcile_mu = PTHREAD_MUTEX_INITIALIZER;

static int reconcile_orphaned_runs(int force_legacy) {
	pthread_mutex_lock(&g_ci_reconcile_mu);
	const char *rdir = ci_runs_dir();
	DIR *d = opendir(rdir);
	if (!d) {
		pthread_mutex_unlock(&g_ci_reconcile_mu);
		return 0;
	}
	int cleaned = 0;
	long self_pid = (long)getpid();
	long long now = (long long)time(NULL);
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		size_t len = strlen(de->d_name);
		if (len <= 5 || strcmp(de->d_name + len - 5, ".json") != 0) continue;
		char fp[1024];
		snprintf(fp, sizeof(fp), "%s/%s", rdir, de->d_name);
		FILE *f = fopen(fp, "r");
		if (!f) continue;
		char buf[16384];
		size_t rn = fread(buf, 1, sizeof(buf) - 1, f);
		fclose(f);
		buf[rn] = '\0';
		char rstate[32] = "";
		if (!json_get_str_in(buf, "state", rstate, sizeof(rstate))) continue;
		if (strcmp(rstate, "running") != 0 && strcmp(rstate, "queued") != 0) continue;

		long wpid = json_get_long_in(buf, "workerPid");
		long long hb = json_get_long_in(buf, "heartbeatAt");
		long long created = json_get_long_in(buf, "createdAt");
		long long started = json_get_long_in(buf, "startedAt");
		// Only reconcile runs whose owning worker PID is confirmed dead (ESRCH) or whose heartbeat
		// is stale past 5 minutes, so live runs owned by this or another active worker are never clobbered.
		if (wpid > 0) {
			if (wpid == self_pid) continue;
			if (kill((pid_t)wpid, 0) == 0 || errno == EPERM) {
				if (hb == 0 || (now - hb) <= 300) continue;
			}
		} else if (!force_legacy) {
			long long ref_ts = hb ? hb : (started ? started : created);
			if (ref_ts > 0 && (now - ref_ts) <= 300) continue;
		}

		char id[64] = "", repo[128] = "", slug[64] = "", branch[128] = "", sha[64] = "", event[32] = "",
		     runner[64] = "";
		ci_copy_runner_name(runner, sizeof(runner));
		(void)json_get_str_in(buf, "id", id, sizeof(id));
		if (ci_run_is_cancelled(id)) continue;
		(void)json_get_str_in(buf, "repo", repo, sizeof(repo));
		(void)json_get_str_in(buf, "slug", slug, sizeof(slug));
		(void)json_get_str_in(buf, "branch", branch, sizeof(branch));
		(void)json_get_str_in(buf, "sha", sha, sizeof(sha));
		(void)json_get_str_in(buf, "event", event, sizeof(event));
		(void)json_get_str_in(buf, "runner", runner, sizeof(runner));
		char ftmp[1088];
		snprintf(ftmp, sizeof(ftmp), "%s.tmp.%ld", fp, self_pid);
		FILE *wf = fopen(ftmp, "w");
		if (wf) {
			// Reconcile dead-worker orphans as interrupted (engine restarts during deploys are not build failures).
			fprintf(wf,
			        "{\"id\":\"%s\",\"repo\":\"%s\",\"slug\":\"%s\",\"branch\":\"%s\",\"sha\":\"%s\","
			        "\"event\":\"%s\",\"runner\":\"%s\",\"state\":\"interrupted\",\"status\":\"completed\","
			        "\"conclusion\":\"cancelled\",\"workerPid\":%ld,\"heartbeatAt\":%lld,"
			        "\"sandboxed\":true,\"hasTargets\":false,\"durationMs\":0,\"worktreeSetupMs\":0,"
			        "\"bwrapSetupMs\":0,\"depInstallMs\":0,\"createdAt\":%lld,\"startedAt\":%lld,\"finishedAt\":%lld,"
			        "\"error\":\"interrupted by engine restart (pid %ld on %s)\",\"url\":\"%s/runs/%s\","
			        "\"targetUrl\":\"%s/runs/%s\",\"steps\":[],\"targets\":[],\"stepResults\":[]}\n",
			        id, repo, slug, branch, sha, event, runner, wpid, now, created, started ? started : created, now,
			        wpid, runner, g_ci.secrets.public_url, id, g_ci.secrets.public_url, id);
			fclose(wf);
			if (rename(ftmp, fp) == 0) {
				cleaned++;
				// Post terminal GitHub commit status once (file is now terminal on disk, so replays skip it).
				uint64_t gh_inst = (uint64_t)strtoull(
				    strstr(buf, "\"ghInstallationId\":") ? strstr(buf, "\"ghInstallationId\":") + 19 : "0", NULL, 10);
				uint64_t gh_cr = (uint64_t)strtoull(
				    strstr(buf, "\"ghCheckRunId\":") ? strstr(buf, "\"ghCheckRunId\":") + 15 : "0", NULL, 10);
				if (repo[0] && sha[0]) {
					ci_run tmp_r;
					memset(&tmp_r, 0, sizeof(tmp_r));
					snprintf(tmp_r.id, sizeof(tmp_r.id), "%s", id);
					snprintf(tmp_r.repo, sizeof(tmp_r.repo), "%s", repo);
					snprintf(tmp_r.sha, sizeof(tmp_r.sha), "%s", sha);
					snprintf(tmp_r.runner, sizeof(tmp_r.runner), "%s", runner);
					tmp_r.gh_installation_id = gh_inst;
					tmp_r.gh_check_run_id = gh_cr;
					char desc[128];
					snprintf(desc, sizeof(desc), "interrupted by engine restart on %s", runner);
					(void)ghapp_report_check_run(&tmp_r, NULL, "completed", "cancelled");
					(void)report_gh_status(&tmp_r, "error", desc);
				}
				broadcast_run_finished_file(id);
			}
		}
	}
	closedir(d);
	pthread_mutex_unlock(&g_ci_reconcile_mu);
	return cleaned;
}

static void *ci_bg_thread(void *arg) {
	(void)arg;
	time_t last_probe = 0;
	time_t last_prune = 0;
	time_t probe_interval = HW_CI_BENCH_PROBE_TTL_S;
	for (;;) {
		int do_startup_reconcile = 0;
		int do_startup_sweep = 0;
		int do_reconcile = 0;
		int do_probe = 0;
		int do_prune = 0;
		time_t now = time(NULL);
		pthread_mutex_lock(&g_ci.bg_mu);
		if (!g_ci.bg_stop && !g_ci.reconcile_pending && !g_ci.startup_sweep_pending &&
		    !g_ci.startup_reconcile_pending && (now - last_probe) < probe_interval) {
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec += 10;
			(void)pthread_cond_timedwait(&g_ci.bg_cv, &g_ci.bg_mu, &ts);
		}
		if (g_ci.bg_stop) {
			pthread_mutex_unlock(&g_ci.bg_mu);
			break;
		}
		if (g_ci.startup_reconcile_pending) {
			do_startup_reconcile = 1;
			g_ci.startup_reconcile_pending = 0;
		}
		if (g_ci.startup_sweep_pending) {
			do_startup_sweep = 1;
			g_ci.startup_sweep_pending = 0;
		}
		if (g_ci.reconcile_pending) {
			do_reconcile = 1;
			g_ci.reconcile_pending = 0;
		}
		now = time(NULL);
		if (now - last_probe >= probe_interval) {
			do_probe = 1;
			last_probe = now;
		}
		if (now - last_prune >= HW_CI_WORKTREE_PRUNE_S) {
			do_prune = 1;
			last_prune = now;
		}
		pthread_mutex_unlock(&g_ci.bg_mu);

		if (do_startup_reconcile) {
			int reconciled = reconcile_orphaned_runs(1);
			if (reconciled > 0) {
				fprintf(stdout, "holywisp-ci: reconciled %d orphaned running/queued runs on startup\n", reconciled);
				fflush(stdout);
			}
		} else if (do_reconcile) {
			(void)reconcile_orphaned_runs(0);
		}
		if (do_startup_sweep) {
			if (pthread_mutex_trylock(&g_ci_prune_mu) == 0) {
				char wdir[512], odir[512], wndir[512];
				ci_work_dir(wdir, sizeof(wdir));
				ci_out_root(odir, sizeof(odir));
				ci_wine_root(wndir, sizeof(wndir));
				mkdir_p(wdir);
				mkdir_p(odir);
				mkdir_p(wndir);
				unsigned long ttl_s = hw_ci_work_ttl_sec();
				size_t max_keep = hw_ci_work_max_keep();
				size_t po = ci_prune_dir_stale(odir, NULL, 0, (time_t)ttl_s);
				size_t pw = ci_prune_dir_stale(wndir, NULL, 0, (time_t)ttl_s);
				size_t pwt = ci_prune_worktrees(wdir, NULL, 0);
				if (pwt > 0) ci_git_prune_all_worktrees();
				if (pwt > 0 || po > 0 || pw > 0) {
					fprintf(stderr,
					        "[holywisp-ci] startup sweep pruned work=%zu out=%zu wine=%zu (ttl=%lus max_keep=%zu)\n",
					        pwt, po, pw, ttl_s, max_keep);
				}
				pthread_mutex_unlock(&g_ci_prune_mu);
			}
		} else if (do_prune) {
			ci_prune_worktrees_now();
		}
		if (do_probe) {
			hw_ci_bench_probe_result bi = hw_ci_bench_probe(1);
			pthread_mutex_lock(&g_ci.mu);
			g_ci.bench_cache = bi;
			g_ci.bench_cache_valid = 1;
			pthread_mutex_unlock(&g_ci.mu);
			if (bi.state == HW_BENCH_DOWN &&
			    (strstr(bi.reason, "disabled") != NULL || strstr(bi.reason, ".ssh") != NULL ||
			     strstr(bi.reason, "HOME unset") != NULL)) {
				probe_interval = 300;
			} else {
				probe_interval = HW_CI_BENCH_PROBE_TTL_S;
			}
		}
	}
	return NULL;
}

int hw_ci_engine_start(int concurrency, const char *ui_dir, const char *runs_dir) {
	pthread_mutex_lock(&g_ci_life_mu);
	if (g_ci.engine_refs > 0) {
		if (ui_dir && ui_dir[0]) snprintf(g_ci.ui_dir, sizeof(g_ci.ui_dir), "%s", ui_dir);
		if (runs_dir && runs_dir[0]) snprintf(g_ci.runs_dir, sizeof(g_ci.runs_dir), "%s", runs_dir);
		g_ci.engine_refs++;
		pthread_mutex_unlock(&g_ci_life_mu);
		return 0;
	}
	signal(SIGPIPE, SIG_IGN);
	srand((unsigned int)time(NULL) ^ (unsigned int)getpid());
	memset(&g_ci, 0, sizeof(g_ci));
	g_ci.started_at = (long long)time(NULL);
	pthread_mutex_init(&g_ci.mu, NULL);
	pthread_cond_init(&g_ci.cv, NULL);
	pthread_mutex_init(&g_ci.bg_mu, NULL);
	pthread_cond_init(&g_ci.bg_cv, NULL);
	sse_init();
	load_secrets(&g_ci.secrets);
	(void)hw_ci_ghapp_cfg_load(&g_ci.ghapp, NULL);
	const char *env_ui = getenv("HW_CI_UI_DIR");
	snprintf(g_ci.ui_dir, sizeof(g_ci.ui_dir), "%s",
	         (ui_dir && ui_dir[0]) ? ui_dir : ((env_ui && env_ui[0]) ? env_ui : HW_CI_DEFAULT_UI_DIR));
	const char *env_runs = getenv("HW_CI_RUNS_DIR");
	snprintf(g_ci.runs_dir, sizeof(g_ci.runs_dir), "%s",
	         (runs_dir && runs_dir[0]) ? runs_dir : ((env_runs && env_runs[0]) ? env_runs : HW_CI_DEFAULT_RUNS_DIR));
	g_ci.bwrap_ok = probe_bwrap();
	mkdir_p(g_ci.runs_dir);
	int nworkers = concurrency > 0 ? concurrency : 1;
	if (nworkers > HW_CI_MAX_CONCURRENCY) nworkers = HW_CI_MAX_CONCURRENCY;
	g_ci.workers = calloc((size_t)nworkers, sizeof(pthread_t));
	if (!g_ci.workers) {
		pthread_mutex_unlock(&g_ci_life_mu);
		return -1;
	}
	g_ci.nworkers = nworkers;
	for (int i = 0; i < nworkers; i++) {
		pthread_create(&g_ci.workers[i], NULL, ci_worker_thread, NULL);
	}
	g_ci.bench_cache.state = HW_BENCH_DOWN;
	snprintf(g_ci.bench_cache.reason, sizeof(g_ci.bench_cache.reason), "probe pending");
	// Defer startup filesystem sweep (work/out/wine prune + git worktree prune) to ci_bg_thread
	// so bind()/listen() returns immediately without blocking on disk or git subprocesses.
	g_ci.startup_sweep_pending = 1;
	g_ci.bg_started = (pthread_create(&g_ci.bg_tid, NULL, ci_bg_thread, NULL) == 0);
	g_ci.engine_refs = 1;
	pthread_mutex_unlock(&g_ci_life_mu);
	return 0;
}

void hw_ci_engine_begin_drain(void) {
	pthread_mutex_lock(&g_ci_life_mu);
	if (g_ci.engine_refs > 0) {
		pthread_mutex_lock(&g_ci.mu);
		g_ci.draining = 1;
		pthread_cond_broadcast(&g_ci.cv);
		pthread_mutex_unlock(&g_ci.mu);
	}
	pthread_mutex_unlock(&g_ci_life_mu);
}

int hw_ci_engine_is_draining(void) {
	int draining = 0;
	pthread_mutex_lock(&g_ci_life_mu);
	if (g_ci.engine_refs > 0) {
		pthread_mutex_lock(&g_ci.mu);
		draining = g_ci.draining || g_ci.stop;
		pthread_mutex_unlock(&g_ci.mu);
	}
	pthread_mutex_unlock(&g_ci_life_mu);
	return draining;
}

void hw_ci_engine_stop(void) {
	pthread_mutex_lock(&g_ci_life_mu);
	if (g_ci.engine_refs <= 0) {
		pthread_mutex_unlock(&g_ci_life_mu);
		return;
	}
	g_ci.engine_refs--;
	if (g_ci.engine_refs > 0) {
		pthread_mutex_unlock(&g_ci_life_mu);
		return;
	}
	// Mark draining before joining background or worker threads so no new run is
	// accepted or dequeued while in-flight builds finish cleanly.
	pthread_mutex_lock(&g_ci.mu);
	g_ci.draining = 1;
	g_ci.stop = 1;
	int active_runs = g_ci.active;
	pthread_cond_broadcast(&g_ci.cv);
	pthread_mutex_unlock(&g_ci.mu);
	if (active_runs > 0) {
		fprintf(stderr, "[holywisp-ci] draining %d active run(s) before exit\n", active_runs);
	}
	pthread_mutex_lock(&g_ci.bg_mu);
	g_ci.bg_stop = 1;
	pthread_cond_broadcast(&g_ci.bg_cv);
	pthread_mutex_unlock(&g_ci.bg_mu);
	if (g_ci.bg_started) {
		pthread_join(g_ci.bg_tid, NULL);
		g_ci.bg_started = 0;
	}
	for (int i = 0; i < g_ci.nworkers; i++) {
		pthread_join(g_ci.workers[i], NULL);
	}
	free(g_ci.workers);
	g_ci.workers = NULL;
	g_ci.nworkers = 0;
	pthread_mutex_lock(&g_ci.sse_mu);
	for (int i = 0; i < MAX_SSE_CLIENTS; i++) {
		if (g_ci.sse_clients[i].fd >= 0) {
			close(g_ci.sse_clients[i].fd);
			g_ci.sse_clients[i].fd = -1;
		}
	}
	memset(g_ci.listeners, 0, sizeof(g_ci.listeners));
	pthread_mutex_unlock(&g_ci.sse_mu);
	pthread_mutex_destroy(&g_ci.sse_mu);
	pthread_cond_destroy(&g_ci.bg_cv);
	pthread_mutex_destroy(&g_ci.bg_mu);
	pthread_cond_destroy(&g_ci.cv);
	pthread_mutex_destroy(&g_ci.mu);
	pthread_mutex_unlock(&g_ci_life_mu);
}

int hw_ci_engine_reload(void) {
	pthread_mutex_lock(&g_ci_life_mu);
	if (g_ci.engine_refs <= 0) {
		pthread_mutex_unlock(&g_ci_life_mu);
		return -1;
	}
	ci_secrets new_sec;
	load_secrets(&new_sec);
	hw_ci_ghapp_cfg new_ghapp;
	memset(&new_ghapp, 0, sizeof(new_ghapp));
	(void)hw_ci_ghapp_cfg_load(&new_ghapp, NULL);
	pthread_mutex_lock(&g_ci.mu);
	g_ci.secrets = new_sec;
	g_ci.ghapp = new_ghapp;
	pthread_mutex_unlock(&g_ci.mu);
	pthread_mutex_unlock(&g_ci_life_mu);
	return 0;
}

int hw_ci_engine_add_listener(hw_ci_event_cb cb, void *ud) {
	if (!cb) return -1;
	pthread_mutex_lock(&g_ci.sse_mu);
	int slot = -1;
	for (int i = 0; i < MAX_CI_LISTENERS; i++) {
		if (!g_ci.listeners[i].cb) {
			g_ci.listeners[i].cb = cb;
			g_ci.listeners[i].ud = ud;
			slot = i;
			break;
		}
	}
	pthread_mutex_unlock(&g_ci.sse_mu);
	return slot;
}

void hw_ci_engine_remove_listener(int listener_id) {
	if (listener_id < 0 || listener_id >= MAX_CI_LISTENERS) return;
	pthread_mutex_lock(&g_ci.sse_mu);
	g_ci.listeners[listener_id].cb = NULL;
	g_ci.listeners[listener_id].ud = NULL;
	pthread_mutex_unlock(&g_ci.sse_mu);
}

const char *hw_ci_engine_ui_dir(void) {
	return g_ci.ui_dir[0] ? g_ci.ui_dir : HW_CI_DEFAULT_UI_DIR;
}

const char *hw_ci_engine_runs_dir(void) {
	return ci_runs_dir();
}

int hw_ci_engine_has_api_auth(void) {
	int ok = 0;
	pthread_mutex_lock(&g_ci.mu);
	ok = strlen(g_ci.secrets.api_token) >= 16;
	pthread_mutex_unlock(&g_ci.mu);
	return ok;
}

int hw_ci_engine_check_bearer(const char *auth_hdr_or_token) {
	if (!auth_hdr_or_token || !auth_hdr_or_token[0]) return 0;
	const char *tok = strncasecmp(auth_hdr_or_token, "Bearer ", 7) == 0 ? auth_hdr_or_token + 7 : auth_hdr_or_token;
	char expected[256] = "";
	pthread_mutex_lock(&g_ci.mu);
	snprintf(expected, sizeof(expected), "%s", g_ci.secrets.api_token);
	pthread_mutex_unlock(&g_ci.mu);
	if (strlen(expected) < 16) return 0;
	return hw_ci_ct_equal(expected, tok);
}

int hw_ci_engine_has_gh_oauth(void) {
	int ok = 0;
	pthread_mutex_lock(&g_ci.mu);
	ok = g_ci.secrets.gh_oauth_client_id[0] != '\0' && g_ci.secrets.gh_oauth_client_secret[0] != '\0' &&
	     strlen(g_ci.secrets.api_token) >= 16;
	pthread_mutex_unlock(&g_ci.mu);
	return ok;
}

static int ci_valid_gh_login(const char *login) {
	if (!login || !login[0]) return 0;
	size_t n = strlen(login);
	if (n > 39) return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)login[i];
		if (!(isalnum(c) || c == '-')) return 0;
	}
	return 1;
}

static int ci_safe_next_path(const char *next) {
	if (!next || next[0] != '/' || next[1] == '/') return 0;
	size_t n = strlen(next);
	if (n == 0 || n >= 240) return 0;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)next[i];
		if (c < 0x20 || c == 0x7f || c == ';') return 0;
	}
	return 1;
}

static int ci_extract_query_param(const char *qs, const char *name, char *out, size_t cap) {
	if (!qs || !name || !out || cap == 0) return 0;
	out[0] = '\0';
	size_t nlen = strlen(name);
	const char *p = qs;
	while (*p) {
		if (strncmp(p, name, nlen) == 0 && p[nlen] == '=') {
			p += nlen + 1;
			size_t o = 0;
			while (*p && *p != '&' && o + 1 < cap) {
				if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
					char hx[3] = {p[1], p[2], '\0'};
					out[o++] = (char)strtol(hx, NULL, 16);
					p += 3;
				} else if (*p == '+') {
					out[o++] = ' ';
					p++;
				} else {
					out[o++] = *p++;
				}
			}
			out[o] = '\0';
			return 1;
		}
		const char *amp = strchr(p, '&');
		if (!amp) break;
		p = amp + 1;
	}
	return 0;
}

static int ci_extract_cookie_val(const char *cookie_hdr, const char *name, char *out, size_t cap) {
	if (!cookie_hdr || !name || !out || cap == 0) return 0;
	out[0] = '\0';
	size_t nlen = strlen(name);
	const char *p = cookie_hdr;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ';') p++;
		if (strncmp(p, name, nlen) == 0 && p[nlen] == '=') {
			p += nlen + 1;
			size_t o = 0;
			while (*p && *p != ';' && o + 1 < cap) {
				out[o++] = *p++;
			}
			while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\t')) o--;
			out[o] = '\0';
			return 1;
		}
		const char *sc = strchr(p, ';');
		if (!sc) break;
		p = sc + 1;
	}
	return 0;
}

static int ci_hmac_domain_hex(const char *domain_prefix, const char *payload, char out_hex[65]) {
	char api_tok[256] = "";
	pthread_mutex_lock(&g_ci.mu);
	snprintf(api_tok, sizeof(api_tok), "%s", g_ci.secrets.api_token);
	pthread_mutex_unlock(&g_ci.mu);
	if (strlen(api_tok) < 16) return -1;
	char key[320];
	int kn = snprintf(key, sizeof(key), "%s%s", domain_prefix, api_tok);
	if (kn <= 0 || (size_t)kn >= sizeof(key)) return -1;
	uint8_t dig[HW_SHA256_LEN];
	hw_hmac_sha256((const uint8_t *)key, (size_t)kn, payload, strlen(payload), dig);
	hex_encode(dig, HW_SHA256_LEN, out_hex);
	return 0;
}

int hw_ci_engine_sign_session_cookie(const char *login, int64_t exp_unix, char *out_val, size_t out_cap) {
	if (!ci_valid_gh_login(login) || exp_unix <= 0 || !out_val || out_cap < 128) return -1;
	char payload[128];
	int pn = snprintf(payload, sizeof(payload), "%s.%lld", login, (long long)exp_unix);
	if (pn <= 0 || (size_t)pn >= sizeof(payload)) return -1;
	char sig[65];
	if (ci_hmac_domain_hex("hw-ci-session-v1:", payload, sig) != 0) return -1;
	int n = snprintf(out_val, out_cap, "%s.%s", payload, sig);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

int hw_ci_engine_check_cookie(const char *cookie_hdr, char *out_login, size_t login_cap) {
	if (out_login && login_cap > 0) out_login[0] = '\0';
	if (!cookie_hdr || !cookie_hdr[0]) return 0;
	char val[256] = "";
	if (!ci_extract_cookie_val(cookie_hdr, "hw_ci_session", val, sizeof(val))) return 0;
	char *dot1 = strchr(val, '.');
	if (!dot1) return 0;
	char *dot2 = strchr(dot1 + 1, '.');
	if (!dot2) return 0;
	*dot1 = '\0';
	*dot2 = '\0';
	const char *login = val;
	const char *exp_s = dot1 + 1;
	const char *sig = dot2 + 1;
	if (!ci_valid_gh_login(login) || strlen(sig) != 64) return 0;
	char *endp = NULL;
	long long exp_unix = strtoll(exp_s, &endp, 10);
	if (!endp || *endp != '\0' || exp_unix <= (long long)time(NULL)) return 0;
	char payload[128];
	int pn = snprintf(payload, sizeof(payload), "%s.%s", login, exp_s);
	if (pn <= 0 || (size_t)pn >= sizeof(payload)) return 0;
	char expected[65];
	if (ci_hmac_domain_hex("hw-ci-session-v1:", payload, expected) != 0) return 0;
	if (!hw_ci_ct_equal(expected, sig)) return 0;
	if (out_login && login_cap > 0) snprintf(out_login, login_cap, "%s", login);
	return 1;
}

int hw_ci_engine_check_auth(const char *auth_hdr, const char *cookie_hdr) {
	if (hw_ci_engine_check_bearer(auth_hdr)) return 1;
	return hw_ci_engine_check_cookie(cookie_hdr, NULL, 0);
}

static int ci_oauth_sign_state(char *out_state, size_t out_cap) {
	uint8_t rnd[16];
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0) return -1;
	ssize_t nread = read(fd, rnd, sizeof(rnd));
	close(fd);
	if (nread != (ssize_t)sizeof(rnd)) return -1;
	char nonce[33];
	hex_encode(rnd, sizeof(rnd), nonce);
	long long exp_unix = (long long)time(NULL) + 600;
	char payload[96];
	snprintf(payload, sizeof(payload), "%s.%lld", nonce, exp_unix);
	char sig[65];
	if (ci_hmac_domain_hex("hw-ci-oauth-state-v1:", payload, sig) != 0) return -1;
	int n = snprintf(out_state, out_cap, "%s.%s", payload, sig);
	return (n > 0 && (size_t)n < out_cap) ? 0 : -1;
}

static int ci_oauth_verify_state(const char *state) {
	if (!state || !state[0] || strlen(state) >= 160) return 0;
	char buf[160];
	snprintf(buf, sizeof(buf), "%s", state);
	char *dot1 = strchr(buf, '.');
	if (!dot1) return 0;
	char *dot2 = strchr(dot1 + 1, '.');
	if (!dot2) return 0;
	*dot1 = '\0';
	*dot2 = '\0';
	const char *exp_s = dot1 + 1;
	const char *sig = dot2 + 1;
	if (strlen(buf) != 32 || strlen(sig) != 64) return 0;
	size_t exp_len = strlen(exp_s);
	if (exp_len == 0 || exp_len > 20) return 0;
	char *endp = NULL;
	long long exp_unix = strtoll(exp_s, &endp, 10);
	if (!endp || *endp != '\0' || exp_unix <= (long long)time(NULL)) return 0;
	char payload[96];
	snprintf(payload, sizeof(payload), "%.32s.%.20s", buf, exp_s);
	char expected[65];
	if (ci_hmac_domain_hex("hw-ci-oauth-state-v1:", payload, expected) != 0) return 0;
	return hw_ci_ct_equal(expected, sig);
}

static int ci_login_in_allowlist(const char *login, const char *csv) {
	if (!login || !login[0] || !csv || !csv[0]) return 0;
	const char *p = csv;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == ',') p++;
		const char *start = p;
		while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
		size_t len = (size_t)(p - start);
		if (len > 0 && len == strlen(login) && strncasecmp(start, login, len) == 0) return 1;
	}
	return 0;
}

int hw_ci_engine_handle_oauth(const char *method, const char *path, const char *query, const char *cookie_hdr,
                              const char *auth_hdr, int *out_status, char *out_ct, size_t ct_cap, char *out_location,
                              size_t loc_cap, char out_cookies[3][512], int *out_cookie_count, char **out_body,
                              size_t *out_body_len) {
	if (!method || !path || !out_status || !out_body || !out_body_len) return -1;
	*out_body = NULL;
	*out_body_len = 0;
	if (out_ct && ct_cap) out_ct[0] = '\0';
	if (out_location && loc_cap) out_location[0] = '\0';
	if (out_cookie_count) *out_cookie_count = 0;
	const char *qs = query ? query : "";

	if (strcmp(method, "GET") == 0 && strcmp(path, "/api/auth/me") == 0) {
		char login[64] = "";
		int has_oauth = hw_ci_engine_has_gh_oauth();
		int is_bearer = hw_ci_engine_check_bearer(auth_hdr);
		int is_cookie = hw_ci_engine_check_cookie(cookie_hdr, login, sizeof(login));
		const char *meth = is_cookie ? "github" : (is_bearer ? "bearer" : "none");
		char resp[384];
		snprintf(resp, sizeof(resp),
		         "{\"ok\":true,\"authenticated\":%s,\"method\":\"%s\",\"login\":\"%s\",\"githubOAuthConfigured\":%s}\n",
		         (is_cookie || is_bearer) ? "true" : "false", meth, is_cookie ? login : "",
		         has_oauth ? "true" : "false");
		return set_json_resp(200, resp, out_status, out_ct, ct_cap, out_body, out_body_len);
	}

	if ((strcmp(method, "POST") == 0 && strcmp(path, "/api/auth/logout") == 0) ||
	    (strcmp(method, "GET") == 0 && strcmp(path, "/github/logout") == 0)) {
		if (out_cookies && out_cookie_count) {
			snprintf(out_cookies[(*out_cookie_count)++], 512,
			         "hw_ci_session=; Path=/; HttpOnly; Secure; SameSite=Lax; Max-Age=0");
		}
		if (strcmp(method, "GET") == 0) {
			*out_status = 302;
			if (out_location && loc_cap) snprintf(out_location, loc_cap, "/");
			return 1;
		}
		return set_json_resp(200, "{\"ok\":true}\n", out_status, out_ct, ct_cap, out_body, out_body_len);
	}

	if (strcmp(method, "GET") == 0 && strcmp(path, "/github/login") == 0) {
		char cid[128] = "", pub[256] = "";
		int has_oauth = 0;
		pthread_mutex_lock(&g_ci.mu);
		has_oauth = g_ci.secrets.gh_oauth_client_id[0] != '\0' && g_ci.secrets.gh_oauth_client_secret[0] != '\0' &&
		            strlen(g_ci.secrets.api_token) >= 16;
		snprintf(cid, sizeof(cid), "%s", g_ci.secrets.gh_oauth_client_id);
		snprintf(pub, sizeof(pub), "%s", g_ci.secrets.public_url);
		pthread_mutex_unlock(&g_ci.mu);
		if (!has_oauth) {
			return set_json_resp(
			    503,
			    "{\"ok\":false,\"error\":\"GitHub OAuth not configured: set HW_CI_GH_OAUTH_CLIENT_ID and "
			    "HW_CI_GH_OAUTH_CLIENT_SECRET in ~/.config/holywisp-ci/secrets.env\"}\n",
			    out_status, out_ct, ct_cap, out_body, out_body_len);
		}
		char state[160] = "";
		if (ci_oauth_sign_state(state, sizeof(state)) != 0) {
			return set_json_resp(500, "{\"ok\":false,\"error\":\"failed to generate oauth state\"}\n", out_status,
			                     out_ct, ct_cap, out_body, out_body_len);
		}
		char cb_url[320], cb_enc[512];
		snprintf(cb_url, sizeof(cb_url), "%s/github/callback", pub);
		ci_url_encode_name(cb_url, cb_enc, sizeof(cb_enc));
		if (out_cookies && out_cookie_count) {
			snprintf(out_cookies[(*out_cookie_count)++], 512,
			         "hw_ci_oauth_state=%s; Path=/github; HttpOnly; Secure; SameSite=Lax; Max-Age=600", state);
			char next[256] = "";
			if (ci_extract_query_param(qs, "next", next, sizeof(next)) && ci_safe_next_path(next)) {
				snprintf(out_cookies[(*out_cookie_count)++], 512,
				         "hw_ci_oauth_next=%s; Path=/github; HttpOnly; Secure; SameSite=Lax; Max-Age=600", next);
			}
		}
		*out_status = 302;
		if (out_location && loc_cap) {
			snprintf(out_location, loc_cap,
			         "https://github.com/login/oauth/authorize?client_id=%s&redirect_uri=%s&scope=read%%3Aorg&state=%s",
			         cid, cb_enc, state);
		}
		return 1;
	}

	if (strcmp(method, "GET") == 0 && strcmp(path, "/github/callback") == 0) {
		char code[256] = "", state[160] = "", cookie_state[160] = "";
		(void)ci_extract_query_param(qs, "code", code, sizeof(code));
		(void)ci_extract_query_param(qs, "state", state, sizeof(state));
		(void)ci_extract_cookie_val(cookie_hdr, "hw_ci_oauth_state", cookie_state, sizeof(cookie_state));
		if (!code[0] || !state[0] || !cookie_state[0] || !hw_ci_ct_equal(state, cookie_state) ||
		    !ci_oauth_verify_state(state)) {
			return set_json_resp(400, "{\"ok\":false,\"error\":\"invalid or expired oauth state\"}\n", out_status,
			                     out_ct, ct_cap, out_body, out_body_len);
		}
		char cid[128] = "", csec[256] = "", pub[256] = "", allowed_users[256] = "", allowed_org[128] = "";
		pthread_mutex_lock(&g_ci.mu);
		snprintf(cid, sizeof(cid), "%s", g_ci.secrets.gh_oauth_client_id);
		snprintf(csec, sizeof(csec), "%s", g_ci.secrets.gh_oauth_client_secret);
		snprintf(pub, sizeof(pub), "%s", g_ci.secrets.public_url);
		snprintf(allowed_users, sizeof(allowed_users), "%s", g_ci.secrets.gh_allowed_users);
		snprintf(allowed_org, sizeof(allowed_org), "%s", g_ci.secrets.gh_allowed_org);
		pthread_mutex_unlock(&g_ci.mu);
		if (!cid[0] || !csec[0]) {
			return set_json_resp(503, "{\"ok\":false,\"error\":\"GitHub OAuth not configured\"}\n", out_status, out_ct,
			                     ct_cap, out_body, out_body_len);
		}
		char cb_url[320], cb_enc[512], code_enc[512], csec_enc[512], form[2048];
		snprintf(cb_url, sizeof(cb_url), "%s/github/callback", pub);
		ci_url_encode_name(cb_url, cb_enc, sizeof(cb_enc));
		ci_url_encode_name(code, code_enc, sizeof(code_enc));
		ci_url_encode_name(csec, csec_enc, sizeof(csec_enc));
		snprintf(form, sizeof(form), "client_id=%s&client_secret=%s&code=%s&redirect_uri=%s", cid, csec_enc, code_enc,
		         cb_enc);
		char tok_resp[4096] = "";
		long hcode = 0;
		if (ci_curl_request("POST", "https://github.com/login/oauth/access_token", NULL,
		                    "application/x-www-form-urlencoded", form, strlen(form), 15, tok_resp, sizeof(tok_resp),
		                    &hcode) != 0 ||
		    hcode < 200 || hcode >= 300) {
			return set_json_resp(502, "{\"ok\":false,\"error\":\"github oauth token exchange failed\"}\n", out_status,
			                     out_ct, ct_cap, out_body, out_body_len);
		}
		char access_token[256] = "";
		if (!json_get_str_in(tok_resp, "access_token", access_token, sizeof(access_token)) || !access_token[0]) {
			return set_json_resp(401, "{\"ok\":false,\"error\":\"github oauth did not return access_token\"}\n",
			                     out_status, out_ct, ct_cap, out_body, out_body_len);
		}
		char user_resp[8192] = "";
		long ucode = 0;
		if (ci_curl_request("GET", "https://api.github.com/user", access_token, NULL, NULL, 0, 15, user_resp,
		                    sizeof(user_resp), &ucode) != 0 ||
		    ucode != 200) {
			return set_json_resp(502, "{\"ok\":false,\"error\":\"failed to fetch github user\"}\n", out_status, out_ct,
			                     ct_cap, out_body, out_body_len);
		}
		char login[64] = "";
		if (!json_get_str_in(user_resp, "login", login, sizeof(login)) || !ci_valid_gh_login(login)) {
			return set_json_resp(401, "{\"ok\":false,\"error\":\"invalid github login\"}\n", out_status, out_ct, ct_cap,
			                     out_body, out_body_len);
		}
		int allowed = ci_login_in_allowlist(login, allowed_users);
		if (!allowed && allowed_org[0]) {
			char org_url[256], org_resp[4096] = "";
			long ocode = 0;
			snprintf(org_url, sizeof(org_url), "https://api.github.com/user/memberships/orgs/%s", allowed_org);
			if (ci_curl_request("GET", org_url, access_token, NULL, NULL, 0, 15, org_resp, sizeof(org_resp), &ocode) ==
			        0 &&
			    ocode == 200) {
				char mstate[32] = "";
				if (json_get_str_in(org_resp, "state", mstate, sizeof(mstate)) && strcmp(mstate, "active") == 0) {
					allowed = 1;
				}
			}
		}
		if (!allowed) {
			char html[512];
			int hn = snprintf(
			    html, sizeof(html),
			    "<!doctype html><html><body style=\"font-family:system-ui,sans-serif;background:#0d1117;color:#e6edf3;padding:40px\">"
			    "<h2>Access denied</h2><p>GitHub user <code>%s</code> is not allowed on holywisp-ci.</p>"
			    "<p><a style=\"color:#58a6ff\" href=\"/\">Back to runs</a></p></body></html>\n",
			    login);
			return set_heap_resp(403, "text/html; charset=utf-8", html, (size_t)(hn > 0 ? hn : 0), out_status, out_ct,
			                     ct_cap, out_body, out_body_len);
		}
		char sess[256] = "";
		if (hw_ci_engine_sign_session_cookie(login, (int64_t)time(NULL) + 604800, sess, sizeof(sess)) != 0) {
			return set_json_resp(500, "{\"ok\":false,\"error\":\"failed to sign session\"}\n", out_status, out_ct,
			                     ct_cap, out_body, out_body_len);
		}
		char next[256] = "/";
		char next_cookie[256] = "";
		if (ci_extract_cookie_val(cookie_hdr, "hw_ci_oauth_next", next_cookie, sizeof(next_cookie)) &&
		    ci_safe_next_path(next_cookie)) {
			snprintf(next, sizeof(next), "%s", next_cookie);
		}
		if (out_cookies && out_cookie_count) {
			snprintf(out_cookies[(*out_cookie_count)++], 512,
			         "hw_ci_session=%s; Path=/; HttpOnly; Secure; SameSite=Lax; Max-Age=604800", sess);
			snprintf(out_cookies[(*out_cookie_count)++], 512,
			         "hw_ci_oauth_state=; Path=/github; HttpOnly; Secure; SameSite=Lax; Max-Age=0");
			snprintf(out_cookies[(*out_cookie_count)++], 512,
			         "hw_ci_oauth_next=; Path=/github; HttpOnly; Secure; SameSite=Lax; Max-Age=0");
		}
		*out_status = 302;
		if (out_location && loc_cap) snprintf(out_location, loc_cap, "%s", next);
		return 1;
	}

	return 0;
}

int hw_ci_engine_cancel(const char *run_id) {
	if (!run_id || !run_id[0] || strstr(run_id, "..") != NULL || strchr(run_id, '/') != NULL) return -1;
	pid_t pgids[MAX_CI_STEPS];
	int npgids = 0;
	ci_run queued_copy;
	char cancel_runner[64] = "";
	int was_queued = 0;
	int result = 0;

	pthread_mutex_lock(&g_ci.mu);
	for (int i = g_ci.count - 1; i >= 0; i--) {
		if (strcmp(g_ci.runs[i].id, run_id) != 0) continue;
		if (strcmp(g_ci.runs[i].state, "queued") == 0) {
			g_ci.runs[i].cancelled = 1;
			snprintf(g_ci.runs[i].state, sizeof(g_ci.runs[i].state), "cancelled");
			snprintf(g_ci.runs[i].error, sizeof(g_ci.runs[i].error), "cancelled by user");
			g_ci.runs[i].finished_at = (long long)time(NULL);
			if (g_ci.queued > 0) g_ci.queued--;
			queued_copy = g_ci.runs[i];
			was_queued = 1;
			result = 1;
		} else if (strcmp(g_ci.runs[i].state, "running") == 0) {
			g_ci.runs[i].cancelled = 1;
			snprintf(g_ci.runs[i].error, sizeof(g_ci.runs[i].error), "cancelled by user");
			snprintf(cancel_runner, sizeof(cancel_runner), "%s", g_ci.runs[i].runner);
			for (int k = 0; k < MAX_CI_STEPS; k++) {
				if (g_ci.runs[i].child_pgids[k] > 0) pgids[npgids++] = g_ci.runs[i].child_pgids[k];
			}
			result = 1;
		} else {
			result = 2;
		}
		break;
	}
	pthread_mutex_unlock(&g_ci.mu);

	// Signal active step process groups outside g_ci.mu so bwrap sandboxes stop immediately.
	for (int k = 0; k < npgids; k++) {
		(void)kill(-pgids[k], SIGTERM);
	}
	if (strcmp(cancel_runner, "host-bench") == 0) {
		(void)hw_ci_bench_cancel(HW_CI_BENCH_HOST, run_id);
	}
	if (was_queued) {
		persist_run_files(&queued_copy, "[holywisp-ci] cancelled while queued\n");
		broadcast_run_finished_file(queued_copy.id);
	}
	if (result == 0) {
		// Fall back to disk for queued/running runs not present in the 128-slot in-memory ring.
		char jp[1024];
		snprintf(jp, sizeof(jp), "%s/%s.json", ci_runs_dir(), run_id);
		size_t jlen = 0;
		char *jbuf = read_file_alloc(jp, 2u * 1024u * 1024u, &jlen);
		if (!jbuf) return 0;
		char rstate[32] = "";
		(void)json_get_str_in(jbuf, "state", rstate, sizeof(rstate));
		if (strcmp(rstate, "queued") != 0 && strcmp(rstate, "running") != 0) {
			free(jbuf);
			return 2;
		}
		ci_run dr;
		memset(&dr, 0, sizeof(dr));
		snprintf(dr.id, sizeof(dr.id), "%s", run_id);
		(void)json_get_str_in(jbuf, "repo", dr.repo, sizeof(dr.repo));
		(void)json_get_str_in(jbuf, "slug", dr.slug, sizeof(dr.slug));
		(void)json_get_str_in(jbuf, "branch", dr.branch, sizeof(dr.branch));
		(void)json_get_str_in(jbuf, "sha", dr.sha, sizeof(dr.sha));
		(void)json_get_str_in(jbuf, "event", dr.event, sizeof(dr.event));
		(void)json_get_str_in(jbuf, "runner", dr.runner, sizeof(dr.runner));
		dr.created_at = json_get_long_in(jbuf, "createdAt");
		dr.started_at = json_get_long_in(jbuf, "startedAt");
		dr.finished_at = (long long)time(NULL);
		dr.cancelled = 1;
		snprintf(dr.state, sizeof(dr.state), "cancelled");
		snprintf(dr.error, sizeof(dr.error), "cancelled by user");
		free(jbuf);
		persist_run_files(&dr, "[holywisp-ci] cancelled (disk-only run)\n");
		broadcast_run_finished_file(dr.id);
		return 1;
	}
	return result;
}

typedef struct ci_http_pool {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	int q[HW_CI_HTTP_QUEUE_CAP];
	int head;
	int tail;
	int count;
	int stop;
} ci_http_pool;

typedef struct ci_pending_http {
	int fd;
	long long accepted_ms;
} ci_pending_http;

static void ci_http_set_timeouts(int fd) {
	struct timeval rtv = {.tv_sec = HW_CI_HTTP_RCVTIMEO_S, .tv_usec = 0};
	struct timeval stv = {.tv_sec = HW_CI_HTTP_SNDTIMEO_S, .tv_usec = 0};
	(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
	(void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
}

static void ci_http_send_busy(int fd) {
	static const char body[] = "{\"ok\":false,\"error\":\"http server busy\"}\n";
	char hdr[256];
	int hlen = snprintf(hdr, sizeof(hdr),
	                    "HTTP/1.1 503 Service Unavailable\r\n"
	                    "Content-Type: application/json; charset=utf-8\r\n"
	                    "Content-Length: %zu\r\n"
	                    "Connection: close\r\n\r\n",
	                    sizeof(body) - 1);
	if (hlen > 0) (void)send(fd, hdr, (size_t)hlen, MSG_NOSIGNAL | MSG_DONTWAIT);
	(void)send(fd, body, sizeof(body) - 1, MSG_NOSIGNAL | MSG_DONTWAIT);
	close(fd);
}

static void *ci_http_worker_thread(void *arg) {
	ci_http_pool *pool = arg;
	for (;;) {
		pthread_mutex_lock(&pool->mu);
		while (pool->count == 0 && !pool->stop) {
			pthread_cond_wait(&pool->cv, &pool->mu);
		}
		if (pool->count == 0 && pool->stop) {
			pthread_mutex_unlock(&pool->mu);
			break;
		}
		int cfd = pool->q[pool->head];
		pool->head = (pool->head + 1) % HW_CI_HTTP_QUEUE_CAP;
		pool->count--;
		pthread_mutex_unlock(&pool->mu);

		int fl = fcntl(cfd, F_GETFL, 0);
		if (fl >= 0 && (fl & O_NONBLOCK)) (void)fcntl(cfd, F_SETFL, fl & ~O_NONBLOCK);
		ci_http_set_timeouts(cfd);
		handle_http_conn(cfd);
	}
	return NULL;
}

static int ci_http_pool_push(ci_http_pool *pool, int cfd) {
	pthread_mutex_lock(&pool->mu);
	if (pool->count >= HW_CI_HTTP_QUEUE_CAP) {
		pthread_mutex_unlock(&pool->mu);
		return -1;
	}
	pool->q[pool->tail] = cfd;
	pool->tail = (pool->tail + 1) % HW_CI_HTTP_QUEUE_CAP;
	pool->count++;
	pthread_cond_signal(&pool->cv);
	pthread_mutex_unlock(&pool->mu);
	return 0;
}

static int ci_serve(const char *host, int port, int concurrency, const char *ui_dir) {
	if (hw_ci_engine_start(concurrency, ui_dir, NULL) != 0) return 1;

	pthread_t hb_tid;
	pthread_create(&hb_tid, NULL, sse_heartbeat_thread, NULL);
	pthread_detach(hb_tid);

	int sfd = -1;
	int inherited_socket = 0;
	const char *lf = getenv("LISTEN_FDS");
	if (lf && atoi(lf) >= 1) {
		sfd = 3; // SD_LISTEN_FDS_START (systemd socket activation keeps listener alive across restarts)
		inherited_socket = 1;
	} else {
		sfd = socket(AF_INET, SOCK_STREAM, 0);
		if (sfd < 0) {
			perror("holywisp ci: socket");
			hw_ci_engine_stop();
			return 1;
		}
		int one = 1;
		setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
		setsockopt(sfd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
		struct sockaddr_in addr;
		memset(&addr, 0, sizeof(addr));
		addr.sin_family = AF_INET;
		addr.sin_port = htons((uint16_t)port);
		if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
			fprintf(stderr, "holywisp ci: invalid bind host '%s'\n", host);
			close(sfd);
			hw_ci_engine_stop();
			return 1;
		}
		if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(sfd, 128) != 0) {
			perror("holywisp ci: bind/listen");
			close(sfd);
			hw_ci_engine_stop();
			return 1;
		}
	}

	// Arm startup orphan reconcile asynchronously after listen() so /api/status responds immediately.
	pthread_mutex_lock(&g_ci.bg_mu);
	g_ci.startup_reconcile_pending = 1;
	pthread_cond_signal(&g_ci.bg_cv);
	pthread_mutex_unlock(&g_ci.bg_mu);

	ci_http_pool pool;
	memset(&pool, 0, sizeof(pool));
	pthread_mutex_init(&pool.mu, NULL);
	pthread_cond_init(&pool.cv, NULL);
	pthread_t http_tids[HW_CI_HTTP_WORKERS];
	int n_http_workers = 0;
	for (int i = 0; i < HW_CI_HTTP_WORKERS; i++) {
		if (pthread_create(&http_tids[i], NULL, ci_http_worker_thread, &pool) == 0) {
			n_http_workers++;
		}
	}
	if (n_http_workers == 0) {
		fprintf(stderr, "holywisp ci: failed to start HTTP worker pool\n");
		pthread_cond_destroy(&pool.cv);
		pthread_mutex_destroy(&pool.mu);
		close(sfd);
		hw_ci_engine_stop();
		return 1;
	}

	fprintf(stdout,
	        "holywisp-ci (C11) listening on http://%s:%d (public=%s bwrap=%d repos=%zu workers=%d http=%d "
	        "inherited=%d)\n",
	        host, port, g_ci.secrets.public_url, g_ci.bwrap_ok, g_pinned_repo_count, g_ci.nworkers, n_http_workers,
	        inherited_socket);
	fflush(stdout);

	// Hold newly accepted sockets in a non-blocking poll set until their first byte arrives so
	// idle/0-byte connections never tie up HTTP worker threads or stall /api/status.
	ci_pending_http pending[HW_CI_HTTP_MAX_PENDING];
	int npending = 0;
	struct pollfd pfds[1 + HW_CI_HTTP_MAX_PENDING];
	for (;;) {
		pfds[0].fd = sfd;
		pfds[0].events = POLLIN;
		pfds[0].revents = 0;
		for (int i = 0; i < npending; i++) {
			pfds[1 + i].fd = pending[i].fd;
			pfds[1 + i].events = POLLIN;
			pfds[1 + i].revents = 0;
		}
		int pr = poll(pfds, (nfds_t)(1 + npending), 500);
		if (pr < 0) {
			if (errno == EINTR) continue;
			break;
		}
		long long now_ms = ci_monotonic_ms();
		int keep = 0;
		for (int i = 0; i < npending; i++) {
			short rev = pfds[1 + i].revents;
			int pfd = pending[i].fd;
			if (rev & POLLIN) {
				if (ci_http_pool_push(&pool, pfd) != 0) ci_http_send_busy(pfd);
				continue;
			}
			if (rev & (POLLERR | POLLHUP | POLLNVAL)) {
				close(pfd);
				continue;
			}
			if (now_ms - pending[i].accepted_ms >= HW_CI_HTTP_IDLE_MS) {
				close(pfd);
				continue;
			}
			pending[keep++] = pending[i];
		}
		npending = keep;

		if (pfds[0].revents & (POLLERR | POLLNVAL)) break;
		if (pfds[0].revents & POLLIN) {
			int cfd = accept(sfd, NULL, NULL);
			if (cfd >= 0) {
				int fl = fcntl(cfd, F_GETFL, 0);
				if (fl >= 0) (void)fcntl(cfd, F_SETFL, fl | O_NONBLOCK);
				if (npending >= HW_CI_HTTP_MAX_PENDING) {
					// Evict oldest silent connection so idle peers cannot lock out probes.
					close(pending[0].fd);
					memmove(&pending[0], &pending[1], (size_t)(npending - 1) * sizeof(pending[0]));
					npending--;
				}
				pending[npending].fd = cfd;
				pending[npending].accepted_ms = now_ms;
				npending++;
			}
		}
	}
	for (int i = 0; i < npending; i++) close(pending[i].fd);
	pthread_mutex_lock(&pool.mu);
	pool.stop = 1;
	pthread_cond_broadcast(&pool.cv);
	pthread_mutex_unlock(&pool.mu);
	for (int i = 0; i < n_http_workers; i++) pthread_join(http_tids[i], NULL);
	pthread_cond_destroy(&pool.cv);
	pthread_mutex_destroy(&pool.mu);
	close(sfd);
	hw_ci_engine_stop();
	return 0;
}

static int run_gh_exec(const char *const argv[], char *out, size_t out_cap) {
	if (out && out_cap) out[0] = '\0';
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
		dup2(pfd[1], STDERR_FILENO);
		close(pfd[1]);
		execvp(argv[0], (char *const *)(uintptr_t)argv);
		_exit(127);
	}
	close(pfd[1]);
	size_t used = 0;
	if (out && out_cap > 0) {
		while (used + 1 < out_cap) {
			ssize_t r = read(pfd[0], out + used, out_cap - 1 - used);
			if (r <= 0) break;
			used += (size_t)r;
		}
		out[used] = '\0';
	}
	char drain[1024];
	while (read(pfd[0], drain, sizeof(drain)) > 0) {
	}
	close(pfd[0]);
	int st = 0;
	if (waitpid(pid, &st, 0) < 0) return -1;
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int ci_hooks_sync(const char *webhook_url, const char *webhook_secret, int dry_run) {
	int all_ok = 1;
	char body[16384];
	size_t o = 0;
	for (size_t i = 0; i < g_pinned_repo_count && o + 512 < sizeof(body); i++) {
		const hw_ci_repo *r = &g_pinned_repos[i];
		if (dry_run) {
			o += (size_t)snprintf(body + o, sizeof(body) - o, "%s{\"repo\":\"%s\",\"ok\":true,\"dryRun\":true}",
			                      i ? "," : "", r->full_name);
			continue;
		}
		char list_ep[256], list_out[16384] = "";
		snprintf(list_ep, sizeof(list_ep), "repos/%s/hooks", r->full_name);
		const char *largv[] = {"gh", "api", list_ep, NULL};
		long existing_id = 0;
		if (run_gh_exec(largv, list_out, sizeof(list_out)) == 0 && list_out[0] == '[') {
			const char *hit = strstr(list_out, webhook_url);
			if (hit) {
				// Walk backwards to the nearest enclosing object's "id": field.
				const char *obj = hit;
				while (obj > list_out && *obj != '{') obj--;
				const char *idp = strstr(obj, "\"id\":");
				if (idp && idp < hit) existing_id = strtol(idp + 5, NULL, 10);
			}
		}
		char target_ep[288], url_f[600], sec_f[320], err_out[512] = "", esc_err[512] = "";
		snprintf(url_f, sizeof(url_f), "config[url]=%s", webhook_url);
		snprintf(sec_f, sizeof(sec_f), "config[secret]=%s", webhook_secret);
		int rc = -1;
		if (existing_id > 0) {
			snprintf(target_ep, sizeof(target_ep), "repos/%s/hooks/%ld", r->full_name, existing_id);
			const char *pargv[] = {"gh",
			                       "api",
			                       "-X",
			                       "PATCH",
			                       target_ep,
			                       "-F",
			                       "active=true",
			                       "-f",
			                       "events[]=push",
			                       "-f",
			                       "events[]=pull_request",
			                       "-f",
			                       url_f,
			                       "-f",
			                       "config[content_type]=json",
			                       "-f",
			                       sec_f,
			                       "-f",
			                       "config[insecure_ssl]=0",
			                       NULL};
			rc = run_gh_exec(pargv, err_out, sizeof(err_out));
		} else {
			const char *pargv[] = {"gh",
			                       "api",
			                       "-X",
			                       "POST",
			                       list_ep,
			                       "-f",
			                       "name=web",
			                       "-F",
			                       "active=true",
			                       "-f",
			                       "events[]=push",
			                       "-f",
			                       "events[]=pull_request",
			                       "-f",
			                       url_f,
			                       "-f",
			                       "config[content_type]=json",
			                       "-f",
			                       sec_f,
			                       "-f",
			                       "config[insecure_ssl]=0",
			                       NULL};
			rc = run_gh_exec(pargv, err_out, sizeof(err_out));
		}
		if (rc != 0) all_ok = 0;
		json_escape(err_out, esc_err, sizeof(esc_err));
		o += (size_t)snprintf(body + o, sizeof(body) - o,
		                      "%s{\"repo\":\"%s\",\"ok\":%s,\"action\":\"%s\",\"error\":\"%s\"}", i ? "," : "",
		                      r->full_name, rc == 0 ? "true" : "false", existing_id > 0 ? "patch" : "post",
		                      rc == 0 ? "" : esc_err);
	}
	printf("{\"ok\":%s,\"webhookUrl\":\"%s\",\"results\":[%s]}\n", all_ok ? "true" : "false", webhook_url, body);
	return all_ok ? 0 : 1;
}

static int ci_wants_json(int argc, char **argv) {
	for (int i = 2; i < argc; i++) {
		if (argv[i] && strcmp(argv[i], "--json") == 0) return 1;
	}
	return 0;
}

static void ci_print_help(int argc, char **argv) {
	hw_etui_theme t;
	hw_etui_theme_init(&t, -1, 0, argc, argv, stdout);
	char brand[192], title[128];
	hw_etui_frvr_wordmark(&t, brand, sizeof(brand));
	hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_CYAN, "holyWisp CI", title, sizeof(title));
	printf("%s %s\n\n", brand, title);
	static const char *const cmds[][2] = {
	    {"status", "[--json]"},
	    {"repos", "[--json]"},
	    {"targets", "[--json]"},
	    {"runs", "[--json]"},
	    {"latest", "<repo>"},
	    {"watch", "<runId> [--timeout S]"},
	    {"logs", "<runId>"},
	    {"trigger", "<repo> [--branch B] [--steps s1,s2]"},
	    {"release", "<repo> [--tag latest|vX.Y.Z] [--assets-dir DIR] [--build] [--dry-run]"},
	    {"cancel", "<runId>"},
	    {"hooks", "sync [--url URL] [--dry-run]"},
	    {"serve", "[--host IP] [--port N] [--concurrency N]"},
	};
	for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
		char cb[96];
		hw_etui_paint(&t, HW_ETUI_TONE_FRVR_CYAN, cmds[i][0], cb, sizeof(cb));
		printf("  holywisp ci %s", cb);
		size_t pad = strlen(cmds[i][0]) < 10 ? (10 - strlen(cmds[i][0])) : 1;
		for (size_t p = 0; p < pad; p++) putchar(' ');
		printf("%s\n", cmds[i][1]);
	}
}

static void ci_print_status_tui(int argc, char **argv, const char *public_url, int bwrap_ok, int wh_ok, int api_ok,
                                int active, int queued) {
	hw_etui_theme t;
	hw_etui_theme_init(&t, -1, 0, argc, argv, stdout);
	char l1[256], l2[256], l3[256];
	char b_bwrap[64], b_wh[64], b_api[64];
	hw_etui_badge(&t, bwrap_ok ? "BWRAP OK" : "NO BWRAP", bwrap_ok ? HW_ETUI_TONE_FRVR_EMERALD : HW_ETUI_TONE_FRVR_GOLD,
	              b_bwrap, sizeof(b_bwrap));
	hw_etui_badge(&t, wh_ok ? "WEBHOOK OK" : "NO WEBHOOK", wh_ok ? HW_ETUI_TONE_FRVR_EMERALD : HW_ETUI_TONE_GRAY, b_wh,
	              sizeof(b_wh));
	hw_etui_badge(&t, api_ok ? "AUTH OK" : "NO AUTH", api_ok ? HW_ETUI_TONE_FRVR_EMERALD : HW_ETUI_TONE_GRAY, b_api,
	              sizeof(b_api));
	snprintf(l1, sizeof(l1), "Engine:  c11  |  Endpoint: %s  |  Repos: %zu", public_url ? public_url : "-",
	         g_pinned_repo_count);
	snprintf(l2, sizeof(l2), "Workers: %d active / %d queued", active, queued);
	snprintf(l3, sizeof(l3), "Guards:  %s  %s  %s", b_bwrap, b_wh, b_api);
	const char *lines[3] = {l1, l2, l3};
	hw_etui_render_box(stdout, &t, "holyWisp CI Engine", "native C11", lines, 3, HW_ETUI_TONE_FRVR_CYAN);
}

static void ci_print_repos_tui(int argc, char **argv) {
	hw_etui_theme t;
	hw_etui_theme_init(&t, -1, 0, argc, argv, stdout);
	static const hw_etui_col cols[5] = {
	    {"Repo", HW_ETUI_ALIGN_LEFT, 1, 14, 30},
	    {"Slug", HW_ETUI_ALIGN_LEFT, 2, 8, 18},
	    {"Branch", HW_ETUI_ALIGN_LEFT, 3, 6, 20},
	    {"Path", HW_ETUI_ALIGN_LEFT, 4, 12, 34},
	    {"Present", HW_ETUI_ALIGN_CENTER, 1, 7, 10},
	};
	char cells[32][5][192];
	const char *row_ptrs[32][5];
	const char *const *table_rows[32];
	size_t n = g_pinned_repo_count < 32 ? g_pinned_repo_count : 32;
	for (size_t i = 0; i < n; i++) {
		const hw_ci_repo *r = &g_pinned_repos[i];
		char rpath[4096];
		hw_ci_resolve_repo_path(r, rpath, sizeof(rpath));
		struct stat st;
		int exists = (stat(rpath, &st) == 0 && S_ISDIR(st.st_mode));
		hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_CYAN, r->full_name, cells[i][0], sizeof(cells[i][0]));
		snprintf(cells[i][1], sizeof(cells[i][1]), "%s", r->slug);
		hw_etui_paint(&t, HW_ETUI_TONE_FRVR_VIOLET, r->default_branch, cells[i][2], sizeof(cells[i][2]));
		hw_etui_paint(&t, HW_ETUI_TONE_GRAY, rpath, cells[i][3], sizeof(cells[i][3]));
		hw_etui_badge(&t, exists ? "YES" : "NO", exists ? HW_ETUI_TONE_FRVR_EMERALD : HW_ETUI_TONE_GRAY, cells[i][4],
		              sizeof(cells[i][4]));
		for (size_t c = 0; c < 5; c++) row_ptrs[i][c] = cells[i][c];
		table_rows[i] = row_ptrs[i];
	}
	hw_etui_table tbl = {
	    .out = stdout,
	    .theme = &t,
	    .cols = cols,
	    .n_cols = 5,
	    .rows = table_rows,
	    .n_rows = n,
	    .total_row = NULL,
	    .border_tone = HW_ETUI_TONE_FRVR_VIOLET,
	};
	hw_etui_render_table(&tbl);
}

static void ci_print_targets_tui(int argc, char **argv, const char *json) {
	hw_etui_theme t;
	hw_etui_theme_init(&t, -1, 0, argc, argv, stdout);
	static const char *const tgts[] = {
	    "linux-x64",   "linux-arm64", "windows-x64", "windows-arm64", "macos-x64",
	    "macos-arm64", "ios-arm64",   "android-arm64", "android-x64", "arm64-s22",
	};
	static const hw_etui_col cols[2] = {
	    {"Target", HW_ETUI_ALIGN_LEFT, 1, 14, 24},
	    {"Status", HW_ETUI_ALIGN_LEFT, 1, 10, 14},
	};
	char cells[12][2][128];
	const char *row_ptrs[12][2];
	const char *const *table_rows[12];
	size_t n = sizeof(tgts) / sizeof(tgts[0]);
	for (size_t i = 0; i < n; i++) {
		char key[64];
		size_t tl = strlen(tgts[i]);
		if (tl + 21u > sizeof(key)) continue;
		key[0] = '"';
		memcpy(key + 1, tgts[i], tl);
		memcpy(key + 1 + tl, "\":{\"available\":true", 20);
		int ok = (json && strstr(json, key) != NULL);
		hw_etui_paint_bold(&t, HW_ETUI_TONE_FRVR_CYAN, tgts[i], cells[i][0], sizeof(cells[i][0]));
		hw_etui_badge(&t, ok ? "READY" : "MISSING", ok ? HW_ETUI_TONE_FRVR_EMERALD : HW_ETUI_TONE_FRVR_CRIMSON,
		              cells[i][1], sizeof(cells[i][1]));
		row_ptrs[i][0] = cells[i][0];
		row_ptrs[i][1] = cells[i][1];
		table_rows[i] = row_ptrs[i];
	}
	hw_etui_table tbl = {
	    .out = stdout,
	    .theme = &t,
	    .cols = cols,
	    .n_cols = 2,
	    .rows = table_rows,
	    .n_rows = n,
	    .total_row = NULL,
	    .border_tone = HW_ETUI_TONE_FRVR_VIOLET,
	};
	hw_etui_render_table(&tbl);
}

int hw_ci_dispatch(int argc, char **argv) {
	if (argc < 2 || strcmp(argv[1], "ci") != 0) return -1;
	// Bare `holywisp ci` routes to `pm ci` only when a package-lock.json is present in cwd.
	if (argc == 2) {
		if (access("package-lock.json", F_OK) == 0) return -1;
		ci_secrets sec0;
		load_secrets(&sec0);
		if (isatty(STDOUT_FILENO)) {
			ci_print_status_tui(argc, argv, sec0.public_url, probe_bwrap(), strlen(sec0.webhook_secret) >= 16,
			                    strlen(sec0.api_token) >= 16, 0, 0);
			putchar('\n');
			ci_print_help(argc, argv);
			return 0;
		}
		char sbuf[4096];
		hw_ci_status_json(sec0.public_url, probe_bwrap(), strlen(sec0.webhook_secret) >= 16,
		                  strlen(sec0.api_token) >= 16, 0, 0, sbuf, sizeof(sbuf));
		fputs(sbuf, stdout);
		return 0;
	}
	const char *sub = argv[2];
	static const char *const known[] = {"serve", "status",  "repos",   "targets", "runs",  "latest", "watch",
	                                    "logs",  "trigger", "release", "cancel",  "hooks", "help",   "--help"};
	int is_ci = 0;
	for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
		if (strcmp(sub, known[i]) == 0) {
			is_ci = 1;
			break;
		}
	}
	if (!is_ci) return -1;

	ci_secrets sec;
	load_secrets(&sec);
	char buf[65536];
	int human_tty = (isatty(STDOUT_FILENO) && !ci_wants_json(argc, argv));

	if (strcmp(sub, "help") == 0 || strcmp(sub, "--help") == 0) {
		ci_print_help(argc, argv);
		return 0;
	}
	if (strcmp(sub, "status") == 0) {
		char live_url[256];
		snprintf(live_url, sizeof(live_url), "http://127.0.0.1:%d/api/status", HW_CI_DEFAULT_PORT);
		const char *sargv[] = {"curl", "-sS", "-f", "-m", "3", "-H", "Host: ci.eli.gift", live_url, NULL};
		const char *envp[] = {"PATH=/usr/local/bin:/usr/bin:/bin", NULL};
		int got_live = (run_exec_capture(NULL, sargv, envp, 0, buf, sizeof(buf), NULL) == 0 &&
		                strstr(buf, "\"service\":\"holywisp-ci\"") != NULL);
		if (!got_live && sec.public_url[0]) {
			char pub_url[320];
			snprintf(pub_url, sizeof(pub_url), "%s/api/status", sec.public_url);
			const char *pargv[] = {"curl", "-sS", "-f", "-m", "5", pub_url, NULL};
			buf[0] = '\0';
			got_live = (run_exec_capture(NULL, pargv, envp, 0, buf, sizeof(buf), NULL) == 0 &&
			            strstr(buf, "\"service\":\"holywisp-ci\"") != NULL);
		}
		if (got_live) {
			if (!human_tty) {
				fputs(buf, stdout);
				if (buf[0] && buf[strlen(buf) - 1] != '\n') fputc('\n', stdout);
				return 0;
			}
			int bwrap_ok = (strstr(buf, "\"bwrapAvailable\":true") != NULL);
			int wh_ok = (strstr(buf, "\"webhookConfigured\":true") != NULL);
			int api_ok = (strstr(buf, "\"apiAuthConfigured\":true") != NULL);
			int act = 0, qd = 0;
			const char *ap = strstr(buf, "\"active\":");
			if (ap) act = atoi(ap + 9);
			const char *qp = strstr(buf, "\"queued\":");
			if (qp) qd = atoi(qp + 9);
			ci_print_status_tui(argc, argv, sec.public_url, bwrap_ok, wh_ok, api_ok, act, qd);
			return 0;
		}
		if (human_tty) {
			ci_print_status_tui(argc, argv, sec.public_url, probe_bwrap(), strlen(sec.webhook_secret) >= 16,
			                    strlen(sec.api_token) >= 16, 0, 0);
			return 0;
		}
		hw_ci_status_json(sec.public_url, probe_bwrap(), strlen(sec.webhook_secret) >= 16, strlen(sec.api_token) >= 16,
		                  0, 0, buf, sizeof(buf));
		fputs(buf, stdout);
		return 0;
	}
	if (strcmp(sub, "repos") == 0) {
		if (human_tty) {
			ci_print_repos_tui(argc, argv);
			return 0;
		}
		hw_ci_repos_json(buf, sizeof(buf));
		fputs(buf, stdout);
		return 0;
	}
	if (strcmp(sub, "targets") == 0) {
		hw_ci_targets_json(buf, sizeof(buf));
		if (human_tty) {
			ci_print_targets_tui(argc, argv, buf);
			return 0;
		}
		fputs(buf, stdout);
		return 0;
	}
	if (strcmp(sub, "runs") == 0) {
		DIR *d = opendir(HW_CI_DEFAULT_RUNS_DIR);
		if (!d && sec.public_url[0]) {
			char pub_url[320];
			snprintf(pub_url, sizeof(pub_url), "%s/api/runs", sec.public_url);
			const char *rargv[] = {"curl", "-sS", "-f", "-m", "5", pub_url, NULL};
			const char *envp[] = {"PATH=/usr/local/bin:/usr/bin:/bin", NULL};
			buf[0] = '\0';
			if (run_exec_capture(NULL, rargv, envp, 0, buf, sizeof(buf), NULL) == 0 &&
			    strstr(buf, "\"runs\":[") != NULL) {
				fputs(buf, stdout);
				if (buf[0] && buf[strlen(buf) - 1] != '\n') fputc('\n', stdout);
				return 0;
			}
		}
		if (!d) {
			if (human_tty) {
				hw_etui_theme t;
				hw_etui_theme_init(&t, -1, 0, argc, argv, stdout);
				const char *lines[1] = {"No CI runs recorded yet."};
				hw_etui_render_box(stdout, &t, "holyWisp CI Runs", "0 runs", lines, 1, HW_ETUI_TONE_FRVR_VIOLET);
				return 0;
			}
			puts("{\"ok\":true,\"runs\":[]}");
			return 0;
		}
		printf("{\"ok\":true,\"runs\":[");
		struct dirent *de;
		int first = 1;
		while ((de = readdir(d)) != NULL) {
			size_t len = strlen(de->d_name);
			if (len > 5 && strcmp(de->d_name + len - 5, ".json") == 0) {
				char fp[512];
				snprintf(fp, sizeof(fp), "%s/%s", HW_CI_DEFAULT_RUNS_DIR, de->d_name);
				FILE *f = fopen(fp, "r");
				if (f) {
					size_t rn = fread(buf, 1, sizeof(buf) - 1, f);
					buf[rn] = '\0';
					fclose(f);
					printf("%s%s", first ? "" : ",", buf);
					first = 0;
				}
			}
		}
		closedir(d);
		puts("]}");
		return 0;
	}
	if (strcmp(sub, "logs") == 0 && argc >= 4) {
		char fp[512];
		snprintf(fp, sizeof(fp), "%s/%s.log", HW_CI_DEFAULT_RUNS_DIR, argv[3]);
		FILE *f = fopen(fp, "r");
		if (!f) {
			fprintf(stderr, "holywisp ci: no logs for run '%s'\n", argv[3]);
			return 1;
		}
		size_t rn;
		while ((rn = fread(buf, 1, sizeof(buf), f)) > 0) fwrite(buf, 1, rn, stdout);
		fclose(f);
		return 0;
	}
	if (strcmp(sub, "latest") == 0 && argc >= 4) {
		const hw_ci_repo *repo = hw_ci_find_repo(argv[3]);
		const char *want_slug = repo ? repo->slug : argv[3];
		const char *want_full = repo ? repo->full_name : argv[3];
		DIR *d = opendir(HW_CI_DEFAULT_RUNS_DIR);
		if (!d) {
			puts("{\"ok\":false,\"error\":\"no runs directory\"}");
			return 1;
		}
		time_t best_mt = 0;
		char best_path[512] = "";
		char best_id[128] = "";
		struct dirent *de;
		while ((de = readdir(d)) != NULL) {
			size_t len = strlen(de->d_name);
			if (len <= 5 || strcmp(de->d_name + len - 5, ".json") != 0) continue;
			char fp[512];
			snprintf(fp, sizeof(fp), "%s/%s", HW_CI_DEFAULT_RUNS_DIR, de->d_name);
			struct stat st;
			if (stat(fp, &st) != 0) continue;
			FILE *f = fopen(fp, "r");
			if (!f) continue;
			size_t rn = fread(buf, 1, sizeof(buf) - 1, f);
			buf[rn] = '\0';
			fclose(f);
			char rslug[64] = "", rrepo[128] = "";
			(void)hw_ci_json_get_str(buf, "slug", rslug, sizeof(rslug));
			(void)hw_ci_json_get_str(buf, "repo", rrepo, sizeof(rrepo));
			if (strcasecmp(rslug, want_slug) != 0 && strcasecmp(rrepo, want_full) != 0) continue;
			if (st.st_mtime >= best_mt) {
				best_mt = st.st_mtime;
				snprintf(best_path, sizeof(best_path), "%s", fp);
				size_t idl = len - 5;
				if (idl >= sizeof(best_id)) idl = sizeof(best_id) - 1;
				memcpy(best_id, de->d_name, idl);
				best_id[idl] = '\0';
			}
		}
		closedir(d);
		if (!best_path[0]) {
			printf("{\"ok\":false,\"error\":\"no runs found for '%s'\"}\n", argv[3]);
			return 1;
		}
		FILE *f = fopen(best_path, "r");
		size_t rn = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
		buf[rn] = '\0';
		if (f) fclose(f);
		while (rn > 0 && (buf[rn - 1] == '\n' || buf[rn - 1] == '\r')) buf[--rn] = '\0';
		char lp[512], lraw[4096] = "", lesc[8192] = "";
		snprintf(lp, sizeof(lp), "%s/%s.log", HW_CI_DEFAULT_RUNS_DIR, best_id);
		FILE *lf = fopen(lp, "r");
		if (lf) {
			fseek(lf, 0, SEEK_END);
			long fsz = ftell(lf);
			long start = fsz > 3800 ? fsz - 3800 : 0;
			fseek(lf, start, SEEK_SET);
			size_t ln = fread(lraw, 1, sizeof(lraw) - 1, lf);
			lraw[ln] = '\0';
			fclose(lf);
		}
		json_escape(lraw, lesc, sizeof(lesc));
		char rstate[32] = "";
		(void)hw_ci_json_get_str(buf, "state", rstate, sizeof(rstate));
		printf("{\"ok\":%s,\"run\":%s,\"logsTail\":\"%s\"}\n", strcmp(rstate, "success") == 0 ? "true" : "false", buf,
		       lesc);
		return strcmp(rstate, "success") == 0 ? 0 : 1;
	}
	if (strcmp(sub, "watch") == 0 && argc >= 4) {
		const char *rid = argv[3];
		int timeout_s = 300;
		for (int i = 4; i < argc; i++) {
			if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) timeout_s = atoi(argv[++i]);
		}
		char fp[512], lp[512];
		snprintf(fp, sizeof(fp), "%s/%s.json", HW_CI_DEFAULT_RUNS_DIR, rid);
		snprintf(lp, sizeof(lp), "%s/%s.log", HW_CI_DEFAULT_RUNS_DIR, rid);
		time_t deadline = time(NULL) + (timeout_s > 0 ? timeout_s : 300);
		char rstate[32] = "";
		for (;;) {
			FILE *f = fopen(fp, "r");
			if (f) {
				size_t rn = fread(buf, 1, sizeof(buf) - 1, f);
				buf[rn] = '\0';
				fclose(f);
				while (rn > 0 && (buf[rn - 1] == '\n' || buf[rn - 1] == '\r')) buf[--rn] = '\0';
				rstate[0] = '\0';
				(void)hw_ci_json_get_str(buf, "state", rstate, sizeof(rstate));
				if (strcmp(rstate, "success") == 0 || strcmp(rstate, "failure") == 0 ||
				    strcmp(rstate, "cancelled") == 0 || strcmp(rstate, "superseded") == 0) {
					char lraw[4096] = "", lesc[8192] = "";
					FILE *lf = fopen(lp, "r");
					if (lf) {
						fseek(lf, 0, SEEK_END);
						long fsz = ftell(lf);
						long start = fsz > 3800 ? fsz - 3800 : 0;
						fseek(lf, start, SEEK_SET);
						size_t ln = fread(lraw, 1, sizeof(lraw) - 1, lf);
						lraw[ln] = '\0';
						fclose(lf);
					}
					json_escape(lraw, lesc, sizeof(lesc));
					int ok = (strcmp(rstate, "success") == 0);
					printf("{\"ok\":%s,\"run\":%s,\"logsTail\":\"%s\"}\n", ok ? "true" : "false", buf, lesc);
					return ok ? 0 : 1;
				}
			}
			if (time(NULL) >= deadline) {
				printf("{\"ok\":false,\"error\":\"timeout waiting for run '%s'\",\"state\":\"%s\"}\n", rid, rstate);
				return 1;
			}
			usleep(250000);
		}
	}
	if (strcmp(sub, "serve") == 0) {
		const char *host = HW_CI_DEFAULT_HOST;
		int port = HW_CI_DEFAULT_PORT;
		int conc = 2;
		const char *ui_dir = NULL;
		for (int i = 3; i < argc; i++) {
			if (strcmp(argv[i], "--host") == 0 && i + 1 < argc)
				host = argv[++i];
			else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc)
				port = atoi(argv[++i]);
			else if (strcmp(argv[i], "--concurrency") == 0 && i + 1 < argc)
				conc = atoi(argv[++i]);
			else if (strcmp(argv[i], "--ui-dir") == 0 && i + 1 < argc)
				ui_dir = argv[++i];
		}
		return ci_serve(host, port, conc, ui_dir);
	}
	if (strcmp(sub, "hooks") == 0) {
		char wurl[512];
		snprintf(wurl, sizeof(wurl), "%s/webhook/github", sec.public_url);
		int dry = 0;
		for (int i = 3; i < argc; i++) {
			if (strcmp(argv[i], "--url") == 0 && i + 1 < argc)
				snprintf(wurl, sizeof(wurl), "%s", argv[++i]);
			else if (strcmp(argv[i], "--dry-run") == 0)
				dry = 1;
		}
		return ci_hooks_sync(wurl, sec.webhook_secret, dry);
	}
	if (strcmp(sub, "trigger") == 0 && argc >= 4) {
		const char *repo = argv[3];
		const char *branch = "";
		const char *sha = "";
		const char *steps = "";
		for (int i = 4; i < argc; i++) {
			if (strcmp(argv[i], "--branch") == 0 && i + 1 < argc)
				branch = argv[++i];
			else if (strcmp(argv[i], "--sha") == 0 && i + 1 < argc)
				sha = argv[++i];
			else if (strcmp(argv[i], "--steps") == 0 && i + 1 < argc)
				steps = argv[++i];
		}
		char url[512], auth_hdr[320], payload[768];
		snprintf(url, sizeof(url), "%s/api/trigger", sec.public_url);
		snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", sec.api_token);
		snprintf(payload, sizeof(payload), "{\"repo\":\"%s\",\"branch\":\"%s\",\"sha\":\"%s\",\"steps\":\"%s\"}", repo,
		         branch, sha, steps);
		const char *cargv[] = {"curl", "-sS",   "-m",     "15", "-X",
		                       "POST", "-H",    auth_hdr, "-H", "Content-Type: application/json",
		                       "-d",   payload, url,      NULL};
		const char *envp[] = {"PATH=/usr/local/bin:/usr/bin:/bin", NULL};
		buf[0] = '\0';
		int rc = run_exec_capture(NULL, cargv, envp, 0, buf, sizeof(buf), NULL);
		if (buf[0]) {
			fputs(buf, stdout);
			if (buf[strlen(buf) - 1] != '\n') fputc('\n', stdout);
		}
		return rc == 0 ? 0 : 1;
	}
	if (strcmp(sub, "release") == 0 && argc >= 4) {
		const hw_ci_repo *repo = hw_ci_find_repo(argv[3]);
		if (!repo) {
			printf("{\"ok\":false,\"error\":\"unknown pinned repo '%s'\"}\n", argv[3]);
			return 1;
		}
		const char *tag = "latest";
		const char *assets_dir = "";
		const char *title = "";
		const char *notes = "";
		const char *sha = "";
		const char *approval_tok = "";
		int do_build = 0;
		int dry_run = 0;
		for (int i = 4; i < argc; i++) {
			if (strcmp(argv[i], "--tag") == 0 && i + 1 < argc)
				tag = argv[++i];
			else if (strcmp(argv[i], "--assets-dir") == 0 && i + 1 < argc)
				assets_dir = argv[++i];
			else if (strcmp(argv[i], "--title") == 0 && i + 1 < argc)
				title = argv[++i];
			else if (strcmp(argv[i], "--notes") == 0 && i + 1 < argc)
				notes = argv[++i];
			else if (strcmp(argv[i], "--sha") == 0 && i + 1 < argc)
				sha = argv[++i];
			else if (strcmp(argv[i], "--approval-token") == 0 && i + 1 < argc)
				approval_tok = argv[++i];
			else if (strcmp(argv[i], "--build") == 0)
				do_build = 1;
			else if (strcmp(argv[i], "--dry-run") == 0)
				dry_run = 1;
		}
		char repo_dir[4096];
		hw_ci_resolve_repo_path(repo, repo_dir, sizeof(repo_dir));
		char cfg_path[4128];
		snprintf(cfg_path, sizeof(cfg_path), "%s/.holywisp-ci.json", repo_dir);
		hw_ci_runner_cfg rcfg;
		size_t cfg_len = 0;
		char *cfg_json = read_file_alloc(cfg_path, 65536, &cfg_len);
		hw_ci_parse_runner_config(cfg_json, &rcfg);
		free(cfg_json);
		if (rcfg.approval_required && !hw_ci_check_approval(sec.approval_token, approval_tok)) {
			printf("{\"ok\":false,\"error\":\"release for %s requires a matching --approval-token\"}\n",
			       repo->full_name);
			return 1;
		}
		if (strcmp(tag, "latest") == 0 && rcfg.release_tag[0]) tag = rcfg.release_tag;
		char resolved_sha[64] = "";
		if (sha[0]) {
			snprintf(resolved_sha, sizeof(resolved_sha), "%s", sha);
		} else {
			char gcmd[4224];
			snprintf(gcmd, sizeof(gcmd), "git -C '%s' rev-parse HEAD 2>/dev/null", repo_dir);
			FILE *gp = popen(gcmd, "r");
			if (gp) {
				if (fgets(resolved_sha, sizeof(resolved_sha), gp)) {
					size_t l = strlen(resolved_sha);
					while (l > 0 && (resolved_sha[l - 1] == '\n' || resolved_sha[l - 1] == '\r'))
						resolved_sha[--l] = '\0';
				}
				pclose(gp);
			}
		}
		if (do_build) {
			const char *rel_cmd = hw_ci_runner_cfg_get_cmd(&rcfg, "release");
			if (!rel_cmd) {
				printf("{\"ok\":false,\"error\":\"no \\\"release\\\" command in %s/.holywisp-ci.json\"}\n", repo_dir);
				return 1;
			}
			char log_buf[32768] = "";
			const char *bargv[] = {"sh", "-c", rel_cmd, NULL};
			const char *rhome = getenv("HOME");
			if (!rhome || !rhome[0]) rhome = "/home/dev";
			char rpath_env[512], rhome_env[512];
			snprintf(rpath_env, sizeof(rpath_env), "PATH=%s/.local/bin:/usr/local/bin:/usr/bin:/bin", rhome);
			snprintf(rhome_env, sizeof(rhome_env), "HOME=%s", rhome);
			const char *benv[] = {rpath_env, rhome_env, NULL};
			int brc = run_exec_capture(repo_dir, bargv, benv, 0, log_buf, sizeof(log_buf), NULL);
			if (brc != 0) {
				char esc_log[65536] = "";
				hw_ci_redact_secrets(log_buf, sec.gh_token, sec.api_token);
				json_escape(log_buf, esc_log, sizeof(esc_log));
				printf("{\"ok\":false,\"error\":\"release command failed\",\"exitCode\":%d,\"log\":\"%s\"}\n", brc,
				       esc_log);
				return 1;
			}
		}
		int prerelease = (strcmp(tag, "latest") == 0 || strstr(tag, "latest") != NULL ||
		                  strstr(tag, "nightly") != NULL);
		char auto_title[256], auto_notes[1024];
		if (!title[0]) {
			snprintf(auto_title, sizeof(auto_title), "%s (holywisp-ci, %.12s)", tag,
			         resolved_sha[0] ? resolved_sha : "head");
			title = auto_title;
		}
		if (!notes[0]) {
			snprintf(auto_notes, sizeof(auto_notes),
			         "%s release `%s` built by holywisp-ci (C11) from %s.\n\n"
			         "<!-- hw-build commit=%s tag=%s engine=c11 -->\n",
			         repo->full_name, tag, resolved_sha[0] ? resolved_sha : "unknown",
			         resolved_sha[0] ? resolved_sha : "unknown", tag);
			notes = auto_notes;
		}
		char err_buf[512] = "";
		int rc = hw_ci_release_github(repo->full_name, tag, resolved_sha, title, notes, assets_dir, prerelease, dry_run,
		                              sec.gh_token, err_buf, sizeof(err_buf));
		if (rc != 0) {
			char esc_err[1024] = "";
			hw_ci_redact_secrets(err_buf, sec.gh_token, sec.api_token);
			json_escape(err_buf, esc_err, sizeof(esc_err));
			printf("{\"ok\":false,\"repo\":\"%s\",\"tag\":\"%s\",\"error\":\"%s\"}\n", repo->full_name, tag, esc_err);
			return 1;
		}
		printf("{\"ok\":true,\"repo\":\"%s\",\"tag\":\"%s\",\"sha\":\"%s\",\"assetsDir\":\"%s\",\"dryRun\":%s}\n",
		       repo->full_name, tag, resolved_sha, assets_dir, dry_run ? "true" : "false");
		return 0;
	}
	if (strcmp(sub, "cancel") == 0 && argc >= 4) {
		const char *rid = argv[3];
		if (!rid[0] || strstr(rid, "..") != NULL || strchr(rid, '/') != NULL) {
			fprintf(stderr, "holywisp ci: invalid run id '%s'\n", rid);
			return 1;
		}
		char url[512], auth_hdr[320];
		snprintf(url, sizeof(url), "%s/api/cancel/%s", sec.public_url, rid);
		snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", sec.api_token);
		const char *cargv[] = {"curl", "-sS", "-m", "15", "-X", "POST", "-H", auth_hdr, url, NULL};
		const char *envp[] = {"PATH=/usr/local/bin:/usr/bin:/bin", NULL};
		return run_exec_capture(NULL, cargv, envp, 0, NULL, 0, NULL) == 0 ? 0 : 1;
	}
	fprintf(stderr, "holywisp ci: missing argument for '%s'\n", sub);
	return 1;
}
