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

#include "holywisp/sha256.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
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
    {"Fracital/abstractv2", "abstractv2", "/home/dev/src/abstractv2", "main", "typecheck,build,test", 0},
    {"Fracital/FlyingGorilla", "fg", "/home/dev/src/FlyingGorilla", "v3.10.0-anticheat", "build,test", 0},
    {"rebel10n/KrunkNative", "krunk", "/home/dev/src/KrunkNative", "main", "lint,build,test", 0},
    {"Fracital/infra", "infra", "/home/dev/src/infra", "main", "format,prose", 0},
    {"Fracital/wisp.baby", "wispbaby", "/home/dev/src/wisp.baby", "main", "test", 0},
    {"Fracital/PoppyTroppy", "poppytroppy", "/home/dev/src/poppytroppy", "main", "build,test", 0},
};
static const size_t g_pinned_repo_count = sizeof(g_pinned_repos) / sizeof(g_pinned_repos[0]);

static int g_bwrap_cached = -1;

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
	for (size_t i = 0; i < g_pinned_repo_count; i++) {
		if (strcasecmp(g_pinned_repos[i].full_name, name_or_slug) == 0 ||
		    strcasecmp(g_pinned_repos[i].slug, name_or_slug) == 0) {
			return &g_pinned_repos[i];
		}
	}
	return NULL;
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
	char pat[128];
	snprintf(pat, sizeof(pat), "\"%s\"", key);
	const char *p = json;
	while ((p = strstr(p, pat)) != NULL) {
		const char *q = p + strlen(pat);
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

static int find_in_path(const char *name, char *out, size_t cap) {
	const char *path_env = getenv("PATH");
	if (!path_env) path_env = "/usr/local/bin:/usr/bin:/bin";
	const char *p = path_env;
	while (*p) {
		const char *colon = strchr(p, ':');
		size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
		if (dlen > 0 && dlen + strlen(name) + 2 < cap) {
			char cand[512];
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
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s", dir);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	(void)mkdir(tmp, 0755);
}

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

int hw_ci_targets_json(char *out, size_t cap) {
	char ccache[256] = "", wine[256] = "", mingw[256] = "";
	char aarch64_gcc[256] = "", qemu[256] = "", zig[256] = "", osxcross[256] = "";
	int has_ccache = find_in_path("ccache", ccache, sizeof(ccache));
	int has_wine = find_in_path("wine", wine, sizeof(wine)) || find_in_path("wine64", wine, sizeof(wine));
	int has_mingw = find_in_path("x86_64-w64-mingw32-gcc", mingw, sizeof(mingw));
	int has_arm = find_in_path("aarch64-linux-gnu-gcc", aarch64_gcc, sizeof(aarch64_gcc));
	int has_qemu = find_in_path("qemu-aarch64-static", qemu, sizeof(qemu)) ||
	               find_in_path("qemu-aarch64", qemu, sizeof(qemu));
	int has_zig = find_in_path("zig", zig, sizeof(zig));
	int has_osx = find_in_path("o64-clang", osxcross, sizeof(osxcross)) ||
	              find_in_path("x86_64-apple-darwin-clang", osxcross, sizeof(osxcross));
	const char *home = getenv("HOME");
	char dmg_path[512] = "";
	struct stat dmg_st;
	int dmg_ok = 0;
	if (home && home[0]) {
		snprintf(dmg_path, sizeof(dmg_path), "%s/macos-26.6.2-full.dmg", home);
		dmg_ok = (stat(dmg_path, &dmg_st) == 0);
	}
	int xnu_ok = file_exists("/home/dev/src/xnu-metal-unkernel");
	int bwrap_ok = probe_bwrap();

	return snprintf(
	    out, cap,
	    "{\"ok\":true,\"targets\":{"
	    "\"linux-x64\":{\"available\":true,\"native\":true,\"sandbox\":%s,\"ccache\":%s%s%s},"
	    "\"windows-x64\":{\"available\":%s,\"mingw\":%s%s%s,\"wine\":%s%s%s,\"isolatedPrefixTemplate\":\"/tmp/holywisp-ci/wine/<runId>\"},"
	    "\"linux-arm64\":{\"available\":%s,\"gcc\":%s%s%s,\"zig\":%s%s%s,\"qemu\":%s%s%s},"
	    "\"macos-x64\":{\"available\":%s,\"osxcross\":%s%s%s,\"zig\":%s%s%s,\"dmgStaged\":%s,\"dmgBytes\":%lld,\"xnuMetalAvailable\":%s},"
	    "\"macos-arm64\":{\"available\":%s,\"osxcross\":%s%s%s,\"zig\":%s%s%s,\"dmgStaged\":%s,\"xnuMetalAvailable\":%s}"
	    "}}\n",
	    bwrap_ok ? "true" : "false", has_ccache ? "\"" : "", has_ccache ? ccache : "null", has_ccache ? "\"" : "",
	    (has_mingw || has_wine) ? "true" : "false", has_mingw ? "\"" : "", has_mingw ? mingw : "null",
	    has_mingw ? "\"" : "", has_wine ? "\"" : "", has_wine ? wine : "null", has_wine ? "\"" : "",
	    (has_arm || has_zig) ? "true" : "false", has_arm ? "\"" : "", has_arm ? aarch64_gcc : "null",
	    has_arm ? "\"" : "", has_zig ? "\"" : "", has_zig ? zig : "null", has_zig ? "\"" : "", has_qemu ? "\"" : "",
	    has_qemu ? qemu : "null", has_qemu ? "\"" : "", (has_osx || has_zig) ? "true" : "false", has_osx ? "\"" : "",
	    has_osx ? osxcross : "null", has_osx ? "\"" : "", has_zig ? "\"" : "", has_zig ? zig : "null",
	    has_zig ? "\"" : "", dmg_ok ? "true" : "false", dmg_ok ? (long long)dmg_st.st_size : 0LL,
	    xnu_ok ? "true" : "false", (has_osx || has_zig) ? "true" : "false", has_osx ? "\"" : "",
	    has_osx ? osxcross : "null", has_osx ? "\"" : "", has_zig ? "\"" : "", has_zig ? zig : "null",
	    has_zig ? "\"" : "", dmg_ok ? "true" : "false", xnu_ok ? "true" : "false");
}

int hw_ci_repos_json(char *out, size_t cap) {
	size_t o = 0;
	o += (size_t)snprintf(out + o, cap - o, "{\"ok\":true,\"repos\":[");
	for (size_t i = 0; i < g_pinned_repo_count && o + 256 < cap; i++) {
		const hw_ci_repo *r = &g_pinned_repos[i];
		o += (size_t)snprintf(
		    out + o, cap - o,
		    "%s{\"fullName\":\"%s\",\"slug\":\"%s\",\"repoPath\":\"%s\",\"exists\":%s,\"defaultBranch\":\"%s\",\"steps\":\"%s\",\"autoShip\":%s}",
		    i ? "," : "", r->full_name, r->slug, r->repo_path, file_exists(r->repo_path) ? "true" : "false",
		    r->default_branch, r->default_steps, r->auto_ship ? "true" : "false");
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
} ci_secrets;

static void load_secrets(ci_secrets *s) {
	memset(s, 0, sizeof(*s));
	snprintf(s->public_url, sizeof(s->public_url), "%s", HW_CI_DEFAULT_PUBLIC_URL);
	const char *home = getenv("HOME");
	if (home && home[0]) {
		char path[512];
		snprintf(path, sizeof(path), "%s/.config/holywisp-ci/secrets.env", home);
		FILE *f = fopen(path, "r");
		if (f) {
			char line[512];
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
			}
			fclose(f);
		}
	}
	const char *eu = getenv("HW_CI_PUBLIC_URL");
	const char *ew = getenv("HW_CI_WEBHOOK_SECRET");
	const char *ea = getenv("HW_CI_API_TOKEN");
	if (eu && eu[0]) snprintf(s->public_url, sizeof(s->public_url), "%s", eu);
	if (ew && ew[0]) snprintf(s->webhook_secret, sizeof(s->webhook_secret), "%s", ew);
	if (ea && ea[0]) snprintf(s->api_token, sizeof(s->api_token), "%s", ea);
}

// --- Scrubbed exec runner ---

typedef struct {
	const char *src;
	const char *dst;
} ci_ro_bind;

static int run_exec_capture_binds(const char *cwd, const char *const argv[], const char *const envp[], int use_bwrap,
                                  const ci_ro_bind *ro_binds, size_t n_ro_binds, char *log_buf, size_t log_cap,
                                  long *dur_ms_out) {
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
		close(pfd[0]);
		dup2(pfd[1], STDOUT_FILENO);
		dup2(pfd[1], STDERR_FILENO);
		close(pfd[1]);
		if (cwd && chdir(cwd) != 0) _exit(126);

		if (use_bwrap) {
			const char *home = getenv("HOME");
			char ssh_d[512] = "", gh_d[512] = "", ci_d[512] = "", gpg_d[512] = "";
			const char *bargv[160];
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
			for (size_t i = 0; i < n_ro_binds && i < 4 && bi + 3 < 140; i++) {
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
			for (int i = 0; argv[i] && bi < 158; i++) bargv[bi++] = argv[i];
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

	close(pfd[1]);
	size_t used = 0;
	if (log_buf && log_cap > 0) {
		while (used + 1 < log_cap) {
			ssize_t r = read(pfd[0], log_buf + used, log_cap - 1 - used);
			if (r <= 0) break;
			used += (size_t)r;
		}
		log_buf[used] = '\0';
	} else {
		char drain[1024];
		while (read(pfd[0], drain, sizeof(drain)) > 0) {
		}
	}
	close(pfd[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	if (dur_ms_out) {
		*dur_ms_out = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
	}
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int run_exec_capture(const char *cwd, const char *const argv[], const char *const envp[], int use_bwrap,
                            char *log_buf, size_t log_cap, long *dur_ms_out) {
	return run_exec_capture_binds(cwd, argv, envp, use_bwrap, NULL, 0, log_buf, log_cap, dur_ms_out);
}

static void build_scrubbed_env(const char *env_store[], size_t max_entries, char backing[][512]) {
	static const char *const keep[] = {"HOME", "USER", "LANG", "LC_ALL", "TERM"};
	size_t n = 0;
	const char *cur_path = getenv("PATH");
	snprintf(backing[n], 512, "PATH=/home/dev/.cargo/bin:/home/dev/.local/opt/node/bin:/home/dev/.local/bin:%s",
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
	snprintf(backing[n], 512, "CARGO_HOME=%s", (ch && ch[0]) ? ch : "/home/dev/.cargo");
	env_store[n] = backing[n];
	n++;
	const char *rh = getenv("RUSTUP_HOME");
	snprintf(backing[n], 512, "RUSTUP_HOME=%s", (rh && rh[0]) ? rh : "/home/dev/.rustup");
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "CCACHE_DIR=/home/dev/.cache/ccache");
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "CCACHE_BASEDIR=/tmp/holywisp-ci/work");
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "CCACHE_NOHASHDIR=1");
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "npm_config_cache=/tmp/.npm-cache");
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "CI=true");
	env_store[n] = backing[n];
	n++;
	snprintf(backing[n], 512, "HOLYWISP_CI=1");
	env_store[n] = backing[n];
	n++;
	env_store[n] = NULL;
}

// --- Run state store & background worker ---

#define MAX_CI_RUNS    128
#define MAX_CI_STEPS   16
#define MAX_CI_TARGETS 8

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
	char state[32]; // queued, running, success, failure, cancelled, superseded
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
} ci_run;

typedef struct {
	pthread_mutex_t mu;
	pthread_cond_t cv;
	ci_run runs[MAX_CI_RUNS];
	int count;
	int active;
	int queued;
	int stop;
	int bwrap_ok;
	char ui_dir[512];
	ci_secrets secrets;
} ci_server_state;

static ci_server_state g_ci;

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

static void persist_run_files(const ci_run *r, const char *log_text) {
	mkdir_p(HW_CI_DEFAULT_RUNS_DIR);
	char jp[512], lp[512];
	snprintf(jp, sizeof(jp), "%s/%s.json", HW_CI_DEFAULT_RUNS_DIR, r->id);
	snprintf(lp, sizeof(lp), "%s/%s.log", HW_CI_DEFAULT_RUNS_DIR, r->id);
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
	FILE *jf = fopen(jp, "w");
	if (jf) {
		fprintf(jf,
		        "{\"id\":\"%s\",\"repo\":\"%s\",\"slug\":\"%s\",\"branch\":\"%s\",\"sha\":\"%s\","
		        "\"event\":\"%s\",\"state\":\"%s\",\"status\":\"%s\",\"conclusion\":%s,"
		        "\"sandboxed\":%s,\"durationMs\":%ld,\"worktreeSetupMs\":%ld,\"bwrapSetupMs\":%ld,"
		        "\"depInstallMs\":%ld,\"createdAt\":%lld,\"startedAt\":%lld,\"finishedAt\":%lld,"
		        "\"error\":\"%s\",\"url\":\"%s/runs/%s\",\"targetUrl\":\"%s/runs/%s\",\"steps\":[",
		        r->id, r->repo, r->slug, r->branch, r->sha, r->event, r->state, status_str, concl_json,
		        r->sandboxed ? "true" : "false", r->duration_ms, r->worktree_setup_ms, r->bwrap_setup_ms,
		        r->dep_install_ms, r->created_at, r->started_at ? r->started_at : r->created_at, r->finished_at, e_err,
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
	}
	if (log_text) {
		FILE *lf = fopen(lp, "a");
		if (lf) {
			fputs(log_text, lf);
			fclose(lf);
		}
	}
}

static void report_gh_status(const ci_run *r, const char *state, const char *desc) {
	if (!r->sha[0] || strlen(r->sha) != 40) return;
	char tok[256] = "";
	FILE *tp = popen("gh auth token 2>/dev/null", "r");
	if (!tp) return;
	if (fgets(tok, sizeof(tok), tp)) {
		size_t tl = strlen(tok);
		while (tl > 0 && (tok[tl - 1] == '\n' || tok[tl - 1] == '\r')) tok[--tl] = '\0';
	}
	pclose(tp);
	if (!tok[0]) return;
	char url[512], auth_hdr[320], payload[512];
	snprintf(url, sizeof(url), "https://api.github.com/repos/%s/statuses/%s", r->repo, r->sha);
	snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", tok);
	snprintf(payload, sizeof(payload),
	         "{\"state\":\"%s\",\"context\":\"holywisp-ci\",\"description\":\"%s\",\"target_url\":\"%s/runs/%s\"}",
	         state, desc, g_ci.secrets.public_url, r->id);
	pid_t pid = fork();
	if (pid == 0) {
		int dn = open("/dev/null", O_WRONLY);
		if (dn >= 0) {
			dup2(dn, STDOUT_FILENO);
			dup2(dn, STDERR_FILENO);
			close(dn);
		}
		const char *argv[] = {"curl", "-sS",
		                      "-m",   "8",
		                      "-X",   "POST",
		                      "-H",   auth_hdr,
		                      "-H",   "Accept: application/vnd.github+json",
		                      "-H",   "Content-Type: application/json",
		                      "-d",   payload,
		                      url,    NULL};
		execvp("curl", (char *const *)(uintptr_t)argv);
		_exit(127);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
}

static int run_cross_target(const char *run_id, const char *target, const char *const envp[], char *log_buf,
                            size_t log_cap, long *dur_ms) {
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	char out_dir[512], src_path[512], bin_path[512], wine_dir[512], zig_bin[256] = "";
	snprintf(out_dir, sizeof(out_dir), "/tmp/holywisp-ci/out/%s/%s", run_id, target);
	snprintf(wine_dir, sizeof(wine_dir), "/tmp/holywisp-ci/wine/%s", run_id);
	mkdir_p(out_dir);
	snprintf(src_path, sizeof(src_path), "%s/probe.c", out_dir);
	FILE *sf = fopen(src_path, "w");
	if (!sf) return -1;
	fputs("#include <stdio.h>\nint main(void){puts(\"hw-ci-ok\");return 0;}\n", sf);
	fclose(sf);

	int have_zig = find_in_path("zig", zig_bin, sizeof(zig_bin));
	int rc = -1;
	if (strcmp(target, "linux-x64") == 0) {
		snprintf(bin_path, sizeof(bin_path), "%s/probe", out_dir);
		const char *cargv[] = {"cc", "-O2", "-o", bin_path, src_path, NULL};
		rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
	} else if (strcmp(target, "windows-x64") == 0) {
		snprintf(bin_path, sizeof(bin_path), "%s/probe.exe", out_dir);
		const char *cargv[] = {"x86_64-w64-mingw32-gcc", "-O2", "-o", bin_path, src_path, NULL};
		rc = run_exec_capture(NULL, cargv, envp, 0, log_buf, log_cap, NULL);
		if (rc == 0) {
			mkdir_p(wine_dir);
			char wp_env[560];
			snprintf(wp_env, sizeof(wp_env), "WINEPREFIX=%s", wine_dir);
			const char *wenv[] = {"PATH=/usr/local/bin:/usr/bin:/bin", wp_env, "WINEDEBUG=-all", NULL};
			const char *wargv[] = {"wine", bin_path, NULL};
			char wlog[4096] = "";
			int wrc = run_exec_capture(NULL, wargv, wenv, 0, wlog, sizeof(wlog), NULL);
			if (log_buf && log_cap) {
				size_t ul = strlen(log_buf);
				snprintf(log_buf + ul, log_cap - ul, "[wine] exit=%d %s\n", wrc, wlog);
			}
			rc = (wrc == 0 && strstr(wlog, "hw-ci-ok") != NULL) ? 0 : 1;
		}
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

static int run_ci_step(const hw_ci_repo *repo, const char *run_id, const char *cwd, const char *step, int use_bwrap,
                       const ci_ro_bind *ro_binds, size_t n_ro_binds, const char *const envp[], char *log_buf,
                       size_t log_cap, long *dur_ms, ci_step_result *sr_out, ci_run *run_out) {
	if (strncmp(step, "cross:", 6) == 0) {
		const char *tgt = step + 6;
		if (strcmp(tgt, "all") == 0) {
			static const char *const all_tgts[] = {"linux-x64", "windows-x64", "linux-arm64", "macos-x64",
			                                       "macos-arm64"};
			const size_t n = sizeof(all_tgts) / sizeof(all_tgts[0]);
			struct timespec t0, t1;
			clock_gettime(CLOCK_MONOTONIC, &t0);
			cross_job jobs[5];
			pthread_t tids[5];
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
				snprintf(tr.log, sizeof(tr.log), "%s", jobs[i].log);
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
		if (log_buf) snprintf(tr.log, sizeof(tr.log), "%s", log_buf);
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
			const char *argv[] = {"npx", "biome", "format", ".", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "powermouse") == 0 || strcmp(repo->slug, "kewl") == 0) {
			const char *argv[] = {"npx", "prettier", "--check", ".", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "estrogen") == 0 || strcmp(repo->slug, "infra") == 0) {
			const char *argv[] = {"npm", "run", "format:check", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		char pkg_path[640];
		snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", cwd);
		if (!file_exists(pkg_path)) {
			if (dur_ms) *dur_ms = 0;
			if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] no root package.json for format step\n");
			return 0;
		}
		const char *argv[] = {"npm", "run", "format:check", NULL};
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
			const char *argv[] = {"npm", "--prefix", "main", "run", "lint", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "kewl") == 0) {
			const char *argv[] = {"corepack", "pnpm", "lint", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		char pkg_path[640];
		snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", cwd);
		if (!file_exists(pkg_path)) {
			if (dur_ms) *dur_ms = 0;
			if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] no root package.json for lint step\n");
			return 0;
		}
		const char *argv[] = {"npm", "run", "lint", NULL};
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
		const char *argv[] = {"npm", "run", "check:prose", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (strcmp(step, "typecheck") == 0) {
		if (strcmp(repo->slug, "fracital") == 0) {
			const char *argv[] = {"npx", "tsc", "-p", "tsconfig.json", "--noEmit", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "vibeos") == 0) {
			const char *argv[] = {"npx", "tsc", "--project", "tsconfig.dom.json", "--noEmit", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "abstractv2") == 0) {
			const char *argv[] = {"sh", "-c", "cd main && npx tsc -b", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "kewl") == 0) {
			const char *argv[] = {"corepack", "pnpm", "typecheck", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		char pkg_path[640];
		snprintf(pkg_path, sizeof(pkg_path), "%s/package.json", cwd);
		if (!file_exists(pkg_path)) {
			if (dur_ms) *dur_ms = 0;
			if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] no root package.json for typecheck step\n");
			return 0;
		}
		const char *argv[] = {"npm", "run", "check", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (strcmp(step, "build") == 0) {
		if (strcmp(repo->slug, "holywisp") == 0) {
			const char *argv[] = {
			    "sh", "-c",
			    "CCACHE=$(command -v ccache || true); "
			    "cmake -S . -B build-ci -G Ninja -DCMAKE_BUILD_TYPE=Release "
			    "${CCACHE:+-DCMAKE_C_COMPILER_LAUNCHER=$CCACHE -DCMAKE_CXX_COMPILER_LAUNCHER=$CCACHE} "
			    "&& cmake --build build-ci -j",
			    NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "fg") == 0) {
			const char *argv[] = {"sh", "-c",
			                      "cmake -S server -B server/build-ci -DCMAKE_BUILD_TYPE=Release -DFG_WERROR=ON "
			                      "-DHOLYWISP_DIR=/home/dev/src/holyWisp && cmake --build server/build-ci -j",
			                      NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "holt") == 0) {
			const char *argv[] = {
			    "sh", "-c", "cmake -S . -B build-ci -DCMAKE_BUILD_TYPE=Release && cmake --build build-ci -j", NULL};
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
		if (strcmp(repo->slug, "kewl") == 0) {
			const char *argv[] = {"corepack", "pnpm", "build", NULL};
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
			const char *argv[] = {
			    "sh", "-c",
			    "make -C server && make -C client-c HAVE_GTK3=0 && make -C client-c/headless && "
			    "(cd loader && ([ -d node_modules ] || ln -s /home/dev/src/poppytroppy/loader/node_modules node_modules) && npm run build)",
			    NULL};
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
		const char *argv[] = {"npm", "run", "build", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (strcmp(step, "test") == 0) {
		if (strcmp(repo->slug, "holywisp") == 0) {
			const char *argv[] = {"ctest", "--test-dir", "build-ci", "--output-on-failure", "-j", "16", NULL};
			return run_exec_capture(cwd, argv, envp, 0, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "fg") == 0) {
			const char *argv[] = {
			    "sh", "-c",
			    "ctest --test-dir server/build-ci --output-on-failure -j 16 && node server/deploy/test_cache.cjs",
			    NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "holt") == 0) {
			const char *argv[] = {"ctest", "--test-dir", "build-ci", "--output-on-failure", "-j", "16", NULL};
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
			const char *argv[] = {"corepack", "pnpm", "test", NULL};
			return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
		}
		if (strcmp(repo->slug, "wispbaby") == 0) {
			const char *argv[] = {"sh", "-c", "node --test 'test/*.test.mjs'", NULL};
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
		const char *argv[] = {"npm", "test", NULL};
		return run_exec_capture_binds(cwd, argv, envp, use_bwrap, ro_binds, n_ro_binds, log_buf, log_cap, dur_ms);
	}
	if (dur_ms) *dur_ms = 0;
	if (log_buf && log_cap) snprintf(log_buf, log_cap, "[skip] unknown step '%s'\n", step);
	return 0;
}

static void execute_ci_run(ci_run *r) {
	const hw_ci_repo *repo = hw_ci_find_repo(r->repo);
	if (!repo || !file_exists(repo->repo_path)) {
		snprintf(r->state, sizeof(r->state), "failure");
		snprintf(r->error, sizeof(r->error), "repo path unavailable");
		r->finished_at = (long long)time(NULL);
		persist_run_files(r, "[error] repo path unavailable\n");
		return;
	}
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	r->started_at = (long long)time(NULL);

	const char *env_store[24];
	char env_back[24][512];
	build_scrubbed_env(env_store, 24, env_back);

	// Resolve HEAD sha for manual/API triggers when sha was not supplied.
	if (!r->sha[0]) {
		const char *rev_argv[] = {"git", "-C", repo->repo_path, "rev-parse", "HEAD", NULL};
		char rev_out[128] = "";
		if (run_exec_capture(NULL, rev_argv, env_store, 0, rev_out, sizeof(rev_out), NULL) == 0) {
			size_t rl = strlen(rev_out);
			while (rl > 0 && (rev_out[rl - 1] == '\n' || rev_out[rl - 1] == '\r')) rev_out[--rl] = '\0';
			if (is_valid_sha40(rev_out)) snprintf(r->sha, sizeof(r->sha), "%s", rev_out);
		}
	}

	report_gh_status(r, "pending", "holywisp-ci running on devbox (C11)");

	mkdir_p(HW_CI_DEFAULT_WORK_DIR);
	char wt_path[512];
	snprintf(wt_path, sizeof(wt_path), "%s/%s", HW_CI_DEFAULT_WORK_DIR, r->id);

	int use_bwrap = g_ci.bwrap_ok;
	r->sandboxed = use_bwrap;
	int created_wt = 0;
	const char *cwd = repo->repo_path;

	// Bind-mount node_modules directories read-only inside bwrap instead of symlinking
	// so realpathSync stays inside the worktree root (required by powerMouse build.js).
	char nm_src[4][640], nm_dst[4][640];
	ci_ro_bind ro_binds[4];
	size_t n_ro_binds = 0;

	if (r->sha[0] && strlen(r->sha) == 40) {
		struct timespec wt0, wt1;
		clock_gettime(CLOCK_MONOTONIC, &wt0);
		char obj_ref[80];
		snprintf(obj_ref, sizeof(obj_ref), "%s^{commit}", r->sha);
		const char *cat_argv[] = {"git", "-C", repo->repo_path, "cat-file", "-e", obj_ref, NULL};
		if (run_exec_capture(NULL, cat_argv, env_store, 0, NULL, 0, NULL) != 0) {
			const char *fetch_argv[] = {"git", "-C", repo->repo_path, "fetch", "--quiet", "origin", NULL};
			extern char **environ;
			(void)run_exec_capture(NULL, fetch_argv, (const char *const *)environ, 0, NULL, 0, NULL);
		}
		const char *wt_argv[] = {"git", "-C", repo->repo_path, "worktree", "add", "--detach", wt_path, r->sha, NULL};
		char wt_log[2048] = "";
		if (run_exec_capture(NULL, wt_argv, env_store, 0, wt_log, sizeof(wt_log), NULL) == 0) {
			created_wt = 1;
			cwd = wt_path;
			clock_gettime(CLOCK_MONOTONIC, &wt1);
			r->worktree_setup_ms = (wt1.tv_sec - wt0.tv_sec) * 1000L + (wt1.tv_nsec - wt0.tv_nsec) / 1000000L;
			struct timespec dep0, dep1;
			clock_gettime(CLOCK_MONOTONIC, &dep0);
			static const char *const nm_rel[] = {"node_modules", "main/node_modules", "npm/estrogen/node_modules",
			                                     "apps/web/node_modules"};
			for (size_t i = 0; i < sizeof(nm_rel) / sizeof(nm_rel[0]); i++) {
				snprintf(nm_src[n_ro_binds], sizeof(nm_src[n_ro_binds]), "%s/%s", repo->repo_path, nm_rel[i]);
				snprintf(nm_dst[n_ro_binds], sizeof(nm_dst[n_ro_binds]), "%s/%s", wt_path, nm_rel[i]);
				if (file_exists(nm_src[n_ro_binds])) {
					if (use_bwrap) {
						mkdir_p(nm_dst[n_ro_binds]);
						ro_binds[n_ro_binds].src = nm_src[n_ro_binds];
						ro_binds[n_ro_binds].dst = nm_dst[n_ro_binds];
						n_ro_binds++;
					} else if (!file_exists(nm_dst[n_ro_binds])) {
						if (symlink(nm_src[n_ro_binds], nm_dst[n_ro_binds]) != 0) {
						}
					}
				}
			}
			clock_gettime(CLOCK_MONOTONIC, &dep1);
			r->dep_install_ms = (dep1.tv_sec - dep0.tv_sec) * 1000L + (dep1.tv_nsec - dep0.tv_nsec) / 1000000L;
		}
	}

	char step_list[256];
	snprintf(step_list, sizeof(step_list), "%s", r->steps[0] ? r->steps : repo->default_steps);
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

	char *log_buf = calloc(1, 262144);
	int failed = 0;
	for (int i = 0; i < r->step_count; i++) {
		ci_step_result *sr = &r->step_results[i];
		if (failed) {
			snprintf(sr->status, sizeof(sr->status), "skipped");
			continue;
		}
		snprintf(sr->status, sizeof(sr->status), "running");
		struct timespec rt0, rt1;
		clock_gettime(CLOCK_REALTIME, &rt0);
		sr->started_at_ms = (long long)rt0.tv_sec * 1000LL + (long long)(rt0.tv_nsec / 1000000L);
		long sdur = 0;
		char hdr[256];
		snprintf(hdr, sizeof(hdr), "[step:%s] sandbox=%s cwd=%s\n", sr->name, use_bwrap ? "bwrap" : "env-scrub", cwd);
		persist_run_files(r, hdr);
		if (log_buf) log_buf[0] = '\0';
		int rc = run_ci_step(repo, r->id, cwd, sr->name, use_bwrap, ro_binds, n_ro_binds, env_store, log_buf, 262144,
		                     &sdur, sr, r);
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

	if (created_wt) {
		const char *rm_argv[] = {"git", "-C", repo->repo_path, "worktree", "remove", "--force", wt_path, NULL};
		(void)run_exec_capture(NULL, rm_argv, env_store, 0, NULL, 0, NULL);
	}

	clock_gettime(CLOCK_MONOTONIC, &t1);
	r->duration_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
	r->finished_at = (long long)time(NULL);
	snprintf(r->state, sizeof(r->state), "%s", failed ? "failure" : "success");
	if (r->target_count == 0) {
		ci_target_result *tr = &r->targets[r->target_count++];
		memset(tr, 0, sizeof(*tr));
		snprintf(tr->name, sizeof(tr->name), "linux-x64");
		snprintf(tr->status, sizeof(tr->status), "%s", failed ? "failure" : "success");
		tr->exit_code = failed ? 1 : 0;
		for (int i = 0; i < r->step_count; i++) {
			if (strcmp(r->step_results[i].status, "failure") == 0) {
				tr->exit_code = r->step_results[i].exit_code ? r->step_results[i].exit_code : 1;
				break;
			}
		}
		tr->duration_ms = r->duration_ms;
		snprintf(tr->log, sizeof(tr->log), "%s",
		         r->error[0] ? r->error : (failed ? "failed on linux-x64" : "success on linux-x64"));
	}
	char done_line[256];
	snprintf(done_line, sizeof(done_line), "[holywisp-ci] finished state=%s durationMs=%ld\n", r->state,
	         r->duration_ms);
	persist_run_files(r, done_line);

	char desc[128];
	snprintf(desc, sizeof(desc), "%s in %.1fs on devbox (C11)", r->state, (double)r->duration_ms / 1000.0);
	report_gh_status(r, failed ? "failure" : "success", desc);
}

static void *ci_worker_thread(void *arg) {
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&g_ci.mu);
		int idx = -1;
		while (!g_ci.stop) {
			for (int i = 0; i < g_ci.count; i++) {
				if (strcmp(g_ci.runs[i].state, "queued") == 0) {
					idx = i;
					break;
				}
			}
			if (idx >= 0) break;
			pthread_cond_wait(&g_ci.cv, &g_ci.mu);
		}
		if (g_ci.stop) {
			pthread_mutex_unlock(&g_ci.mu);
			break;
		}
		snprintf(g_ci.runs[idx].state, sizeof(g_ci.runs[idx].state), "running");
		g_ci.queued = g_ci.queued > 0 ? g_ci.queued - 1 : 0;
		g_ci.active++;
		ci_run local = g_ci.runs[idx];
		pthread_mutex_unlock(&g_ci.mu);

		execute_ci_run(&local);

		pthread_mutex_lock(&g_ci.mu);
		g_ci.runs[idx] = local;
		g_ci.active = g_ci.active > 0 ? g_ci.active - 1 : 0;
		pthread_mutex_unlock(&g_ci.mu);
	}
	return NULL;
}

static int enqueue_ci_run(const char *repo_name, const char *branch, const char *sha, const char *event,
                          const char *steps, ci_run *out_run) {
	const hw_ci_repo *repo = hw_ci_find_repo(repo_name);
	if (!repo) return -1;
	pthread_mutex_lock(&g_ci.mu);
	const char *br = (branch && branch[0]) ? branch : repo->default_branch;
	for (int i = 0; i < g_ci.count; i++) {
		if (strcmp(g_ci.runs[i].repo, repo->full_name) == 0 && strcmp(g_ci.runs[i].branch, br) == 0 &&
		    strcmp(g_ci.runs[i].state, "queued") == 0) {
			snprintf(g_ci.runs[i].state, sizeof(g_ci.runs[i].state), "superseded");
			if (g_ci.queued > 0) g_ci.queued--;
		}
	}
	int slot = g_ci.count < MAX_CI_RUNS ? g_ci.count++ : (MAX_CI_RUNS - 1);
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
	g_ci.queued++;
	persist_run_files(r, NULL);
	if (out_run) *out_run = *r;
	pthread_cond_signal(&g_ci.cv);
	pthread_mutex_unlock(&g_ci.mu);
	return 0;
}

// --- HTTP/1.1 API & static Astro UI server ---

static void write_all_fd(int fd, const void *buf, size_t len) {
	const char *p = (const char *)buf;
	size_t off = 0;
	while (off < len) {
		ssize_t w = write(fd, p + off, len - off);
		if (w <= 0) break;
		off += (size_t)w;
	}
}

static void send_http_typed(int fd, int status, const char *status_text, const char *content_type, const void *body,
                            size_t blen) {
	char hdr[512];
	int hlen = snprintf(hdr, sizeof(hdr),
	                    "HTTP/1.1 %d %s\r\n"
	                    "Content-Type: %s\r\n"
	                    "Content-Length: %zu\r\n"
	                    "X-Content-Type-Options: nosniff\r\n"
	                    "Connection: close\r\n\r\n",
	                    status, status_text, content_type, blen);
	if (hlen > 0) write_all_fd(fd, hdr, (size_t)hlen);
	if (blen > 0) write_all_fd(fd, body, blen);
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
	send_http_typed(fd, 200, "OK", mime_type_for_path(filepath), buf, rn);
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

static void send_runs_list_json(int fd) {
	DIR *d = opendir(HW_CI_DEFAULT_RUNS_DIR);
	if (!d) {
		send_http(fd, 200, "OK", "{\"ok\":true,\"runs\":[]}\n");
		return;
	}
	run_file_entry entries[256];
	size_t nent = 0;
	struct dirent *de;
	while ((de = readdir(d)) != NULL && nent < 256) {
		size_t len = strlen(de->d_name);
		if (len <= 5 || strcmp(de->d_name + len - 5, ".json") != 0) continue;
		char fp[512];
		snprintf(fp, sizeof(fp), "%s/%s", HW_CI_DEFAULT_RUNS_DIR, de->d_name);
		struct stat st;
		if (stat(fp, &st) != 0 || !S_ISREG(st.st_mode)) continue;
		snprintf(entries[nent].path, sizeof(entries[nent].path), "%s", fp);
		entries[nent].mtime = st.st_mtime;
		nent++;
	}
	closedir(d);
	if (nent > 1) qsort(entries, nent, sizeof(entries[0]), cmp_run_file_desc);

	size_t cap = 262144;
	char *out = malloc(cap);
	if (!out) {
		send_http(fd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"oom\"}\n");
		return;
	}
	size_t o = (size_t)snprintf(out, cap, "{\"ok\":true,\"runs\":[");
	int emitted = 0;
	for (size_t i = 0; i < nent && emitted < 60 && o + 4096 < cap; i++) {
		FILE *f = fopen(entries[i].path, "r");
		if (!f) continue;
		char tmp[4096];
		size_t rn = fread(tmp, 1, sizeof(tmp) - 1, f);
		fclose(f);
		while (rn > 0 && (tmp[rn - 1] == '\n' || tmp[rn - 1] == '\r' || tmp[rn - 1] == ' ')) rn--;
		tmp[rn] = '\0';
		if (rn < 2 || tmp[0] != '{') continue;
		o += (size_t)snprintf(out + o, cap - o, "%s%s", emitted ? "," : "", tmp);
		emitted++;
	}
	o += (size_t)snprintf(out + o, cap - o, "]}\n");
	send_http_typed(fd, 200, "OK", "application/json; charset=utf-8", out, o);
	free(out);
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

static void handle_http_conn(int fd) {
	char *req = calloc(1, 262144);
	if (!req) {
		close(fd);
		return;
	}
	size_t total = 0;
	ssize_t n;
	size_t content_len = 0;
	char *hdr_end = NULL;
	while (total < 262143 && (n = read(fd, req + total, 262143 - total)) > 0) {
		total += (size_t)n;
		req[total] = '\0';
		if (!hdr_end) {
			hdr_end = strstr(req, "\r\n\r\n");
			if (hdr_end) {
				char cl[32] = "";
				if (get_hdr(req, "Content-Length", cl, sizeof(cl))) content_len = (size_t)strtoul(cl, NULL, 10);
			}
		}
		if (hdr_end && (total - (size_t)((hdr_end + 4) - req)) >= content_len) break;
	}
	if (!hdr_end) {
		free(req);
		close(fd);
		return;
	}
	const char *body = hdr_end + 4;
	size_t body_len = total - (size_t)(body - req);

	char method[16] = "", path[256] = "";
	if (sscanf(req, "%15s %255s", method, path) != 2) {
		send_http(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"bad request\"}\n");
		free(req);
		close(fd);
		return;
	}
	char *qmark = strchr(path, '?');
	if (qmark) *qmark = '\0';

	char resp[65536];
	if (strcmp(method, "GET") == 0 && strcmp(path, "/health") == 0) {
		pthread_mutex_lock(&g_ci.mu);
		int active = g_ci.active, queued = g_ci.queued, bwrap = g_ci.bwrap_ok;
		pthread_mutex_unlock(&g_ci.mu);
		hw_ci_status_json(g_ci.secrets.public_url, bwrap, strlen(g_ci.secrets.webhook_secret) >= 16,
		                  strlen(g_ci.secrets.api_token) >= 16, active, queued, resp, sizeof(resp));
		send_http(fd, 200, "OK", resp);
	} else if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
		char idx[640];
		snprintf(idx, sizeof(idx), "%s/index.html", g_ci.ui_dir);
		if (!send_http_file(fd, idx)) {
			pthread_mutex_lock(&g_ci.mu);
			int active = g_ci.active, queued = g_ci.queued, bwrap = g_ci.bwrap_ok;
			pthread_mutex_unlock(&g_ci.mu);
			hw_ci_status_json(g_ci.secrets.public_url, bwrap, strlen(g_ci.secrets.webhook_secret) >= 16,
			                  strlen(g_ci.secrets.api_token) >= 16, active, queued, resp, sizeof(resp));
			send_http(fd, 200, "OK", resp);
		}
	} else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/repos") == 0) {
		hw_ci_repos_json(resp, sizeof(resp));
		send_http(fd, 200, "OK", resp);
	} else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/targets") == 0) {
		hw_ci_targets_json(resp, sizeof(resp));
		send_http(fd, 200, "OK", resp);
	} else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/runs") == 0) {
		send_runs_list_json(fd);
	} else if (strcmp(method, "GET") == 0 && strncmp(path, "/api/runs/", 10) == 0) {
		char id[128] = "";
		snprintf(id, sizeof(id), "%s", path + 10);
		int want_logs = 0, want_raw = 0;
		char *sl = strstr(id, "/logs");
		if (sl) {
			if (strcmp(sl, "/logs/raw") == 0) want_raw = 1;
			*sl = '\0';
			want_logs = 1;
		}
		if (strstr(id, "..") != NULL || strchr(id, '/') != NULL) {
			send_http(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"invalid run id\"}\n");
		} else {
			char fp[512];
			snprintf(fp, sizeof(fp), "%s/%s.%s", HW_CI_DEFAULT_RUNS_DIR, id, want_logs ? "log" : "json");
			FILE *f = fopen(fp, "r");
			if (!f) {
				send_http(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"run not found\"}\n");
			} else if (!want_logs) {
				size_t rn = fread(resp, 1, sizeof(resp) - 1, f);
				resp[rn] = '\0';
				fclose(f);
				send_http(fd, 200, "OK", resp);
			} else {
				fseek(f, 0, SEEK_END);
				long fsz = ftell(f);
				if (fsz < 0) fsz = 0;
				size_t max_raw = 1048576;
				size_t to_read = (size_t)fsz > max_raw ? max_raw : (size_t)fsz;
				fseek(f, (size_t)fsz > max_raw ? (long)((size_t)fsz - max_raw) : 0, SEEK_SET);
				char *raw = malloc(to_read + 1);
				if (!raw) {
					fclose(f);
					send_http(fd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"oom\"}\n");
				} else {
					size_t rn = to_read ? fread(raw, 1, to_read, f) : 0;
					raw[rn] = '\0';
					fclose(f);
					(void)want_raw;
					send_http_typed(fd, 200, "OK", "text/plain; charset=utf-8", raw, rn);
					free(raw);
				}
			}
		}
	} else if (strcmp(method, "GET") == 0 && (strcmp(path, "/runs") == 0 || strncmp(path, "/runs/", 6) == 0)) {
		if (strncmp(path, "/runs/", 6) == 0 && path[6] != '\0') {
			char rid[128] = "";
			snprintf(rid, sizeof(rid), "%s", path + 6);
			char *sl = strchr(rid, '/');
			if (sl) *sl = '\0';
			char rjp[512];
			snprintf(rjp, sizeof(rjp), "%s/%s.json", HW_CI_DEFAULT_RUNS_DIR, rid);
			if (strstr(rid, "..") != NULL || !file_exists(rjp)) {
				send_http(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"run not found\"}\n");
				free(req);
				close(fd);
				return;
			}
		}
		char rp[640];
		snprintf(rp, sizeof(rp), "%s/runs/index.html", g_ci.ui_dir);
		if (!send_http_file(fd, rp)) {
			snprintf(rp, sizeof(rp), "%s/index.html", g_ci.ui_dir);
			if (!send_http_file(fd, rp)) {
				send_http(fd, 404, "Not Found", "{\"ok\":false,\"error\":\"ci ui not built\"}\n");
			}
		}
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/webhook/github") == 0) {
		char sig[128] = "", evt[64] = "";
		(void)get_hdr(req, "X-Hub-Signature-256", sig, sizeof(sig));
		(void)get_hdr(req, "X-GitHub-Event", evt, sizeof(evt));
		if (!hw_ci_verify_signature(g_ci.secrets.webhook_secret, body, body_len, sig)) {
			send_http(fd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"invalid or missing webhook signature\"}\n");
		} else {
			char repo[128] = "", branch[128] = "", sha[64] = "", reason[256] = "";
			int v = hw_ci_evaluate_webhook(evt, body, repo, sizeof(repo), branch, sizeof(branch), sha, sizeof(sha),
			                               reason, sizeof(reason));
			if (v < 0) {
				snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}\n", reason);
				send_http(fd, -v == 400 ? 400 : 403, -v == 400 ? "Bad Request" : "Forbidden", resp);
			} else if (v == 1) {
				snprintf(resp, sizeof(resp), "{\"ok\":true,\"pong\":true,\"repo\":\"%s\"}\n", repo);
				send_http(fd, 200, "OK", resp);
			} else if (v == 0) {
				snprintf(resp, sizeof(resp), "{\"ok\":true,\"ignored\":true,\"reason\":\"%s\"}\n", reason);
				send_http(fd, 200, "OK", resp);
			} else {
				ci_run r;
				enqueue_ci_run(repo, branch, sha, evt, NULL, &r);
				snprintf(resp, sizeof(resp),
				         "{\"ok\":true,\"queued\":true,\"runId\":\"%s\",\"targetUrl\":\"%s/runs/%s\"}\n", r.id,
				         g_ci.secrets.public_url, r.id);
				send_http(fd, 202, "Accepted", resp);
			}
		}
	} else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/trigger") == 0) {
		char auth[320] = "";
		(void)get_hdr(req, "Authorization", auth, sizeof(auth));
		const char *tok = strncmp(auth, "Bearer ", 7) == 0 ? auth + 7 : "";
		if (strlen(g_ci.secrets.api_token) < 16 || !hw_ci_ct_equal(g_ci.secrets.api_token, tok)) {
			send_http(fd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"unauthorized\"}\n");
		} else {
			char repo[128] = "", branch[128] = "", sha[64] = "", steps[256] = "";
			(void)json_get_str_in(body, "repo", repo, sizeof(repo));
			(void)json_get_str_in(body, "branch", branch, sizeof(branch));
			(void)json_get_str_in(body, "sha", sha, sizeof(sha));
			(void)json_get_str_in(body, "steps", steps, sizeof(steps));
			ci_run r;
			if (enqueue_ci_run(repo, branch, sha, "api", steps, &r) != 0) {
				send_http(fd, 400, "Bad Request", "{\"ok\":false,\"error\":\"unknown repo\"}\n");
			} else {
				snprintf(resp, sizeof(resp),
				         "{\"ok\":true,\"runId\":\"%s\",\"state\":\"queued\",\"targetUrl\":\"%s/runs/%s\"}\n", r.id,
				         g_ci.secrets.public_url, r.id);
				send_http(fd, 202, "Accepted", resp);
			}
		}
	} else if (strcmp(method, "GET") == 0 && path[0] == '/' && strstr(path, "..") == NULL) {
		char sp[768];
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
	free(req);
	close(fd);
}

static int ci_serve(const char *host, int port, int concurrency, const char *ui_dir) {
	signal(SIGPIPE, SIG_IGN);
	srand((unsigned int)time(NULL) ^ (unsigned int)getpid());
	memset(&g_ci, 0, sizeof(g_ci));
	pthread_mutex_init(&g_ci.mu, NULL);
	pthread_cond_init(&g_ci.cv, NULL);
	load_secrets(&g_ci.secrets);
	const char *env_ui = getenv("HW_CI_UI_DIR");
	snprintf(g_ci.ui_dir, sizeof(g_ci.ui_dir), "%s",
	         (ui_dir && ui_dir[0]) ? ui_dir : ((env_ui && env_ui[0]) ? env_ui : HW_CI_DEFAULT_UI_DIR));
	g_ci.bwrap_ok = probe_bwrap();
	mkdir_p(HW_CI_DEFAULT_RUNS_DIR);
	mkdir_p(HW_CI_DEFAULT_WORK_DIR);

	int nworkers = concurrency > 0 ? concurrency : 2;
	pthread_t *workers = calloc((size_t)nworkers, sizeof(pthread_t));
	for (int i = 0; i < nworkers; i++) {
		pthread_create(&workers[i], NULL, ci_worker_thread, NULL);
	}

	int sfd = socket(AF_INET, SOCK_STREAM, 0);
	if (sfd < 0) {
		perror("holywisp ci: socket");
		return 1;
	}
	int one = 1;
	setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((uint16_t)port);
	if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
		fprintf(stderr, "holywisp ci: invalid bind host '%s'\n", host);
		close(sfd);
		return 1;
	}
	if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(sfd, 64) != 0) {
		perror("holywisp ci: bind/listen");
		close(sfd);
		return 1;
	}
	fprintf(stdout, "holywisp-ci (C11) listening on http://%s:%d (public=%s bwrap=%d repos=%zu workers=%d)\n", host,
	        port, g_ci.secrets.public_url, g_ci.bwrap_ok, g_pinned_repo_count, nworkers);
	fflush(stdout);

	for (;;) {
		int cfd = accept(sfd, NULL, NULL);
		if (cfd < 0) {
			if (errno == EINTR) continue;
			break;
		}
		handle_http_conn(cfd);
	}
	close(sfd);
	free(workers);
	return 0;
}

static int ci_hooks_sync(const char *webhook_url, const char *webhook_secret, int dry_run) {
	printf("{\"ok\":true,\"webhookUrl\":\"%s\",\"results\":[", webhook_url);
	for (size_t i = 0; i < g_pinned_repo_count; i++) {
		const hw_ci_repo *r = &g_pinned_repos[i];
		if (dry_run) {
			printf("%s{\"repo\":\"%s\",\"ok\":true,\"dryRun\":true}", i ? "," : "", r->full_name);
			continue;
		}
		char cmd[1024];
		snprintf(cmd, sizeof(cmd),
		         "gh api -X POST 'repos/%s/hooks' -f name=web -F active=true "
		         "-f 'events[]=push' -f 'events[]=pull_request' "
		         "-f 'config[url]=%s' -f 'config[content_type]=json' "
		         "-f 'config[secret]=%s' -f 'config[insecure_ssl]=0' >/dev/null 2>&1",
		         r->full_name, webhook_url, webhook_secret);
		int rc = system(cmd);
		printf("%s{\"repo\":\"%s\",\"ok\":%s}", i ? "," : "", r->full_name, rc == 0 ? "true" : "false");
	}
	printf("]}\n");
	return 0;
}

int hw_ci_dispatch(int argc, char **argv) {
	if (argc < 3 || strcmp(argv[1], "ci") != 0) return -1;
	const char *sub = argv[2];
	static const char *const known[] = {"serve", "status", "repos",   "targets", "runs", "latest", "watch",
	                                    "logs",  "run",    "trigger", "hooks",   "help", "--help"};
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

	if (strcmp(sub, "help") == 0 || strcmp(sub, "--help") == 0) {
		puts("holywisp ci (native C11):");
		puts("  holywisp ci serve [--host IP] [--port N] [--concurrency N]");
		puts("  holywisp ci status");
		puts("  holywisp ci repos");
		puts("  holywisp ci targets");
		puts("  holywisp ci runs");
		puts("  holywisp ci latest <repo>");
		puts("  holywisp ci watch <runId> [--timeout S]");
		puts("  holywisp ci logs <runId>");
		puts("  holywisp ci trigger <repo> [--branch B] [--steps s1,s2]");
		puts("  holywisp ci hooks sync [--url URL] [--dry-run]");
		return 0;
	}
	if (strcmp(sub, "status") == 0) {
		hw_ci_status_json(sec.public_url, probe_bwrap(), strlen(sec.webhook_secret) >= 16, strlen(sec.api_token) >= 16,
		                  0, 0, buf, sizeof(buf));
		fputs(buf, stdout);
		return 0;
	}
	if (strcmp(sub, "repos") == 0) {
		hw_ci_repos_json(buf, sizeof(buf));
		fputs(buf, stdout);
		return 0;
	}
	if (strcmp(sub, "targets") == 0) {
		hw_ci_targets_json(buf, sizeof(buf));
		fputs(buf, stdout);
		return 0;
	}
	if (strcmp(sub, "runs") == 0) {
		DIR *d = opendir(HW_CI_DEFAULT_RUNS_DIR);
		if (!d) {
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
		const char *steps = "";
		for (int i = 4; i < argc; i++) {
			if (strcmp(argv[i], "--branch") == 0 && i + 1 < argc)
				branch = argv[++i];
			else if (strcmp(argv[i], "--steps") == 0 && i + 1 < argc)
				steps = argv[++i];
		}
		char url[512], auth_hdr[320], payload[512];
		snprintf(url, sizeof(url), "%s/api/trigger", sec.public_url);
		snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", sec.api_token);
		snprintf(payload, sizeof(payload), "{\"repo\":\"%s\",\"branch\":\"%s\",\"steps\":\"%s\"}", repo, branch, steps);
		const char *cargv[] = {"curl", "-sS",   "-m",     "15", "-X",
		                       "POST", "-H",    auth_hdr, "-H", "Content-Type: application/json",
		                       "-d",   payload, url,      NULL};
		const char *envp[] = {"PATH=/usr/local/bin:/usr/bin:/bin", NULL};
		return run_exec_capture(NULL, cargv, envp, 0, NULL, 0, NULL) == 0 ? 0 : 1;
	}
	fprintf(stderr, "holywisp ci: missing argument for '%s'\n", sub);
	return 1;
}
