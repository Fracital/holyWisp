/*
 * src/mcp/hw_ops_deploy.c - Pure C11 implementations of hw_deploy, hw_deploy_status,
 * hw_deploy_list, hw_deploy_rollback, and hw_pm_deploy.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_deploy.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/wait.h>

static const char *buf_cstr(hw_buf *b) {
	if (!b || hw_buf_avail(b) == 0) return "";
	if (hw_buf_reserve(b, 1) == 0) hw_buf_tail(b)[0] = '\0';
	return (const char *)hw_buf_head(b);
}

static long long now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static void iso_now(char *out, size_t cap) {
	time_t t = time(NULL);
	struct tm tmv;
	gmtime_r(&t, &tmv);
	strftime(out, cap, "%Y-%m-%dT%H:%M:%SZ", &tmv);
}

static int ensure_dir_p(const char *path) {
	char tmp[1024];
	snprintf(tmp, sizeof(tmp), "%s", path);
	size_t n = strlen(tmp);
	if (n == 0) return -1;
	if (n > 1 && tmp[n - 1] == '/') tmp[n - 1] = '\0';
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

static int is_safe_job_id(const char *id) {
	if (!id || !id[0]) return 0;
	for (const char *p = id; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!isalnum(c) && c != '_' && c != '-') return 0;
	}
	return 1;
}

static int is_safe_token(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!isalnum(c) && c != '.' && c != '_' && c != '-') return 0;
	}
	return 1;
}

static int read_file_buf(const char *path, hw_buf *out) {
	FILE *fp = fopen(path, "rb");
	if (!fp) return -1;
	char chunk[4096];
	for (;;) {
		size_t n = fread(chunk, 1, sizeof(chunk), fp);
		if (n > 0) hw_buf_append(out, chunk, n);
		if (n < sizeof(chunk)) break;
	}
	fclose(fp);
	return 0;
}

static int write_file_atomic(const char *path, const char *data, size_t len) {
	char tmp[1100];
	snprintf(tmp, sizeof(tmp), "%.1090s.tmp", path);
	FILE *fp = fopen(tmp, "wb");
	if (!fp) return -1;
	size_t wn = fwrite(data, 1, len, fp);
	int ok = (wn == len);
	if (fclose(fp) != 0) ok = 0;
	if (!ok) {
		unlink(tmp);
		return -1;
	}
	return rename(tmp, path);
}

int hw_ops_deploy_jobs_dir(char *out, size_t cap) {
	const char *state = getenv("HOLYWISP_MCP_STATE_DIR");
	if (!state || !state[0]) state = "/tmp/holywisp-mcp";
	int n = snprintf(out, cap, "%s/jobs", state);
	if (n < 0 || (size_t)n >= cap) return -1;
	return 0;
}

typedef struct deploy_target_spec {
	const char *name;
	const char *default_mode;
	const char *repo;
	const char *remote_path;
	const char *restart_unit;
	const char *release_base;
	const char *local_dir;
	const char *kind; /* "remote-binary", "rsync-release", "rsync", "cloak", "cf-pages" */
	const char *health_url;
	int rsync_no_delete; /* 1 = omit --delete to preserve edge-only assets */
	const char *cf_project; /* Cloudflare Pages project name when kind == "cf-pages" */
	const char *cf_branch;  /* Cloudflare Pages production branch (defaults to "main") */
} deploy_target_spec;

extern int hw_hnpm_cf_cli(int argc, char **argv);

static const deploy_target_spec DEPLOY_TARGETS[] = {
    {"holywisp", "binary", "/home/dev/src/holyWisp", "/opt/abulxt-wisp/holywisp", "abulxt-edge-wisp.service", NULL,
     "build/release/holywisp", "remote-binary", "https://wisp.baby/health", 0, NULL, NULL},
    {"powermouse", "so", "/home/dev/src/powermouse", "/opt/abulxt-wisp/libstomp_edge.so", "abulxt-edge-wisp.service",
     NULL, "edge/target/release/libstomp_edge.so", "remote-binary", "https://stomp.fracit.al/", 0, NULL, NULL},
    {"vibeos", "web", "/home/dev/src/vibeos", NULL, NULL, NULL, "dist", "cf-pages", "https://vibeos.fracit.al/", 0,
     "vibeos", "main"},
    {"fracital", "web", "/home/dev/src/Fracital", "/var/www/fracital", NULL, NULL, "dist", "rsync",
     "https://fracit.al/", 0, NULL, NULL},
    {"cloaks-fracital", "cloak", "/home/dev/src/cloaks-fracital", "/opt/cloaks-fracital", NULL, NULL, NULL, "cloak",
     NULL, 0, NULL, NULL},
    {"kewl", "web", "/home/dev/src/kewl", "/var/www/kewl", NULL, NULL, "dist", "rsync", "https://kewl.fracit.al/", 0,
     NULL, NULL},
    {"holt", "so", "/home/dev/src/holt", "/usr/lib/holywisp/apps/libhw_holt.so", "abulxt-edge-wisp.service", NULL,
     "build-c/libhw_holt.so", "remote-binary", "https://fracit.al/_holt/api/filter/vendors", 0, NULL, NULL},
    {"fg", "web", "/home/dev/src/FlyingGorilla", "/srv/static/pages.eli.gift/fg", NULL, NULL, "dist", "rsync",
     "https://pages.eli.gift/fg/", 0, NULL, NULL},
    {"wispbaby", "web", "/home/dev/src/website2", "/var/www/wispbaby-dist", NULL, NULL, "dist", "rsync",
     "https://wisp.baby/", 0, NULL, NULL},
    {"abstract", "web", "/home/dev/src/abstract", "/var/www/abstracteducation", NULL, NULL, "dist", "rsync",
     "https://abstracteducation.loan/", 0, NULL, NULL},
    {"ultraviolet-app", "web", "/home/dev/src/Ultraviolet-App", "/var/www/ultraviolet-app", NULL, NULL, "dist",
     "rsync", "https://uv.fracit.al/", 0, NULL, NULL},
    {"abstractv2", "web", "/home/dev/src/abulxt", "/opt/abulxt-main-site/dist/current", NULL, NULL, "dist", "rsync",
     "https://holyunb.locker/", 0, NULL, NULL},
    {"kr-server", "binary", "/home/dev/src/KrunkRust", "/opt/abulxt-wisp/kr-server", "kr-server.service", NULL,
     "/tmp/kr-server-deploy/release/kr-server", "remote-binary", "https://coordinator.krunk.io/health", 0, NULL, NULL},
    /* Edge /var/www/krunker-frontend/ holds edge-only img/, textures/, static/, and precompressed sidecar assets
     * absent from devbox dist/. Omit --delete so ordinary deploys cannot wipe edge-only assets. */
    {"krunker-frontend", "web", "/home/dev/src/krunker-frontend", "/var/www/krunker-frontend", NULL, NULL, "dist",
     "rsync", "https://beta.krunk.io/", 1, NULL, NULL},
    {"vibestudio-runtime", "web", "/home/dev/src/vibeos", "/var/www/roblox/dist/vibestudio-runtime", NULL, NULL,
     "dist/vibestudio-runtime", "rsync", "https://roblox.int.eli.gift/studiowin", 0, NULL, NULL},
    {"cantseegravity", "web", "/home/dev/src/cantseegravity", "/var/www/cantseegravity", "cantseegravity-ssr.service",
     NULL, "dist/web", "rsync", "https://cantseegravity.int.eli.gift/", 0, NULL, NULL},
};

static const deploy_target_spec *find_deploy_target(const char *target) {
	if (!target || !target[0]) return NULL;
	for (size_t i = 0; i < sizeof(DEPLOY_TARGETS) / sizeof(DEPLOY_TARGETS[0]); i++) {
		if (strcasecmp(DEPLOY_TARGETS[i].name, target) == 0) return &DEPLOY_TARGETS[i];
	}
	if (strcasecmp(target, "holyWisp") == 0 || strcasecmp(target, "wisp") == 0) return &DEPLOY_TARGETS[0];
	if (strcasecmp(target, "flyinggorilla") == 0) return &DEPLOY_TARGETS[7];
	if (strcasecmp(target, "kr_server") == 0 || strcasecmp(target, "krserver") == 0) return &DEPLOY_TARGETS[10];
	if (strcasecmp(target, "vibestudio") == 0 || strcasecmp(target, "vibestudio_runtime") == 0)
		return &DEPLOY_TARGETS[12];
	return NULL;
}

static int build_rsync_argv(const deploy_target_spec *spec, const char *local_dir, const char *remote_dest,
                            const char **argv_out, size_t argv_cap) {
	if (!spec || strcmp(spec->kind, "rsync") != 0 || !local_dir || !remote_dest || !argv_out || argv_cap < 10)
		return -1;
	int n = 0;
	argv_out[n++] = "rsync";
	argv_out[n++] = "-az";
	if (!spec->rsync_no_delete) argv_out[n++] = "--delete";
	argv_out[n++] = "--stats";
	argv_out[n++] = "-e";
	argv_out[n++] = "ssh -o BatchMode=yes";
	argv_out[n++] = local_dir;
	argv_out[n++] = remote_dest;
	argv_out[n] = NULL;
	return n;
}

int hw_ops_deploy_rsync_argv(const char *target, const char *local_dir, const char *remote_dest, const char **argv_out,
                             size_t argv_cap) {
	const deploy_target_spec *spec = find_deploy_target(target);
	return build_rsync_argv(spec, local_dir, remote_dest, argv_out, argv_cap);
}

static void write_deploy_err(hw_buf *out, const char *stage, const char *msg, char *err, size_t err_cap) {
	hw_buf_clear(out);
	hw_ops_buf_append_str(out, "{\"ok\":false");
	if (stage) {
		hw_ops_buf_append_str(out, ",\"stage\":");
		hw_ops_buf_append_json_str(out, stage);
	}
	hw_ops_buf_append_str(out, ",\"category\":\"deploy\",\"summary\":");
	hw_ops_buf_append_json_str(out, msg);
	hw_ops_buf_append_str(out, ",\"error\":");
	hw_ops_buf_append_json_str(out, msg);
	hw_ops_buf_append_str(out, "}\n");
	if (err) snprintf(err, err_cap, "%s", msg);
}

static void generate_job_id(char *out, size_t cap) {
	unsigned long long t = (unsigned long long)time(NULL);
	unsigned int r = (unsigned int)(now_ms() ^ (long long)getpid());
	snprintf(out, cap, "%llx-%06x", t, r & 0xFFFFFFu);
}

static void save_job_json(const char *jobs_dir, const char *job_id, const char *kind, const char *target,
                          const char *mode, const char *status, const char *stage, int progress, const char *message,
                          const char *started_at, const char *finished_at, long long duration_ms, const char *log_path,
                          const char *err_msg) {
	char jpath[1100];
	snprintf(jpath, sizeof(jpath), "%s/%s.json", jobs_dir, job_id);
	hw_buf b;
	hw_buf_init(&b);
	hw_ops_buf_append_str(&b, "{\n  \"jobId\": ");
	hw_ops_buf_append_json_str(&b, job_id);
	hw_ops_buf_append_str(&b, ",\n  \"kind\": ");
	hw_ops_buf_append_json_str(&b, kind);
	hw_ops_buf_append_str(&b, ",\n  \"target\": ");
	hw_ops_buf_append_json_str(&b, target);
	hw_ops_buf_append_str(&b, ",\n  \"mode\": ");
	hw_ops_buf_append_json_str(&b, mode);
	hw_ops_buf_append_str(&b, ",\n  \"status\": ");
	hw_ops_buf_append_json_str(&b, status);
	hw_ops_buf_append_str(&b, ",\n  \"stage\": ");
	hw_ops_buf_append_json_str(&b, stage);
	hw_ops_buf_append_fmt(&b, ",\n  \"progress\": %d,\n  \"total\": 100,\n  \"message\": ", progress);
	hw_ops_buf_append_json_str(&b, message);
	hw_ops_buf_append_str(&b, ",\n  \"startedAt\": ");
	hw_ops_buf_append_json_str(&b, started_at);
	hw_ops_buf_append_str(&b, ",\n  \"updatedAt\": ");
	hw_ops_buf_append_json_str(&b, finished_at ? finished_at : started_at);
	hw_ops_buf_append_str(&b, ",\n  \"finishedAt\": ");
	if (finished_at)
		hw_ops_buf_append_json_str(&b, finished_at);
	else
		hw_ops_buf_append_str(&b, "null");
	hw_ops_buf_append_fmt(&b, ",\n  \"durationMs\": %lld,\n  \"logPath\": ", duration_ms);
	hw_ops_buf_append_json_str(&b, log_path);
	hw_ops_buf_append_str(&b, ",\n  \"error\": ");
	if (err_msg && err_msg[0]) {
		hw_ops_buf_append_str(&b, "{\"summary\":");
		hw_ops_buf_append_json_str(&b, err_msg);
		hw_buf_append_u8(&b, '}');
	} else {
		hw_ops_buf_append_str(&b, "null");
	}
	hw_ops_buf_append_str(&b, "\n}\n");
	write_file_atomic(jpath, buf_cstr(&b), hw_buf_avail(&b));
	hw_buf_free(&b);
}

static void append_job_log(const char *log_path, const char *line) {
	FILE *fp = fopen(log_path, "a");
	if (!fp) return;
	char ts[32];
	iso_now(ts, sizeof(ts));
	fprintf(fp, "[%s] %s\n", ts, line);
	fclose(fp);
}

/* ---- Tool handlers --------------------------------------------------------------------------- */

int hw_tool_deploy(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *target = NULL, *mode = NULL, *domain = NULL, *worktree = NULL;
	hw_ops_json_get_str_alloc(args_json, "target", &target);
	hw_ops_json_get_str_alloc(args_json, "mode", &mode);
	hw_ops_json_get_str_alloc(args_json, "domain", &domain);
	hw_ops_json_get_str_alloc(args_json, "worktreePath", &worktree);
	int dry_run = hw_ops_json_get_bool(args_json, "dryRun", 0);
	int check_cfg = hw_ops_json_get_bool(args_json, "checkConfig", 0);
	int do_build = hw_ops_json_get_bool(args_json, "build", 1);
	int auto_rollback = hw_ops_json_get_bool(args_json, "autoRollback", 1);

	const deploy_target_spec *spec = find_deploy_target(target);
	if (!spec) {
		char msg[256];
		snprintf(msg, sizeof(msg), "Unknown or non-deployable target '%s'.", target ? target : "");
		write_deploy_err(out, "preflight", msg, err, err_cap);
		free(target);
		free(mode);
		free(domain);
		free(worktree);
		return 1;
	}
	const char *dmode = (mode && mode[0]) ? mode : spec->default_mode;
	if (strcmp(spec->kind, "cloak") == 0 && (!domain || !is_safe_token(domain))) {
		write_deploy_err(out, "preflight", "Target 'cloaks-fracital' requires a valid 'domain'.", err, err_cap);
		free(target);
		free(mode);
		free(domain);
		free(worktree);
		return 1;
	}

	const char *src_root = (worktree && worktree[0]) ? worktree : spec->repo;
	char jobs_dir[1024];
	if (hw_ops_deploy_jobs_dir(jobs_dir, sizeof(jobs_dir)) != 0 || ensure_dir_p(jobs_dir) != 0) {
		write_deploy_err(out, "init", "Failed to create jobs directory.", err, err_cap);
		free(target);
		free(mode);
		free(domain);
		free(worktree);
		return 1;
	}

	char job_id[64], log_path[1100], started[32], finished[32];
	generate_job_id(job_id, sizeof(job_id));
	snprintf(log_path, sizeof(log_path), "%s/%s.log", jobs_dir, job_id);
	iso_now(started, sizeof(started));
	long long t0 = now_ms();
	const char *kind = dry_run ? "deploy-dry-run" : "deploy";
	append_job_log(log_path, "Job started");
	save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "running", "preflight", 10, "Resolved target", started,
	              NULL, 0, log_path, NULL);

	if (dry_run) {
		iso_now(finished, sizeof(finished));
		long long dur = now_ms() - t0;
		char msg[256];
		snprintf(msg, sizeof(msg), "Dry-run plan ready for %s (%s)", spec->name, dmode);
		append_job_log(log_path, msg);
		save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "succeeded", "complete", 100, msg, started, finished,
		              dur, log_path, NULL);
		hw_ops_buf_append_str(out, "{\"ok\":true,\"jobId\":");
		hw_ops_buf_append_json_str(out, job_id);
		hw_ops_buf_append_str(out, ",\"target\":");
		hw_ops_buf_append_json_str(out, spec->name);
		hw_ops_buf_append_str(out, ",\"mode\":");
		hw_ops_buf_append_json_str(out, dmode);
		hw_ops_buf_append_str(out, ",\"dryRun\":true,\"sourceRoot\":");
		hw_ops_buf_append_json_str(out, src_root);
		hw_ops_buf_append_str(out, ",\"sync\":{\"ok\":true,\"dryRun\":true,\"action\":");
		hw_ops_buf_append_json_str(out, spec->kind);
		if (strcmp(spec->kind, "rsync") == 0) {
			hw_ops_buf_append_fmt(out, ",\"delete\":%s", spec->rsync_no_delete ? "false" : "true");
		} else if (strcmp(spec->kind, "cf-pages") == 0 && spec->cf_project) {
			hw_ops_buf_append_str(out, ",\"project\":");
			hw_ops_buf_append_json_str(out, spec->cf_project);
			hw_ops_buf_append_str(out, ",\"branch\":");
			hw_ops_buf_append_json_str(out, spec->cf_branch ? spec->cf_branch : "main");
		}
		hw_ops_buf_append_str(out, "},\"healthChecks\":[],\"verifyCheck\":null,\"rolledBack\":false,\"liveAt\":");
		hw_ops_buf_append_json_str(out, spec->health_url ? spec->health_url : "");
		hw_ops_buf_append_str(out, ",\"message\":");
		hw_ops_buf_append_json_str(out, msg);
		hw_ops_buf_append_fmt(out, ",\"durationMs\":%lld}\n", dur);
		free(target);
		free(mode);
		free(domain);
		free(worktree);
		return 0;
	}

	if (check_cfg || strcmp(spec->name, "holywisp") == 0) {
		hw_buf so, se;
		hw_buf_init(&so);
		hw_buf_init(&se);
		int rc = -1;
		long long dur = 0;
		hw_ops_ssh_run_default(hw_ops_edge_host(),
		                       "/opt/abulxt-wisp/holywisp -t --nginx-config /etc/holywisp/holywisp.conf", NULL, 15000,
		                       &so, &se, &rc, &dur, NULL);
		if (rc != 0) {
			iso_now(finished, sizeof(finished));
			const char *emsg = hw_buf_avail(&se) ? buf_cstr(&se) : "Edge config validation failed";
			append_job_log(log_path, emsg);
			save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "config-check", 60, emsg, started,
			              finished, now_ms() - t0, log_path, emsg);
			write_deploy_err(out, "config-check", emsg, err, err_cap);
			hw_buf_free(&so);
			hw_buf_free(&se);
			free(target);
			free(mode);
			free(domain);
			free(worktree);
			return 1;
		}
		hw_buf_free(&so);
		hw_buf_free(&se);
	}

	char deployed_sha[65] = {0};
	if (strcmp(spec->kind, "remote-binary") == 0 && spec->remote_path) {
		if (strcmp(spec->name, "holt") == 0 &&
		    (!spec->local_dir || strcmp(spec->local_dir, "build-c/libhw_holt.so") != 0)) {
			iso_now(finished, sizeof(finished));
			const char *emsg = "Stale holt deploy spec: expected build-c/libhw_holt.so, refusing deploy";
			append_job_log(log_path, emsg);
			save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "preflight", 15, emsg, started, finished,
			              now_ms() - t0, log_path, emsg);
			write_deploy_err(out, "preflight", emsg, err, err_cap);
			free(target);
			free(mode);
			free(domain);
			free(worktree);
			return 1;
		}
		int is_kr_server = (strcmp(spec->name, "kr-server") == 0);
		if (is_kr_server && do_build) {
			const char *build_argv[] = {
			    "env", "CARGO_TARGET_DIR=/tmp/kr-server-deploy", "cargo", "build", "--release", "--bin", "kr-server",
			    NULL};
			hw_buf bo, be;
			hw_buf_init(&bo);
			hw_buf_init(&be);
			int b_rc = -1;
			long long b_dur = 0;
			hw_ops_local_run(build_argv, src_root, NULL, 180000, &bo, &be, &b_rc, &b_dur);
			if (b_rc != 0) {
				iso_now(finished, sizeof(finished));
				const char *emsg = hw_buf_avail(&be) ? buf_cstr(&be) : "kr-server cargo release build failed";
				append_job_log(log_path, emsg);
				save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "build", 35, emsg, started, finished,
				              now_ms() - t0, log_path, emsg);
				write_deploy_err(out, "build", emsg, err, err_cap);
				hw_buf_free(&bo);
				hw_buf_free(&be);
				free(target);
				free(mode);
				free(domain);
				free(worktree);
				return 1;
			}
			hw_buf_free(&bo);
			hw_buf_free(&be);
		}
		char local_art[1024];
		if (spec->local_dir && spec->local_dir[0] == '/')
			snprintf(local_art, sizeof(local_art), "%s", spec->local_dir);
		else
			snprintf(local_art, sizeof(local_art), "%s/%s", src_root, spec->local_dir ? spec->local_dir : "");
		if (access(local_art, R_OK) != 0) {
			iso_now(finished, sizeof(finished));
			char emsg[1100];
			snprintf(emsg, sizeof(emsg), "Build artifact not found: %s", local_art);
			append_job_log(log_path, emsg);
			save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "backup-and-sync", 75, emsg, started,
			              finished, now_ms() - t0, log_path, emsg);
			write_deploy_err(out, "backup-and-sync", emsg, err, err_cap);
			free(target);
			free(mode);
			free(domain);
			free(worktree);
			return 1;
		}
		/* Compute local artifact sha256 before transfer and verify remote .new matches before swap. */
		char local_sha[65] = {0};
		{
			const char *sha_argv[] = {"sha256sum", local_art, NULL};
			hw_buf sho, she;
			hw_buf_init(&sho);
			hw_buf_init(&she);
			int s_rc = -1;
			long long s_dur = 0;
			if (hw_ops_local_run(sha_argv, NULL, NULL, 15000, &sho, &she, &s_rc, &s_dur) == 0 && s_rc == 0 &&
			    hw_buf_avail(&sho) >= 64) {
				memcpy(local_sha, buf_cstr(&sho), 64);
				local_sha[64] = '\0';
				memcpy(deployed_sha, local_sha, 65);
				char sha_line[1280];
				snprintf(sha_line, sizeof(sha_line), "artifact_sha256=%s artifact=%s dest=%s", local_sha, local_art,
				         spec->remote_path);
				append_job_log(log_path, sha_line);
			}
			hw_buf_free(&sho);
			hw_buf_free(&she);
		}
		char dest_arg[1024];
		snprintf(dest_arg, sizeof(dest_arg), "%s:%s.new", hw_ops_edge_host(), spec->remote_path);
		const char *scp_argv[] = {"scp", "-q", "-o", "BatchMode=yes", local_art, dest_arg, NULL};
		hw_buf so, se;
		hw_buf_init(&so);
		hw_buf_init(&se);
		int rc = -1;
		long long dur = 0;
		hw_ops_local_run(scp_argv, NULL, NULL, 120000, &so, &se, &rc, &dur);
		if (rc == 0) {
			hw_buf cmd;
			hw_buf_init(&cmd);
			hw_ops_buf_append_fmt(&cmd, "set -euo pipefail; DEST='%s'; ", spec->remote_path);
			if (local_sha[0]) {
				hw_ops_buf_append_fmt(&cmd,
				                      "RSHA=$(sha256sum \"${DEST}.new\" | awk '{print $1}'); "
				                      "if [ \"$RSHA\" != '%s' ]; then rm -f \"${DEST}.new\"; "
				                      "echo \"sha256 mismatch: remote=$RSHA local=%s\" >&2; exit 1; fi; ",
				                      local_sha, local_sha);
			}
			hw_ops_buf_append_str(&cmd, "cp -a \"$DEST\" \"${DEST}.prev\" 2>/dev/null || true; "
			                            "mv \"${DEST}.new\" \"$DEST\"; chmod 755 \"$DEST\"");
			if (is_kr_server) {
				hw_ops_buf_append_str(
				    &cmd,
				    "; cat <<'EOF' > /etc/systemd/system/kr-server.service\n"
				    "[Unit]\n"
				    "Description=Krunk In-House Game and Matchmaker Server (kr-server)\n"
				    "After=network.target\n\n"
				    "[Service]\n"
				    "Type=simple\n"
				    "ExecStart=/opt/abulxt-wisp/kr-server --bind 127.0.0.1:8084 --public-host coordinator.krunk.io --public-port 443 --region sss --tick-rate 20\n"
				    "Restart=always\n"
				    "RestartSec=2\n\n"
				    "[Install]\n"
				    "WantedBy=multi-user.target\n"
				    "EOF\n"
				    "systemctl daemon-reload; systemctl enable kr-server.service >/dev/null 2>&1 || true");
			}
			if (spec->restart_unit) {
				if (strcmp(spec->restart_unit, "abulxt-edge-wisp.service") == 0) {
					hw_ops_buf_append_str(&cmd, "; /usr/local/sbin/holywisp-zero-downtime-swap");
				} else {
					hw_ops_buf_append_fmt(&cmd, "; systemctl restart '%s'; systemctl is-active --quiet '%s'",
					                      spec->restart_unit, spec->restart_unit);
				}
			}
			if (is_kr_server) {
				hw_ops_buf_append_fmt(
				    &cmd,
				    "; sleep 1; if ! curl -sf --max-time 5 http://127.0.0.1:8084/health >/dev/null; then "
				    "%s"
				    "echo 'kr-server health check failed' >&2; exit 1; fi",
				    auto_rollback
				        ? "if [ -f \"${DEST}.prev\" ]; then mv \"${DEST}.prev\" \"$DEST\"; systemctl restart kr-server.service || true; fi; "
				        : "");
			}
			hw_buf_clear(&so);
			hw_buf_clear(&se);
			hw_ops_ssh_run_default(hw_ops_edge_host(), buf_cstr(&cmd), NULL, 120000, &so, &se, &rc, &dur, NULL);
			hw_buf_free(&cmd);
		}
		if (is_kr_server && do_build) {
			const char *rm_argv[] = {"rm", "-rf", "/tmp/kr-server-deploy", NULL};
			hw_buf ro, re;
			hw_buf_init(&ro);
			hw_buf_init(&re);
			int r_rc = 0;
			long long r_dur = 0;
			hw_ops_local_run(rm_argv, NULL, NULL, 15000, &ro, &re, &r_rc, &r_dur);
			hw_buf_free(&ro);
			hw_buf_free(&re);
		}
		if (rc != 0) {
			iso_now(finished, sizeof(finished));
			const char *emsg = hw_buf_avail(&se) ? buf_cstr(&se) : "Remote deploy failed";
			append_job_log(log_path, emsg);
			save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "backup-and-sync", 75, emsg, started,
			              finished, now_ms() - t0, log_path, emsg);
			write_deploy_err(out, "backup-and-sync", emsg, err, err_cap);
			hw_buf_free(&so);
			hw_buf_free(&se);
			free(target);
			free(mode);
			free(domain);
			free(worktree);
			return 1;
		}
		hw_buf_free(&so);
		hw_buf_free(&se);
	} else if (strcmp(spec->kind, "rsync") == 0 && spec->remote_path && spec->local_dir) {
		if (strcmp(spec->name, "vibestudio-runtime") == 0 && do_build) {
			const char *build_argv[] = {"node", "tooling/vibestudio/build-runtime.mjs", NULL};
			hw_buf bo, be;
			hw_buf_init(&bo);
			hw_buf_init(&be);
			int b_rc = -1;
			long long b_dur = 0;
			hw_ops_local_run(build_argv, src_root, NULL, 180000, &bo, &be, &b_rc, &b_dur);
			if (hw_buf_avail(&bo)) append_job_log(log_path, buf_cstr(&bo));
			if (b_rc != 0) {
				iso_now(finished, sizeof(finished));
				const char *emsg = hw_buf_avail(&be) ? buf_cstr(&be) : "vibestudio-runtime build failed";
				append_job_log(log_path, emsg);
				save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "build", 35, emsg, started, finished,
				              now_ms() - t0, log_path, emsg);
				write_deploy_err(out, "build", emsg, err, err_cap);
				hw_buf_free(&bo);
				hw_buf_free(&be);
				free(target);
				free(mode);
				free(domain);
				free(worktree);
				return 1;
			}
			hw_buf_free(&bo);
			hw_buf_free(&be);
		}
		char local_dir[1024], remote_dest[1024];
		if (spec->local_dir[0] == '/')
			snprintf(local_dir, sizeof(local_dir), "%s/", spec->local_dir);
		else
			snprintf(local_dir, sizeof(local_dir), "%s/%s/", src_root, spec->local_dir);
		snprintf(remote_dest, sizeof(remote_dest), "%s:%s/", hw_ops_edge_host(), spec->remote_path);
		const char *rs_argv[10];
		build_rsync_argv(spec, local_dir, remote_dest, rs_argv, sizeof(rs_argv) / sizeof(rs_argv[0]));
		hw_buf ro, re;
		hw_buf_init(&ro);
		hw_buf_init(&re);
		int rc = -1;
		long long dur = 0;
		hw_ops_local_run(rs_argv, NULL, NULL, 120000, &ro, &re, &rc, &dur);
		if (hw_buf_avail(&ro)) append_job_log(log_path, buf_cstr(&ro));
		if (rc != 0) {
			iso_now(finished, sizeof(finished));
			const char *emsg = hw_buf_avail(&re) ? buf_cstr(&re) : "rsync deploy failed";
			append_job_log(log_path, emsg);
			save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "sync", 75, emsg, started, finished,
			              now_ms() - t0, log_path, emsg);
			write_deploy_err(out, "sync", emsg, err, err_cap);
			hw_buf_free(&ro);
			hw_buf_free(&re);
			free(target);
			free(mode);
			free(domain);
			free(worktree);
			return 1;
		}
		hw_buf_free(&ro);
		hw_buf_free(&re);
		if (strcmp(spec->name, "cantseegravity") == 0) {
			/* Deploy Astro SSR server alongside static web and restart cantseegravity-ssr.service. */
			char ssr_local[1024], ssr_remote[1024];
			snprintf(ssr_local, sizeof(ssr_local), "%s/dist/server/", src_root);
			snprintf(ssr_remote, sizeof(ssr_remote), "%s:/srv/cantseegravity/server/", hw_ops_edge_host());
			if (access(ssr_local, R_OK | X_OK) != 0) {
				iso_now(finished, sizeof(finished));
				char emsg[1100];
				snprintf(emsg, sizeof(emsg), "SSR artifact directory not found: %s", ssr_local);
				append_job_log(log_path, emsg);
				save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "sync-ssr", 80, emsg, started,
				              finished, now_ms() - t0, log_path, emsg);
				write_deploy_err(out, "sync-ssr", emsg, err, err_cap);
				free(target);
				free(mode);
				free(domain);
				free(worktree);
				return 1;
			}
			hw_buf sso, sse;
			hw_buf_init(&sso);
			hw_buf_init(&sse);
			int s_rc = -1;
			long long s_dur = 0;
			hw_ops_ssh_run_default(hw_ops_edge_host(), "mkdir -p /srv/cantseegravity/server", NULL, 15000, &sso, &sse,
			                       &s_rc, &s_dur, NULL);
			if (s_rc == 0) {
				const char *ssr_argv[] = {"rsync",   "-az",      "--delete", "--stats", "-e", "ssh -o BatchMode=yes",
				                          ssr_local, ssr_remote, NULL};
				hw_buf_clear(&sso);
				hw_buf_clear(&sse);
				hw_ops_local_run(ssr_argv, NULL, NULL, 120000, &sso, &sse, &s_rc, &s_dur);
				if (hw_buf_avail(&sso)) append_job_log(log_path, buf_cstr(&sso));
			}
			if (s_rc == 0) {
				hw_buf_clear(&sso);
				hw_buf_clear(&sse);
				hw_ops_ssh_run_default(hw_ops_edge_host(),
				                       "set -euo pipefail; "
				                       "install -m 0644 /srv/cantseegravity/server/cantseegravity-ssr.service "
				                       "/etc/systemd/system/cantseegravity-ssr.service; "
				                       "systemctl daemon-reload; "
				                       "systemctl enable cantseegravity-ssr.service >/dev/null 2>&1 || true; "
				                       "systemctl restart cantseegravity-ssr.service; "
				                       "systemctl is-active --quiet cantseegravity-ssr.service; "
				                       "sleep 1; "
				                       "curl -sf --max-time 5 http://127.0.0.1:23104/health >/dev/null",
				                       NULL, 60000, &sso, &sse, &s_rc, &s_dur, NULL);
			}
			if (s_rc != 0) {
				iso_now(finished, sizeof(finished));
				const char *emsg = hw_buf_avail(&sse) ? buf_cstr(&sse) : "cantseegravity SSR deploy failed";
				append_job_log(log_path, emsg);
				save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "sync-ssr", 85, emsg, started,
				              finished, now_ms() - t0, log_path, emsg);
				write_deploy_err(out, "sync-ssr", emsg, err, err_cap);
				hw_buf_free(&sso);
				hw_buf_free(&sse);
				free(target);
				free(mode);
				free(domain);
				free(worktree);
				return 1;
			}
			hw_buf_free(&sso);
			hw_buf_free(&sse);
		}
	} else if (strcmp(spec->kind, "cf-pages") == 0 && spec->cf_project && spec->local_dir) {
		char local_dir[1024];
		if (spec->local_dir[0] == '/')
			snprintf(local_dir, sizeof(local_dir), "%s", spec->local_dir);
		else
			snprintf(local_dir, sizeof(local_dir), "%s/%s", src_root, spec->local_dir);
		struct stat st_dir;
		if (stat(local_dir, &st_dir) != 0 || !S_ISDIR(st_dir.st_mode)) {
			iso_now(finished, sizeof(finished));
			char emsg[1100];
			snprintf(emsg, sizeof(emsg), "Build artifact directory not found: %s", local_dir);
			append_job_log(log_path, emsg);
			save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "sync", 75, emsg, started, finished,
			              now_ms() - t0, log_path, emsg);
			write_deploy_err(out, "sync", emsg, err, err_cap);
			free(target);
			free(mode);
			free(domain);
			free(worktree);
			return 1;
		}
		const char *branch = (spec->cf_branch && spec->cf_branch[0]) ? spec->cf_branch : "main";
		char a_cf[] = "cf";
		char a_pages[] = "pages";
		char a_proj[] = "--project";
		char a_branch[] = "--branch";
		char proj_buf[256], branch_buf[128];
		snprintf(proj_buf, sizeof(proj_buf), "%s", spec->cf_project);
		snprintf(branch_buf, sizeof(branch_buf), "%s", branch);
		char *cf_argv[] = {a_cf, a_pages, local_dir, a_proj, proj_buf, a_branch, branch_buf, NULL};

		int pfd[2];
		if (pipe(pfd) != 0) {
			iso_now(finished, sizeof(finished));
			const char *emsg = "pipe failed launching Cloudflare Pages deploy";
			append_job_log(log_path, emsg);
			save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "sync", 75, emsg, started, finished,
			              now_ms() - t0, log_path, emsg);
			write_deploy_err(out, "sync", emsg, err, err_cap);
			free(target);
			free(mode);
			free(domain);
			free(worktree);
			return 1;
		}
		pid_t pid = fork();
		if (pid < 0) {
			close(pfd[0]);
			close(pfd[1]);
			iso_now(finished, sizeof(finished));
			const char *emsg = "fork failed launching Cloudflare Pages deploy";
			append_job_log(log_path, emsg);
			save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "sync", 75, emsg, started, finished,
			              now_ms() - t0, log_path, emsg);
			write_deploy_err(out, "sync", emsg, err, err_cap);
			free(target);
			free(mode);
			free(domain);
			free(worktree);
			return 1;
		}
		if (pid == 0) {
			close(pfd[0]);
			if (dup2(pfd[1], STDOUT_FILENO) < 0) _exit(127);
			if (dup2(pfd[1], STDERR_FILENO) < 0) _exit(127);
			close(pfd[1]);
			int rc = hw_hnpm_cf_cli(7, cf_argv);
			fflush(stdout);
			fflush(stderr);
			_exit(rc == 0 ? 0 : 1);
		}
		close(pfd[1]);
		hw_buf raw;
		hw_buf_init(&raw);
		char chunk[4096];
		for (;;) {
			ssize_t n = read(pfd[0], chunk, sizeof(chunk));
			if (n > 0) {
				(void)hw_buf_append(&raw, chunk, (size_t)n);
			} else if (n == 0) {
				break;
			} else if (errno != EINTR) {
				break;
			}
		}
		close(pfd[0]);
		int st = 0;
		while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
		}
		int cf_rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
		const char *cf_out = buf_cstr(&raw);
		if (cf_out[0]) append_job_log(log_path, cf_out);
		if (cf_rc != 0) {
			iso_now(finished, sizeof(finished));
			const char *emsg = cf_out[0] ? cf_out : "Cloudflare Pages deploy failed";
			save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "sync", 75, emsg, started, finished,
			              now_ms() - t0, log_path, emsg);
			write_deploy_err(out, "sync", emsg, err, err_cap);
			hw_buf_free(&raw);
			free(target);
			free(mode);
			free(domain);
			free(worktree);
			return 1;
		}
		hw_buf_free(&raw);
	} else {
		iso_now(finished, sizeof(finished));
		char emsg[256];
		snprintf(emsg, sizeof(emsg), "Deploy kind '%s' for target '%s' is not implemented.", spec->kind, spec->name);
		append_job_log(log_path, emsg);
		save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "failed", "sync", 50, emsg, started, finished,
		              now_ms() - t0, log_path, emsg);
		write_deploy_err(out, "sync", emsg, err, err_cap);
		free(target);
		free(mode);
		free(domain);
		free(worktree);
		return 1;
	}

	iso_now(finished, sizeof(finished));
	long long total_dur = now_ms() - t0;
	char msg[384];
	if (deployed_sha[0])
		snprintf(msg, sizeof(msg), "%s deploy succeeded in %lldms (sha256=%.12s)", spec->name, total_dur, deployed_sha);
	else
		snprintf(msg, sizeof(msg), "%s deploy succeeded in %lldms", spec->name, total_dur);
	append_job_log(log_path, msg);
	save_job_json(jobs_dir, job_id, kind, spec->name, dmode, "succeeded", "complete", 100, msg, started, finished,
	              total_dur, log_path, NULL);
	hw_ops_buf_append_str(out, "{\"ok\":true,\"dryRun\":false,\"jobId\":");
	hw_ops_buf_append_json_str(out, job_id);
	hw_ops_buf_append_str(out, ",\"target\":");
	hw_ops_buf_append_json_str(out, spec->name);
	hw_ops_buf_append_str(out, ",\"mode\":");
	hw_ops_buf_append_json_str(out, dmode);
	if (deployed_sha[0]) {
		hw_ops_buf_append_str(out, ",\"artifactSha256\":");
		hw_ops_buf_append_json_str(out, deployed_sha);
	}
	hw_ops_buf_append_fmt(out, ",\"durationMs\":%lld,\"message\":", total_dur);
	hw_ops_buf_append_json_str(out, msg);
	hw_ops_buf_append_str(out, "}\n");
	free(target);
	free(mode);
	free(domain);
	free(worktree);
	return 0;
}

int hw_tool_deploy_status(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *job_id = NULL;
	hw_ops_json_get_str_alloc(args_json, "jobId", &job_id);
	int log_lines = hw_ops_json_get_int(args_json, "logLines", 50);
	if (log_lines < 0) log_lines = 0;

	if (!job_id || !is_safe_job_id(job_id)) {
		char msg[256];
		snprintf(msg, sizeof(msg), "Unknown jobId '%s'", job_id ? job_id : "");
		hw_ops_buf_append_str(out, "{\"ok\":false,\"error\":");
		hw_ops_buf_append_json_str(out, msg);
		hw_ops_buf_append_str(out, "}\n");
		if (err) snprintf(err, err_cap, "%s", msg);
		free(job_id);
		return 1;
	}

	char jobs_dir[1024], jpath[1100], lpath[1100];
	hw_ops_deploy_jobs_dir(jobs_dir, sizeof(jobs_dir));
	snprintf(jpath, sizeof(jpath), "%s/%s.json", jobs_dir, job_id);
	snprintf(lpath, sizeof(lpath), "%s/%s.log", jobs_dir, job_id);

	hw_buf jbuf;
	hw_buf_init(&jbuf);
	if (read_file_buf(jpath, &jbuf) != 0) {
		char msg[256];
		snprintf(msg, sizeof(msg), "Unknown jobId '%s'", job_id);
		hw_ops_buf_append_str(out, "{\"ok\":false,\"error\":");
		hw_ops_buf_append_json_str(out, msg);
		hw_ops_buf_append_str(out, "}\n");
		if (err) snprintf(err, err_cap, "%s", msg);
		hw_buf_free(&jbuf);
		free(job_id);
		return 1;
	}

	/* Splice existing job object keys under {"ok":true, ..., "logTail":[...]}. */
	const char *raw = buf_cstr(&jbuf);
	const char *open = strchr(raw, '{');
	const char *close = strrchr(raw, '}');
	hw_ops_buf_append_str(out, "{\"ok\":true");
	if (open && close && close > open + 1) {
		const char *inner = open + 1;
		while (inner < close && isspace((unsigned char)*inner)) inner++;
		if (inner < close) {
			hw_buf_append_u8(out, ',');
			hw_buf_append(out, inner, (size_t)(close - inner));
		}
	}
	hw_ops_buf_append_str(out, ",\"logTail\":[");
	if (log_lines > 0) {
		hw_buf lbuf;
		hw_buf_init(&lbuf);
		if (read_file_buf(lpath, &lbuf) == 0 && hw_buf_avail(&lbuf) > 0) {
			const char *lraw = buf_cstr(&lbuf);
			int total = 0;
			for (const char *p = lraw; *p; p++) {
				if (*p == '\n') total++;
			}
			int len_raw = (int)strlen(lraw);
			if (len_raw > 0 && lraw[len_raw - 1] != '\n') total++;
			int skip = total > log_lines ? total - log_lines : 0;
			int idx = 0, first = 1;
			const char *p = lraw;
			while (*p) {
				const char *nl = strchr(p, '\n');
				size_t ll = nl ? (size_t)(nl - p) : strlen(p);
				if (ll > 0) {
					if (idx >= skip) {
						char *line = malloc(ll + 1);
						if (line) {
							memcpy(line, p, ll);
							line[ll] = '\0';
							if (!first) hw_buf_append_u8(out, ',');
							first = 0;
							hw_ops_buf_append_json_str(out, line);
							free(line);
						}
					}
					idx++;
				}
				p = nl ? nl + 1 : p + ll;
			}
		}
		hw_buf_free(&lbuf);
	}
	hw_ops_buf_append_str(out, "]}\n");
	hw_buf_free(&jbuf);
	free(job_id);
	return 0;
}

typedef struct job_summary {
	char *job_id;
	char *kind;
	char *target;
	char *mode;
	char *status;
	char *stage;
	char *started_at;
	char *finished_at;
	char *message;
	int duration_ms;
} job_summary;

static void free_job_summary(job_summary *j) {
	free(j->job_id);
	free(j->kind);
	free(j->target);
	free(j->mode);
	free(j->status);
	free(j->stage);
	free(j->started_at);
	free(j->finished_at);
	free(j->message);
}

static int cmp_job_desc(const void *a, const void *b) {
	const job_summary *ja = (const job_summary *)a;
	const job_summary *jb = (const job_summary *)b;
	const char *sa = ja->started_at ? ja->started_at : "";
	const char *sb = jb->started_at ? jb->started_at : "";
	return strcmp(sb, sa);
}

int hw_tool_deploy_list(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	(void)err;
	(void)err_cap;
	int limit = hw_ops_json_get_int(args_json, "limit", 20);
	if (limit < 0) limit = 20;

	char jobs_dir[1024];
	hw_ops_deploy_jobs_dir(jobs_dir, sizeof(jobs_dir));
	(void)ensure_dir_p(jobs_dir);

	job_summary *items = NULL;
	size_t count = 0, cap = 0;

	DIR *d = opendir(jobs_dir);
	if (d) {
		struct dirent *ent;
		while ((ent = readdir(d)) != NULL) {
			size_t n = strlen(ent->d_name);
			if (n <= 5 || strcmp(ent->d_name + n - 5, ".json") != 0) continue;
			char full[1400];
			snprintf(full, sizeof(full), "%s/%s", jobs_dir, ent->d_name);
			hw_buf jb;
			hw_buf_init(&jb);
			if (read_file_buf(full, &jb) == 0 && hw_buf_avail(&jb) > 0) {
				const char *raw = buf_cstr(&jb);
				if (count == cap) {
					size_t ncap = cap ? cap * 2 : 16;
					job_summary *ni = realloc(items, ncap * sizeof(*ni));
					if (!ni) {
						hw_buf_free(&jb);
						break;
					}
					items = ni;
					cap = ncap;
				}
				job_summary *j = &items[count];
				memset(j, 0, sizeof(*j));
				hw_ops_json_get_str_alloc(raw, "jobId", &j->job_id);
				hw_ops_json_get_str_alloc(raw, "kind", &j->kind);
				hw_ops_json_get_str_alloc(raw, "target", &j->target);
				hw_ops_json_get_str_alloc(raw, "mode", &j->mode);
				hw_ops_json_get_str_alloc(raw, "status", &j->status);
				hw_ops_json_get_str_alloc(raw, "stage", &j->stage);
				hw_ops_json_get_str_alloc(raw, "startedAt", &j->started_at);
				hw_ops_json_get_str_alloc(raw, "finishedAt", &j->finished_at);
				hw_ops_json_get_str_alloc(raw, "message", &j->message);
				j->duration_ms = hw_ops_json_get_int(raw, "durationMs", 0);
				count++;
			}
			hw_buf_free(&jb);
		}
		closedir(d);
	}

	if (count > 1) qsort(items, count, sizeof(*items), cmp_job_desc);
	if ((size_t)limit < count) count = (size_t)limit;

	hw_ops_buf_append_str(out, "{\"ok\":true,\"jobs\":[");
	for (size_t i = 0; i < count; i++) {
		job_summary *j = &items[i];
		if (i > 0) hw_buf_append_u8(out, ',');
		hw_ops_buf_append_str(out, "{\"jobId\":");
		hw_ops_buf_append_json_str(out, j->job_id ? j->job_id : "");
		hw_ops_buf_append_str(out, ",\"kind\":");
		hw_ops_buf_append_json_str(out, j->kind ? j->kind : "");
		hw_ops_buf_append_str(out, ",\"target\":");
		hw_ops_buf_append_json_str(out, j->target ? j->target : "");
		hw_ops_buf_append_str(out, ",\"mode\":");
		hw_ops_buf_append_json_str(out, j->mode ? j->mode : "");
		hw_ops_buf_append_str(out, ",\"status\":");
		hw_ops_buf_append_json_str(out, j->status ? j->status : "");
		hw_ops_buf_append_str(out, ",\"stage\":");
		hw_ops_buf_append_json_str(out, j->stage ? j->stage : "");
		hw_ops_buf_append_fmt(out, ",\"durationMs\":%d,\"startedAt\":", j->duration_ms);
		hw_ops_buf_append_json_str(out, j->started_at ? j->started_at : "");
		hw_ops_buf_append_str(out, ",\"finishedAt\":");
		if (j->finished_at)
			hw_ops_buf_append_json_str(out, j->finished_at);
		else
			hw_ops_buf_append_str(out, "null");
		hw_ops_buf_append_str(out, ",\"message\":");
		hw_ops_buf_append_json_str(out, j->message ? j->message : "");
		hw_buf_append_u8(out, '}');
	}
	hw_ops_buf_append_str(out, "]}\n");
	for (size_t i = 0; i < cap && i < count; i++) free_job_summary(&items[i]);
	free(items);
	return 0;
}

int hw_tool_deploy_rollback(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *target = NULL, *mode = NULL;
	hw_ops_json_get_str_alloc(args_json, "target", &target);
	hw_ops_json_get_str_alloc(args_json, "mode", &mode);

	const deploy_target_spec *spec = find_deploy_target(target);
	if (!spec) {
		char msg[256];
		snprintf(msg, sizeof(msg), "Unknown project '%s'.", target ? target : "");
		write_deploy_err(out, "rollback", msg, err, err_cap);
		free(target);
		free(mode);
		return 1;
	}
	if (strcmp(spec->kind, "remote-binary") != 0 && strcmp(spec->kind, "rsync-release") != 0) {
		write_deploy_err(out, "rollback",
		                 "Rollback is supported for remote-binary and rsync-release targets (e.g. holywisp, "
		                 "powermouse/so, vibeos/web).",
		                 err, err_cap);
		free(target);
		free(mode);
		return 1;
	}
	const char *dmode = (mode && mode[0]) ? mode : spec->default_mode;

	hw_buf cmd, so, se;
	hw_buf_init(&cmd);
	hw_buf_init(&so);
	hw_buf_init(&se);
	int rc = -1;
	long long dur = 0;
	char restored_from[512] = "";

	if (strcmp(spec->kind, "rsync-release") == 0) {
		hw_ops_buf_append_fmt(
		    &cmd,
		    "set -euo pipefail\nBASE='%s'\ntest -f \"$BASE/.prev_release\"\n"
		    "PREV_REL=$(cat \"$BASE/.prev_release\")\n"
		    "test -n \"$PREV_REL\" && test -d \"$BASE/releases/$PREV_REL\"\n"
		    "if [ -L \"$BASE/current\" ]; then basename \"$(readlink -f \"$BASE/current\")\" > "
		    "\"$BASE/.prev_release.next\"; fi\n"
		    "ln -sfn \"releases/$PREV_REL\" \"$BASE/current.new\"\n"
		    "mv -Tf \"$BASE/current.new\" \"$BASE/current\"\n"
		    "if [ -f \"$BASE/.prev_release.next\" ]; then mv \"$BASE/.prev_release.next\" \"$BASE/.prev_release\"; "
		    "fi\nsystemctl kill -s HUP abulxt-edge-wisp.service\n"
		    "systemctl is-active --quiet abulxt-edge-wisp.service\nprintf \"%%s\" \"$PREV_REL\"",
		    spec->release_base);
		hw_ops_ssh_run_default(hw_ops_edge_host(), buf_cstr(&cmd), NULL, 25000, &so, &se, &rc, &dur, NULL);
		snprintf(restored_from, sizeof(restored_from), "%s/releases/%s", spec->release_base, buf_cstr(&so));
	} else {
		hw_ops_buf_append_fmt(&cmd,
		                      "set -euo pipefail\nPREV='%s.prev'\nDEST='%s'\ntest -f \"$PREV\"\nmv \"$PREV\" "
		                      "\"$DEST\"",
		                      spec->remote_path, spec->remote_path);
		if (spec->restart_unit) {
			if (strcmp(spec->restart_unit, "abulxt-edge-wisp.service") == 0) {
				hw_ops_buf_append_str(&cmd, "\n/usr/local/sbin/holywisp-zero-downtime-swap");
			} else {
				hw_ops_buf_append_fmt(&cmd, "\nsystemctl restart '%s'\nsystemctl is-active --quiet '%s'",
				                      spec->restart_unit, spec->restart_unit);
			}
		}
		hw_ops_ssh_run_default(hw_ops_edge_host(), buf_cstr(&cmd), NULL, 120000, &so, &se, &rc, &dur, NULL);
		snprintf(restored_from, sizeof(restored_from), "%s.prev", spec->remote_path);
	}
	hw_buf_free(&cmd);

	if (rc != 0) {
		const char *msg = hw_buf_avail(&se) ? buf_cstr(&se) : "Rollback failed";
		write_deploy_err(out, "rollback", msg, err, err_cap);
		hw_buf_free(&so);
		hw_buf_free(&se);
		free(target);
		free(mode);
		return 1;
	}
	hw_ops_buf_append_str(out, "{\"ok\":true,\"target\":");
	hw_ops_buf_append_json_str(out, spec->name);
	hw_ops_buf_append_str(out, ",\"mode\":");
	hw_ops_buf_append_json_str(out, dmode);
	hw_ops_buf_append_str(out, ",\"restoredFrom\":");
	hw_ops_buf_append_json_str(out, restored_from);
	hw_ops_buf_append_str(out, ",\"healthChecks\":[]}\n");
	hw_buf_free(&so);
	hw_buf_free(&se);
	free(target);
	free(mode);
	return 0;
}

int hw_tool_pm_deploy(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *out_dir = NULL;
	hw_ops_json_get_str_alloc(args_json, "outDir", &out_dir);
	int dry_run = hw_ops_json_get_bool(args_json, "dryRun", 0);

	if (out_dir && out_dir[0]) {
		for (const char *p = out_dir; *p; p++) {
			unsigned char c = (unsigned char)*p;
			if (!isalnum(c) && c != '/' && c != '.' && c != '_' && c != '-') {
				write_deploy_err(out, "pm-deploy", "Invalid outDir path.", err, err_cap);
				free(out_dir);
				return 1;
			}
		}
	}

	const char *bin = "holywisp";
	if (access("/home/dev/.local/bin/holywisp", X_OK) == 0)
		bin = "/home/dev/.local/bin/holywisp";
	else if (access("/home/dev/src/holyWisp/build/release/holywisp", X_OK) == 0)
		bin = "/home/dev/src/holyWisp/build/release/holywisp";

	const char *argv[5];
	int ac = 0;
	argv[ac++] = bin;
	argv[ac++] = "pm-deploy";
	if (out_dir && out_dir[0]) argv[ac++] = out_dir;
	if (dry_run) argv[ac++] = "--dry-run";
	argv[ac] = NULL;

	hw_buf so, se;
	hw_buf_init(&so);
	hw_buf_init(&se);
	int rc = -1;
	long long dur = 0;
	hw_ops_local_run(argv, NULL, NULL, 180000, &so, &se, &rc, &dur);
	free(out_dir);

	const char *raw_out = buf_cstr(&so);
	const char *raw_err = buf_cstr(&se);
	const char *last_brace = strrchr(raw_out, '{');
	const char *end_brace = strrchr(raw_out, '}');
	if (last_brace && end_brace && end_brace > last_brace) {
		hw_buf_append(out, last_brace, (size_t)(end_brace - last_brace));
		hw_ops_buf_append_fmt(out, ",\"durationMs\":%lld}\n", dur);
	} else {
		hw_ops_buf_append_fmt(out, "{\"ok\":%s,\"engine\":\"c11\",\"stdout\":", rc == 0 ? "true" : "false");
		hw_ops_buf_append_json_str(out, raw_out);
		if (raw_err && raw_err[0]) {
			hw_ops_buf_append_str(out, ",\"error\":");
			hw_ops_buf_append_json_str(out, raw_err);
			if (err) snprintf(err, err_cap, "%s", raw_err);
		}
		hw_ops_buf_append_fmt(out, ",\"durationMs\":%lld}\n", dur);
	}
	hw_buf_free(&so);
	hw_buf_free(&se);
	return rc == 0 ? 0 : 1;
}

extern int hw_hnpm_cf_cli(int argc, char **argv);

#define HW_PM_PAGES_PROJECT "pm-eli-gift"
#define HW_PM_PAGES_ACCOUNT "b8f73a75c87e179944b503ca5450860c"

static int pm_is_safe_slug(const char *s) {
	if (!s || !s[0]) return 0;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (!isalnum(c) && c != '-' && c != '_' && c != '.') return 0;
	}
	return 1;
}

static int run_pm_cf_cli_captured(int argc, char **argv, hw_buf *out, char *err, size_t err_cap) {
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	int pfd[2];
	if (pipe(pfd) != 0) {
		write_deploy_err(out, "pm-deploy", "pipe failed", err, err_cap);
		return 1;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		write_deploy_err(out, "pm-deploy", "fork failed", err, err_cap);
		return 1;
	}
	if (pid == 0) {
		close(pfd[0]);
		if (dup2(pfd[1], STDOUT_FILENO) < 0) _exit(127);
		if (dup2(pfd[1], STDERR_FILENO) < 0) _exit(127);
		close(pfd[1]);
		int rc = hw_hnpm_cf_cli(argc, argv);
		fflush(stdout);
		fflush(stderr);
		_exit(rc == 0 ? 0 : 1);
	}
	close(pfd[1]);
	hw_buf raw;
	hw_buf_init(&raw);
	char chunk[4096];
	for (;;) {
		ssize_t n = read(pfd[0], chunk, sizeof(chunk));
		if (n > 0) {
			(void)hw_buf_append(&raw, chunk, (size_t)n);
		} else if (n == 0) {
			break;
		} else if (errno != EINTR) {
			break;
		}
	}
	close(pfd[0]);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
	}
	int exit_code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
	clock_gettime(CLOCK_MONOTONIC, &t1);
	long long dur = (long long)(t1.tv_sec - t0.tv_sec) * 1000LL + (long long)(t1.tv_nsec - t0.tv_nsec) / 1000000LL;
	if (dur < 0) dur = 0;

	const char *text = buf_cstr(&raw);
	const char *first_obj = text ? strchr(text, '{') : NULL;
	const char *end_brace = text ? strrchr(text, '}') : NULL;
	if (first_obj && end_brace && end_brace > first_obj) {
		hw_buf_append(out, first_obj, (size_t)(end_brace - first_obj));
		hw_ops_buf_append_fmt(out, ",\"durationMs\":%lld}\n", dur);
	} else {
		hw_ops_buf_append_fmt(out, "{\"ok\":%s,\"engine\":\"c11\",\"durationMs\":%lld,\"error\":",
		                      exit_code == 0 ? "true" : "false", dur);
		hw_ops_buf_append_json_str(out, text ? text : "");
		hw_ops_buf_append_str(out, "}\n");
	}
	if (exit_code != 0 && err && err_cap > 0) {
		snprintf(err, err_cap, "%s", (text && text[0]) ? text : "Cloudflare Pages query failed");
	}
	hw_buf_free(&raw);
	return exit_code == 0 ? 0 : 1;
}

int hw_tool_pm_deploy_status(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *dep_id = NULL, *project = NULL, *account = NULL;
	hw_ops_json_get_str_alloc(args_json, "deploymentId", &dep_id);
	if (!dep_id || !dep_id[0]) {
		free(dep_id);
		dep_id = NULL;
		hw_ops_json_get_str_alloc(args_json, "id", &dep_id);
	}
	hw_ops_json_get_str_alloc(args_json, "project", &project);
	hw_ops_json_get_str_alloc(args_json, "accountId", &account);

	const char *use_proj = (project && project[0]) ? project : HW_PM_PAGES_PROJECT;
	const char *use_acct = (account && account[0]) ? account : HW_PM_PAGES_ACCOUNT;
	if (!pm_is_safe_slug(use_proj) || !pm_is_safe_slug(use_acct) || (dep_id && dep_id[0] && !pm_is_safe_slug(dep_id))) {
		write_deploy_err(out, "pm-deploy-status", "Invalid project, accountId, or deploymentId.", err, err_cap);
		free(dep_id);
		free(project);
		free(account);
		return 1;
	}

	char proj_buf[256], acct_buf[128], id_buf[128] = "";
	snprintf(proj_buf, sizeof(proj_buf), "%s", use_proj);
	snprintf(acct_buf, sizeof(acct_buf), "%s", use_acct);
	if (dep_id && dep_id[0]) snprintf(id_buf, sizeof(id_buf), "%s", dep_id);
	free(dep_id);
	free(project);
	free(account);

	char *argv[10];
	int argc = 0;
	char a_cf[] = "cf";
	char a_op[] = "deployment-status";
	char a_proj[] = "--project";
	char a_acc[] = "--account";
	char a_id[] = "--id";
	argv[argc++] = a_cf;
	argv[argc++] = a_op;
	argv[argc++] = a_proj;
	argv[argc++] = proj_buf;
	argv[argc++] = a_acc;
	argv[argc++] = acct_buf;
	if (id_buf[0]) {
		argv[argc++] = a_id;
		argv[argc++] = id_buf;
	}
	argv[argc] = NULL;
	return run_pm_cf_cli_captured(argc, argv, out, err, err_cap);
}

int hw_tool_pm_deploy_list(const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	char *project = NULL, *account = NULL;
	hw_ops_json_get_str_alloc(args_json, "project", &project);
	hw_ops_json_get_str_alloc(args_json, "accountId", &account);
	int limit = hw_ops_json_get_int(args_json, "limit", 10);
	if (limit < 1) limit = 10;
	if (limit > 25) limit = 25;

	const char *use_proj = (project && project[0]) ? project : HW_PM_PAGES_PROJECT;
	const char *use_acct = (account && account[0]) ? account : HW_PM_PAGES_ACCOUNT;
	if (!pm_is_safe_slug(use_proj) || !pm_is_safe_slug(use_acct)) {
		write_deploy_err(out, "pm-deploy-list", "Invalid project or accountId.", err, err_cap);
		free(project);
		free(account);
		return 1;
	}

	char proj_buf[256], acct_buf[128], lim_buf[32];
	snprintf(proj_buf, sizeof(proj_buf), "%s", use_proj);
	snprintf(acct_buf, sizeof(acct_buf), "%s", use_acct);
	snprintf(lim_buf, sizeof(lim_buf), "%d", limit);
	free(project);
	free(account);

	char *argv[10];
	int argc = 0;
	char a_cf[] = "cf";
	char a_op[] = "deployments";
	char a_proj[] = "--project";
	char a_acc[] = "--account";
	char a_lim[] = "--limit";
	argv[argc++] = a_cf;
	argv[argc++] = a_op;
	argv[argc++] = a_proj;
	argv[argc++] = proj_buf;
	argv[argc++] = a_acc;
	argv[argc++] = acct_buf;
	argv[argc++] = a_lim;
	argv[argc++] = lim_buf;
	argv[argc] = NULL;
	return run_pm_cf_cli_captured(argc, argv, out, err, err_cap);
}

/* ---- Tool registration table ----------------------------------------------------------------- */

static const char *const SCHEMA_DEPLOY =
    "{\"name\":\"hw_deploy\",\"description\":\"Single-call build, test, config-validate, atomic edge deploy/rsync, and HTTP health verification with auto-rollback on binary/.so failures, MCP progress notifications, and optional agy-agents or HTTP webhook callbacks.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\",\"description\":\"Deploy target: holywisp, powermouse, vibeos, vibestudio-runtime, fracital, cloaks-fracital, kewl, holt, fg, wispbaby, abstractv2, kr-server.\"},\"mode\":{\"type\":\"string\",\"description\":\"Deploy mode (e.g. binary, so, web, quick, wasm, cli, snapshots, bundles, all, lite, spa, singlefile, canvas).\"},\"domain\":{\"type\":\"string\",\"description\":\"Domain name when target is cloaks-fracital.\"},\"worktreePath\":{\"type\":\"string\",\"description\":\"Optional worktree path to build and deploy from.\"},\"build\":{\"type\":\"boolean\",\"description\":\"Run build step before deploying (default true; false on dryRun unless explicitly set).\"},\"offloadHost\":{\"type\":\"string\",\"description\":\"Optional SSH build host (e.g. host-bench) when build=true.\"},\"test\":{\"type\":\"boolean\",\"description\":\"Run test suite before deploying (default false).\"},\"testTier\":{\"type\":\"string\",\"description\":\"Test suite tier when test=true: default or fast (skips slow e2e/flow/dns/abuse suites on holywisp).\"},\"checkConfig\":{\"type\":\"boolean\",\"description\":\"Run edge config validation before deploying (default true for holywisp).\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Preview transfer and stages without modifying edge (default false).\"},\"autoRollback\":{\"type\":\"boolean\",\"description\":\"Automatically restore .prev on failed health checks for binary/.so deploys (default true).\"},\"async\":{\"type\":\"boolean\",\"description\":\"Return jobId immediately while running in background (default false).\"},\"waitMs\":{\"type\":\"integer\",\"description\":\"Max ms to wait synchronously before auto-detaching with jobId (default 90000 when build/test is true; 0 disables).\"},\"callbackAgent\":{\"type\":\"string\",\"description\":\"Optional agy-agents conversation ID or title to notify with completion or error details.\"},\"callbackUrl\":{\"type\":\"string\",\"description\":\"Optional http(s) webhook URL for live JSON callbacks.\"},\"callbackOnStage\":{\"type\":\"boolean\",\"description\":\"Send callback notifications on every deploy stage as well as the final result (default false).\"}},\"required\":[\"target\"]}}";

static const char *const SCHEMA_DEPLOY_STATUS =
    "{\"name\":\"hw_deploy_status\",\"description\":\"Inspect a deploy job by jobId, including current stage, "
    "duration, diagnostics, and recent log lines.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"jobId\":{"
    "\"type\":\"string\",\"description\":\"Job ID returned by hw_deploy.\"},\"logLines\":{\"type\":\"integer\","
    "\"description\":\"Number of recent log lines to include (default 50).\"}},\"required\":[\"jobId\"]}}";

static const char *const SCHEMA_DEPLOY_LIST =
    "{\"name\":\"hw_deploy_list\",\"description\":\"List recent deploy jobs and their status/duration/errors.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"limit\":{\"type\":\"integer\",\"description\":\"Max jobs "
    "to return (default 20).\"}}}}";

static const char *const SCHEMA_DEPLOY_ROLLBACK =
    "{\"name\":\"hw_deploy_rollback\",\"description\":\"Restore the .prev backup binary or .so module on edge, "
    "restart abulxt-edge-wisp.service, and probe health URLs.\",\"inputSchema\":{\"type\":\"object\",\"properties\":"
    "{\"target\":{\"type\":\"string\",\"description\":\"Binary/.so target (holywisp, powermouse, holt, fg, kr-server).\"},"
    "\"mode\":{\"type\":\"string\",\"description\":\"Deploy mode (e.g. binary, so).\"}},\"required\":[\"target\"]}}";

static const char *const SCHEMA_PM_DEPLOY =
    "{\"name\":\"hw_pm_deploy\",\"description\":\"Build, verify, and deploy https://pm.eli.gift/ end-to-end in pure "
    "C11 via `holywisp pm-deploy` (pm-build -> pm-verify -> Cloudflare Pages deploy -> cleanup).\",\"inputSchema\":{"
    "\"type\":\"object\",\"properties\":{\"outDir\":{\"type\":\"string\",\"description\":\"Optional scratch build "
    "directory (default /tmp/pm-pages-dist).\"},\"dryRun\":{\"type\":\"boolean\",\"description\":\"Build and verify "
    "without uploading to Cloudflare Pages (default false).\"}}}}";

static const char *const SCHEMA_PM_DEPLOY_STATUS =
    "{\"name\":\"hw_pm_deploy_status\",\"description\":\"Inspect the status of a pm.eli.gift (pm-eli-gift) "
    "Cloudflare Pages deployment (by deploymentId, or the latest deployment when omitted).\",\"inputSchema\":{"
    "\"type\":\"object\",\"properties\":{\"deploymentId\":{\"type\":\"string\",\"description\":\"Optional Cloudflare "
    "Pages deployment ID (defaults to latest pm-eli-gift deployment).\"},\"project\":{\"type\":\"string\","
    "\"description\":\"Cloudflare Pages project name (default pm-eli-gift).\"},\"accountId\":{\"type\":\"string\","
    "\"description\":\"Optional Cloudflare account ID override.\"}}}}";

static const char *const SCHEMA_PM_DEPLOY_LIST =
    "{\"name\":\"hw_pm_deploy_list\",\"description\":\"List recent Cloudflare Pages deployments for pm.eli.gift "
    "(pm-eli-gift).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"limit\":{\"type\":\"integer\","
    "\"description\":\"Max deployments to return (default 10, max 25).\"},\"project\":{\"type\":\"string\","
    "\"description\":\"Cloudflare Pages project name (default pm-eli-gift).\"},\"accountId\":{\"type\":\"string\","
    "\"description\":\"Optional Cloudflare account ID override.\"}}}}";

static const char *const HW_OPS_DEPLOY_SCHEMAS[] = {
    SCHEMA_DEPLOY,    SCHEMA_DEPLOY_STATUS,    SCHEMA_DEPLOY_LIST,    SCHEMA_DEPLOY_ROLLBACK,
    SCHEMA_PM_DEPLOY, SCHEMA_PM_DEPLOY_STATUS, SCHEMA_PM_DEPLOY_LIST,
};

const char *const *hw_ops_deploy_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(HW_OPS_DEPLOY_SCHEMAS) / sizeof(HW_OPS_DEPLOY_SCHEMAS[0]);
	return HW_OPS_DEPLOY_SCHEMAS;
}

int hw_ops_deploy_register(hw_ops_deploy_reg_cb cb, void *ud) {
	if (!cb) return 0;
	cb("hw_deploy", SCHEMA_DEPLOY, hw_tool_deploy, ud);
	cb("hw_deploy_status", SCHEMA_DEPLOY_STATUS, hw_tool_deploy_status, ud);
	cb("hw_deploy_list", SCHEMA_DEPLOY_LIST, hw_tool_deploy_list, ud);
	cb("hw_deploy_rollback", SCHEMA_DEPLOY_ROLLBACK, hw_tool_deploy_rollback, ud);
	cb("hw_pm_deploy", SCHEMA_PM_DEPLOY, hw_tool_pm_deploy, ud);
	cb("hw_pm_deploy_status", SCHEMA_PM_DEPLOY_STATUS, hw_tool_pm_deploy_status, ud);
	cb("hw_pm_deploy_list", SCHEMA_PM_DEPLOY_LIST, hw_tool_pm_deploy_list, ud);
	return 7;
}

int hw_ops_deploy_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	char ebuf[512] = "";
	int rc = hw_ops_deploy_dispatch(tool_name, args_json, out, ebuf, sizeof(ebuf));
	if (rc < 0) return -2;
	if (is_error) *is_error = (rc != 0);
	return 0;
}

int hw_ops_deploy_dispatch(const char *tool_name, const char *args_json, hw_buf *out, char *err, size_t err_cap) {
	if (!tool_name) return -1;
	if (strcmp(tool_name, "hw_deploy") == 0) return hw_tool_deploy(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_deploy_status") == 0) return hw_tool_deploy_status(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_deploy_list") == 0) return hw_tool_deploy_list(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_deploy_rollback") == 0) return hw_tool_deploy_rollback(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_pm_deploy") == 0) return hw_tool_pm_deploy(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_pm_deploy_status") == 0) return hw_tool_pm_deploy_status(args_json, out, err, err_cap);
	if (strcmp(tool_name, "hw_pm_deploy_list") == 0) return hw_tool_pm_deploy_list(args_json, out, err, err_cap);
	return -1;
}
