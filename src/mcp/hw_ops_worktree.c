/*
 * src/mcp/hw_ops_worktree.c - Pure C11 implementation of hw_worktree_create,
 * hw_worktree_status, hw_worktree_sync, and hw_worktree_cleanup MCP tools.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include "hw_ops_worktree.h"

#include "hw_ops_dev.h"
#include "hw_ops_test.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/statvfs.h>

static const char *const HEAVY_BUILD_DIRS[] = {
    "target", "build", "dist", "dist-lite", "build-c", "build-c-release", "rust/stomp-edge/target", ".astro", ".next",
};

static void buf_puts(hw_buf *b, const char *s) {
	if (!b || !s) return;
	(void)hw_buf_append(b, s, strlen(s));
}

static void buf_printf(hw_buf *b, const char *fmt, ...) {
	if (!b || !fmt) return;
	char stack[1024];
	va_list ap, ap2;
	va_start(ap, fmt);
	va_copy(ap2, ap);
	int n = vsnprintf(stack, sizeof(stack), fmt, ap);
	va_end(ap);
	if (n < 0) {
		va_end(ap2);
		return;
	}
	if ((size_t)n < sizeof(stack)) {
		(void)hw_buf_append(b, stack, (size_t)n);
		va_end(ap2);
		return;
	}
	char *heap = malloc((size_t)n + 1);
	if (heap) {
		vsnprintf(heap, (size_t)n + 1, fmt, ap2);
		(void)hw_buf_append(b, heap, (size_t)n);
		free(heap);
	}
	va_end(ap2);
}

static void buf_nul(hw_buf *b) {
	if (!b) return;
	if (hw_buf_reserve(b, 1) == 0) b->data[b->len] = '\0';
}

static void trim_nl(char *s) {
	size_t n = strlen(s);
	while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
		s[--n] = '\0';
	}
}

static int path_exists(const char *p) {
	struct stat st;
	return p && p[0] && lstat(p, &st) == 0;
}

static int strcasestr_bool(const char *hay, const char *needle) {
	if (!hay || !needle || !needle[0]) return 0;
	size_t nl = strlen(needle);
	unsigned char n0 = (unsigned char)needle[0];
	unsigned char fl = (n0 >= 'A' && n0 <= 'Z') ? (unsigned char)(n0 + 32) : n0;
	for (const char *p = hay; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
		if (c == fl && strncasecmp(p, needle, nl) == 0) return 1;
	}
	return 0;
}

static int is_github2_url(const char *url) {
	return strcasestr_bool(url, "github2") || strcasestr_bool(url, "jail-github2");
}

static int get_disk_free_gb(const char *path) {
	struct statvfs sv;
	if (statvfs(path, &sv) != 0) return -1;
	unsigned long long avail = (unsigned long long)sv.f_bavail * (unsigned long long)sv.f_frsize;
	return (int)(avail / (1024ULL * 1024ULL * 1024ULL));
}

static int rm_rf(const char *path) {
	int dfd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (dfd < 0) {
		if (errno == ENOTDIR || errno == ELOOP) return unlink(path);
		return 0;
	}
	DIR *d = fdopendir(dfd);
	if (!d) {
		close(dfd);
		return -1;
	}
	size_t plen = strlen(path);
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		const char *nm = de->d_name;
		if (nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0'))) continue;
		size_t nlen = strlen(nm);
		if (plen + 1 + nlen >= 1024) continue;
		char child[1024];
		memcpy(child, path, plen);
		child[plen] = '/';
		memcpy(child + plen + 1, nm, nlen + 1);
		if (de->d_type == DT_DIR) {
			(void)rm_rf(child);
		} else if (de->d_type != DT_UNKNOWN) {
			(void)unlink(child);
		} else {
			struct stat st;
			if (lstat(child, &st) == 0) {
				if (S_ISDIR(st.st_mode))
					(void)rm_rf(child);
				else
					(void)unlink(child);
			}
		}
	}
	closedir(d);
	return rmdir(path);
}

static int du_mb(const char *path) {
	const char *argv[] = {"du", "-sm", path, NULL};
	hw_buf so, se;
	hw_buf_init(&so);
	hw_buf_init(&se);
	int ec = -1, sig = 0;
	uint64_t dur = 0;
	int rc = hw_dt_run_argv(argv, NULL, NULL, 10000ULL, &so, &se, &ec, &sig, &dur);
	int mb = 0;
	if (rc == 0 && so.data) mb = atoi((const char *)so.data);
	hw_buf_free(&so);
	hw_buf_free(&se);
	return mb;
}

static void mkdir_p(const char *dir) {
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s", dir);
	size_t n = strlen(tmp);
	if (n > 1 && tmp[n - 1] == '/') tmp[--n] = '\0';
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			(void)mkdir(tmp, 0755);
			*p = '/';
		}
	}
	(void)mkdir(tmp, 0755);
}

static int git_capture(const char *const *argv, uint64_t timeout_ms, hw_buf *so, hw_buf *se) {
	int ec = -1, sig = 0;
	uint64_t dur = 0;
	return hw_dt_run_argv(argv, NULL, NULL, timeout_ms, so, se, &ec, &sig, &dur);
}

static int inspect_wt_inner(const char *abs, hw_buf *fields_out, char *branch_out, size_t branch_cap, int *clean_out,
                            int *build_mb_out, int *rebase_out, char *conflicts_json_out, size_t conflicts_cap) {
	if (!path_exists(abs)) return -1;

	const char *st_argv[] = {"git", "-C", abs, "status", "--porcelain=v1", "-b", NULL};
	const char *rev_argv[] = {"git", "-C", abs, "rev-parse", "--short", "HEAD", NULL};
	const char *rem_argv[] = {"git", "-C", abs, "remote", "get-url", "origin", NULL};
	hw_buf st_so, st_se, rev_so, rev_se, rem_so, rem_se;
	hw_buf_init(&st_so);
	hw_buf_init(&st_se);
	hw_buf_init(&rev_so);
	hw_buf_init(&rev_se);
	hw_buf_init(&rem_so);
	hw_buf_init(&rem_se);

	int st_rc = git_capture(st_argv, 10000ULL, &st_so, &st_se);
	if (st_rc != 0) {
		hw_buf_free(&st_so);
		hw_buf_free(&st_se);
		hw_buf_free(&rev_so);
		hw_buf_free(&rev_se);
		hw_buf_free(&rem_so);
		hw_buf_free(&rem_se);
		return -2;
	}
	int rev_rc = git_capture(rev_argv, 5000ULL, &rev_so, &rev_se);
	int rem_rc = git_capture(rem_argv, 5000ULL, &rem_so, &rem_se);

	char head[64] = "";
	if (rev_rc == 0 && rev_so.data) {
		snprintf(head, sizeof(head), "%s", (const char *)rev_so.data);
		trim_nl(head);
	}
	char origin[512] = "";
	if (rem_rc == 0 && rem_so.data) {
		snprintf(origin, sizeof(origin), "%s", (const char *)rem_so.data);
		trim_nl(origin);
	}
	int origin_bad = origin[0] && is_github2_url(origin);

	// Parse porcelain status output.
	char branch[128] = "";
	int ahead = 0, behind = 0;
	int dirty_cnt = 0, untracked_cnt = 0, conflict_cnt = 0;
	hw_buf dirty_json, untracked_json, conflicts_json;
	hw_buf_init(&dirty_json);
	hw_buf_init(&untracked_json);
	hw_buf_init(&conflicts_json);
	buf_puts(&dirty_json, "[");
	buf_puts(&untracked_json, "[");
	buf_puts(&conflicts_json, "[");

	const char *p = st_so.data ? (const char *)st_so.data : "";
	int line_idx = 0;
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		if (len > 0) {
			char line[1024];
			size_t cl = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
			memcpy(line, p, cl);
			line[cl] = '\0';
			if (line_idx == 0 && strncmp(line, "## ", 3) == 0) {
				const char *bp = line + 3;
				size_t bo = 0;
				while (*bp && *bp != '.' && *bp != ' ' && bo + 1 < sizeof(branch)) branch[bo++] = *bp++;
				branch[bo] = '\0';
				const char *ah = strstr(line, "ahead ");
				if (ah) ahead = atoi(ah + 6);
				const char *bh = strstr(line, "behind ");
				if (bh) behind = atoi(bh + 7);
			} else if (cl >= 4) {
				char xy[3] = {line[0], line[1], '\0'};
				const char *file = line + 3;
				if (strcmp(xy, "??") == 0) {
					if (untracked_cnt < 60) {
						if (untracked_cnt > 0) buf_puts(&untracked_json, ",");
						hw_dt_buf_append_json_str(&untracked_json, file);
					}
					untracked_cnt++;
				} else {
					if (dirty_cnt < 60) {
						if (dirty_cnt > 0) buf_puts(&dirty_json, ",");
						buf_puts(&dirty_json, "{\"status\":");
						hw_dt_buf_append_json_str(&dirty_json, xy);
						buf_puts(&dirty_json, ",\"file\":");
						hw_dt_buf_append_json_str(&dirty_json, file);
						buf_puts(&dirty_json, "}");
					}
					dirty_cnt++;
					if (xy[0] == 'U' || xy[1] == 'U' || strcmp(xy, "AA") == 0 || strcmp(xy, "DD") == 0) {
						if (conflict_cnt > 0) buf_puts(&conflicts_json, ",");
						hw_dt_buf_append_json_str(&conflicts_json, file);
						conflict_cnt++;
					}
				}
			}
			line_idx++;
		}
		if (!nl) break;
		p = nl + 1;
	}
	buf_puts(&dirty_json, "]");
	buf_puts(&untracked_json, "]");
	buf_puts(&conflicts_json, "]");
	buf_nul(&dirty_json);
	buf_nul(&untracked_json);
	buf_nul(&conflicts_json);

	if (branch_out && branch_cap > 0) snprintf(branch_out, branch_cap, "%s", branch);
	if (clean_out) *clean_out = (dirty_cnt == 0 && untracked_cnt == 0);
	if (conflicts_json_out && conflicts_cap > 0) {
		snprintf(conflicts_json_out, conflicts_cap, "%s",
		         conflicts_json.data ? (const char *)conflicts_json.data : "[]");
	}

	// Resolve .git directory (file pointer for linked worktrees).
	char gitdir[640];
	snprintf(gitdir, sizeof(gitdir), "%s/.git", abs);
	struct stat gst;
	if (stat(gitdir, &gst) == 0 && S_ISREG(gst.st_mode)) {
		FILE *gf = fopen(gitdir, "r");
		if (gf) {
			char ptr[640] = "";
			if (fgets(ptr, sizeof(ptr), gf) && strncmp(ptr, "gitdir:", 7) == 0) {
				char *gp = ptr + 7;
				while (*gp == ' ' || *gp == '\t') gp++;
				trim_nl(gp);
				if (gp[0] == '/')
					snprintf(gitdir, sizeof(gitdir), "%s", gp);
				else
					snprintf(gitdir, sizeof(gitdir), "%s/%s", abs, gp);
			}
			fclose(gf);
		}
	}
	size_t gdlen = strlen(gitdir);
	char probe[700];
	int reb = 0, mrg = 0;
	if (gdlen + 16 < sizeof(probe)) {
		memcpy(probe, gitdir, gdlen);
		memcpy(probe + gdlen, "/rebase-merge", 14);
		reb = path_exists(probe);
		if (!reb) {
			memcpy(probe + gdlen, "/rebase-apply", 14);
			reb = path_exists(probe);
		}
		memcpy(probe + gdlen, "/MERGE_HEAD", 12);
		mrg = path_exists(probe);
	}
	if (rebase_out) *rebase_out = reb;

	int total_mb = 0;
	hw_buf bd_json;
	hw_buf_init(&bd_json);
	buf_puts(&bd_json, "{");
	int bd_cnt = 0;
	for (size_t i = 0; i < sizeof(HEAVY_BUILD_DIRS) / sizeof(HEAVY_BUILD_DIRS[0]); i++) {
		char sub[700];
		snprintf(sub, sizeof(sub), "%s/%s", abs, HEAVY_BUILD_DIRS[i]);
		if (!path_exists(sub)) continue;
		int mb = du_mb(sub);
		total_mb += mb;
		if (bd_cnt > 0) buf_puts(&bd_json, ",");
		hw_dt_buf_append_json_str(&bd_json, HEAVY_BUILD_DIRS[i]);
		buf_printf(&bd_json, ":%d", mb);
		bd_cnt++;
	}
	buf_puts(&bd_json, "}");
	buf_nul(&bd_json);
	if (build_mb_out) *build_mb_out = total_mb;

	buf_puts(fields_out, "\"path\":");
	hw_dt_buf_append_json_str(fields_out, abs);
	buf_puts(fields_out, ",\"head\":");
	if (head[0])
		hw_dt_buf_append_json_str(fields_out, head);
	else
		buf_puts(fields_out, "null");
	buf_puts(fields_out, ",\"branch\":");
	if (branch[0])
		hw_dt_buf_append_json_str(fields_out, branch);
	else
		buf_puts(fields_out, "null");
	buf_printf(fields_out,
	           ",\"ahead\":%d,\"behind\":%d,\"clean\":%s,\"dirtyCount\":%d,\"untrackedCount\":%d,\"conflictCount\":%d",
	           ahead, behind, (dirty_cnt == 0 && untracked_cnt == 0) ? "true" : "false", dirty_cnt, untracked_cnt,
	           conflict_cnt);
	buf_printf(fields_out, ",\"conflicts\":%s,\"dirtyFiles\":%s,\"untrackedFiles\":%s",
	           conflicts_json.data ? (const char *)conflicts_json.data : "[]",
	           dirty_json.data ? (const char *)dirty_json.data : "[]",
	           untracked_json.data ? (const char *)untracked_json.data : "[]");
	buf_printf(fields_out, ",\"rebaseInProgress\":%s,\"mergeInProgress\":%s,\"originUrl\":", reb ? "true" : "false",
	           mrg ? "true" : "false");
	if (origin[0])
		hw_dt_buf_append_json_str(fields_out, origin);
	else
		buf_puts(fields_out, "null");
	buf_puts(fields_out, ",\"originViolation\":");
	if (origin_bad)
		hw_dt_buf_append_json_str(fields_out, "Remote uses github2 alias; must use e9x (github.com).");
	else
		buf_puts(fields_out, "null");
	buf_printf(fields_out, ",\"buildDirsMb\":%d,\"buildDirsBreakdown\":%s", total_mb,
	           bd_json.data ? (const char *)bd_json.data : "{}");

	hw_buf_free(&bd_json);
	hw_buf_free(&dirty_json);
	hw_buf_free(&untracked_json);
	hw_buf_free(&conflicts_json);
	hw_buf_free(&st_so);
	hw_buf_free(&st_se);
	hw_buf_free(&rev_so);
	hw_buf_free(&rev_se);
	hw_buf_free(&rem_so);
	hw_buf_free(&rem_se);
	return 0;
}

static int count_porcelain_worktrees(const char *repo) {
	const char *argv[] = {"git", "-C", repo, "worktree", "list", "--porcelain", NULL};
	hw_buf so, se;
	hw_buf_init(&so);
	hw_buf_init(&se);
	int rc = git_capture(argv, 5000ULL, &so, &se);
	int cnt = 0;
	if (rc == 0 && so.data) {
		const char *p = (const char *)so.data;
		while ((p = strstr(p, "worktree ")) != NULL) {
			if (p == (const char *)so.data || p[-1] == '\n') cnt++;
			p += 9;
		}
	}
	hw_buf_free(&so);
	hw_buf_free(&se);
	return cnt > 0 ? cnt : 1;
}

int hw_ops_worktree_status(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char wt[512] = "";
	if (!hw_dt_json_get_str(args_json, "path", wt, sizeof(wt)) || !wt[0]) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Missing required argument: path\"}");
		buf_nul(out);
		return -1;
	}
	hw_buf fields;
	hw_buf_init(&fields);
	int rc = inspect_wt_inner(wt, &fields, NULL, 0, NULL, NULL, NULL, NULL, 0);
	if (rc == -1) {
		if (is_error) *is_error = 1;
		char emsg[600];
		snprintf(emsg, sizeof(emsg), "Worktree path does not exist: %s", wt);
		buf_puts(out, "{\"ok\":false,\"path\":");
		hw_dt_buf_append_json_str(out, wt);
		buf_puts(out, ",\"exists\":false,\"error\":");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		hw_buf_free(&fields);
		return -1;
	}
	if (rc != 0) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"path\":");
		hw_dt_buf_append_json_str(out, wt);
		buf_puts(out, ",\"error\":\"git status failed\"}");
		buf_nul(out);
		hw_buf_free(&fields);
		return -1;
	}
	buf_puts(out, "{\"ok\":true,");
	(void)hw_buf_append(out, fields.data, fields.len);
	buf_puts(out, "}");
	buf_nul(out);
	hw_buf_free(&fields);
	return 0;
}

int hw_ops_worktree_create(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char project[128] = "", repo_path[512] = "", name[128] = "", branch[128] = "";
	char base_ref[128] = "HEAD", wt_path[512] = "";
	(void)hw_dt_json_get_str(args_json, "project", project, sizeof(project));
	(void)hw_dt_json_get_str(args_json, "repoPath", repo_path, sizeof(repo_path));
	(void)hw_dt_json_get_str(args_json, "name", name, sizeof(name));
	(void)hw_dt_json_get_str(args_json, "branch", branch, sizeof(branch));
	(void)hw_dt_json_get_str(args_json, "baseRef", base_ref, sizeof(base_ref));
	(void)hw_dt_json_get_str(args_json, "worktreePath", wt_path, sizeof(wt_path));
	int detach = hw_dt_json_get_bool(args_json, "detach", 0);
	if (!base_ref[0]) snprintf(base_ref, sizeof(base_ref), "HEAD");

	const char *repo = NULL;
	if (repo_path[0]) {
		repo = repo_path;
	} else if (project[0]) {
		const char *canon = NULL;
		if (!hw_dt_resolve_project(project, &canon, &repo)) repo = NULL;
	}
	if (!repo || !repo[0]) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Provide a known `project` or an explicit `repoPath`.\"}");
		buf_nul(out);
		return -1;
	}
	if (!name[0] && !wt_path[0]) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Provide `name` or `worktreePath`.\"}");
		buf_nul(out);
		return -1;
	}
	if (name[0] && !hw_dt_is_safe_name(name)) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Invalid worktree name\"}");
		buf_nul(out);
		return -1;
	}

	char dest[640];
	if (wt_path[0])
		snprintf(dest, sizeof(dest), "%s", wt_path);
	else
		snprintf(dest, sizeof(dest), "%s/.worktrees/%s", repo, name);

	if (path_exists(dest)) {
		if (is_error) *is_error = 1;
		char emsg[700];
		snprintf(emsg, sizeof(emsg), "Target worktree path already exists: %s", dest);
		buf_puts(out, "{\"ok\":false,\"error\":");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		return -1;
	}

	// Verify origin is not github2 / jail-github2.
	const char *rem_argv[] = {"git", "-C", repo, "remote", "get-url", "origin", NULL};
	hw_buf rem_so, rem_se;
	hw_buf_init(&rem_so);
	hw_buf_init(&rem_se);
	if (git_capture(rem_argv, 5000ULL, &rem_so, &rem_se) == 0 && rem_so.data) {
		char origin[512];
		snprintf(origin, sizeof(origin), "%s", (const char *)rem_so.data);
		trim_nl(origin);
		if (is_github2_url(origin)) {
			if (is_error) *is_error = 1;
			char emsg[640];
			snprintf(
			    emsg, sizeof(emsg),
			    "Refusing to branch worktree from disallowed remote '%s'. Switch remote to e9x (git@github.com:...) first.",
			    origin);
			buf_puts(out, "{\"ok\":false,\"error\":");
			hw_dt_buf_append_json_str(out, emsg);
			buf_puts(out, "}");
			buf_nul(out);
			hw_buf_free(&rem_so);
			hw_buf_free(&rem_se);
			return -1;
		}
	}
	hw_buf_free(&rem_so);
	hw_buf_free(&rem_se);

	int existing_cnt = count_porcelain_worktrees(repo);
	int free_gb = get_disk_free_gb(repo);

	// Create parent dir of destination.
	char dest_copy[640];
	snprintf(dest_copy, sizeof(dest_copy), "%s", dest);
	char *parent = dirname(dest_copy);
	mkdir_p(parent);

	const char *add_argv[12];
	size_t ac = 0;
	add_argv[ac++] = "git";
	add_argv[ac++] = "-C";
	add_argv[ac++] = repo;
	add_argv[ac++] = "worktree";
	add_argv[ac++] = "add";

	char ref_name[256] = "";
	if (detach) {
		add_argv[ac++] = "--detach";
		add_argv[ac++] = dest;
		add_argv[ac++] = base_ref;
	} else {
		const char *bname = branch[0] ? branch : name;
		if (!hw_dt_is_safe_name(bname)) {
			if (is_error) *is_error = 1;
			buf_puts(out, "{\"ok\":false,\"error\":\"Invalid branch name\"}");
			buf_nul(out);
			return -1;
		}
		snprintf(ref_name, sizeof(ref_name), "refs/heads/%s", bname);
		const char *chk_argv[] = {"git", "-C", repo, "show-ref", "--verify", "--quiet", ref_name, NULL};
		hw_buf cso, cse;
		hw_buf_init(&cso);
		hw_buf_init(&cse);
		int exists = (git_capture(chk_argv, 5000ULL, &cso, &cse) == 0);
		hw_buf_free(&cso);
		hw_buf_free(&cse);
		if (exists) {
			add_argv[ac++] = dest;
			add_argv[ac++] = bname;
		} else {
			add_argv[ac++] = "-b";
			add_argv[ac++] = bname;
			add_argv[ac++] = dest;
			add_argv[ac++] = base_ref;
		}
	}
	add_argv[ac] = NULL;

	hw_buf aso, ase;
	hw_buf_init(&aso);
	hw_buf_init(&ase);
	int rc = git_capture(add_argv, 30000ULL, &aso, &ase);
	if (rc != 0) {
		if (is_error) *is_error = 1;
		const char *emsg = (ase.data && ase.len)   ? (const char *)ase.data
		                   : (aso.data && aso.len) ? (const char *)aso.data
		                                           : "git worktree add failed";
		buf_puts(out, "{\"ok\":false,\"repo\":");
		hw_dt_buf_append_json_str(out, repo);
		buf_puts(out, ",\"path\":");
		hw_dt_buf_append_json_str(out, dest);
		buf_puts(out, ",\"error\":");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		hw_buf_free(&aso);
		hw_buf_free(&ase);
		return -1;
	}
	hw_buf_free(&aso);
	hw_buf_free(&ase);

	hw_buf fields;
	hw_buf_init(&fields);
	(void)inspect_wt_inner(dest, &fields, NULL, 0, NULL, NULL, NULL, NULL, 0);

	buf_puts(out, "{\"ok\":true,\"repo\":");
	hw_dt_buf_append_json_str(out, repo);
	buf_puts(out, ",");
	(void)hw_buf_append(out, fields.data, fields.len);
	buf_puts(out, ",\"warnings\":[");
	int wcnt = 0;
	if (existing_cnt >= 3) {
		char wmsg[200];
		snprintf(
		    wmsg, sizeof(wmsg),
		    "Repo already has %d worktrees; coordinate with lil xan if keeping >3 worktrees or heavy build/target dirs.",
		    existing_cnt);
		hw_dt_buf_append_json_str(out, wmsg);
		wcnt++;
	}
	if (free_gb >= 0 && free_gb < 25) {
		if (wcnt > 0) buf_puts(out, ",");
		char wmsg[128];
		snprintf(wmsg, sizeof(wmsg), "Low free disk on devbox (%dG); avoid large target/ copies.", free_gb);
		hw_dt_buf_append_json_str(out, wmsg);
	}
	buf_puts(out, "]}");
	buf_nul(out);
	hw_buf_free(&fields);
	return 0;
}

int hw_ops_worktree_sync(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char wt[512] = "", mode[32] = "fetch", remote[128] = "origin", branch[128] = "";
	if (!hw_dt_json_get_str(args_json, "path", wt, sizeof(wt)) || !wt[0]) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Missing required argument: path\"}");
		buf_nul(out);
		return -1;
	}
	(void)hw_dt_json_get_str(args_json, "mode", mode, sizeof(mode));
	(void)hw_dt_json_get_str(args_json, "remote", remote, sizeof(remote));
	(void)hw_dt_json_get_str(args_json, "branch", branch, sizeof(branch));
	int abort_on_conflict = hw_dt_json_get_bool(args_json, "abortOnConflict", 0);
	if (!mode[0]) snprintf(mode, sizeof(mode), "fetch");
	if (!remote[0]) snprintf(remote, sizeof(remote), "origin");

	if (strcmp(mode, "fetch") != 0 && strcmp(mode, "ff") != 0 && strcmp(mode, "rebase") != 0) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Invalid sync mode; use fetch, ff, or rebase.\"}");
		buf_nul(out);
		return -1;
	}

	const char *fetch_argv[] = {"git", "-C", wt, "fetch", remote, "--prune", NULL};
	hw_buf fso, fse;
	hw_buf_init(&fso);
	hw_buf_init(&fse);
	if (git_capture(fetch_argv, 30000ULL, &fso, &fse) != 0) {
		if (is_error) *is_error = 1;
		const char *emsg = (fse.data && fse.len)   ? (const char *)fse.data
		                   : (fso.data && fso.len) ? (const char *)fso.data
		                                           : "git fetch failed";
		buf_puts(out, "{\"ok\":false,\"stage\":\"fetch\",\"path\":");
		hw_dt_buf_append_json_str(out, wt);
		buf_puts(out, ",\"error\":");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		hw_buf_free(&fso);
		hw_buf_free(&fse);
		return -1;
	}
	hw_buf_free(&fso);
	hw_buf_free(&fse);

	if (strcmp(mode, "fetch") == 0) {
		hw_buf fields;
		hw_buf_init(&fields);
		(void)inspect_wt_inner(wt, &fields, NULL, 0, NULL, NULL, NULL, NULL, 0);
		buf_puts(out, "{\"ok\":true,\"mode\":\"fetch\",");
		(void)hw_buf_append(out, fields.data, fields.len);
		buf_puts(out, "}");
		buf_nul(out);
		hw_buf_free(&fields);
		return 0;
	}

	char target_ref[280];
	if (branch[0])
		snprintf(target_ref, sizeof(target_ref), "%s/%s", remote, branch);
	else
		snprintf(target_ref, sizeof(target_ref), "@{u}");

	const char *sync_argv[8];
	if (strcmp(mode, "ff") == 0) {
		sync_argv[0] = "git";
		sync_argv[1] = "-C";
		sync_argv[2] = wt;
		sync_argv[3] = "merge";
		sync_argv[4] = "--ff-only";
		sync_argv[5] = target_ref;
		sync_argv[6] = NULL;
	} else {
		sync_argv[0] = "git";
		sync_argv[1] = "-C";
		sync_argv[2] = wt;
		sync_argv[3] = "rebase";
		sync_argv[4] = target_ref;
		sync_argv[5] = NULL;
	}

	hw_buf sso, sse;
	hw_buf_init(&sso);
	hw_buf_init(&sse);
	int rc = git_capture(sync_argv, 30000ULL, &sso, &sse);
	if (rc != 0) {
		hw_buf after;
		hw_buf_init(&after);
		char cur_branch[128] = "", conflicts[2048] = "[]";
		int reb = 0;
		(void)inspect_wt_inner(wt, &after, cur_branch, sizeof(cur_branch), NULL, NULL, &reb, conflicts,
		                       sizeof(conflicts));
		hw_buf_free(&after);
		if (abort_on_conflict && strcmp(mode, "rebase") == 0 && reb) {
			const char *ab_argv[] = {"git", "-C", wt, "rebase", "--abort", NULL};
			hw_buf aso, ase;
			hw_buf_init(&aso);
			hw_buf_init(&ase);
			(void)git_capture(ab_argv, 10000ULL, &aso, &ase);
			hw_buf_free(&aso);
			hw_buf_free(&ase);
		}
		if (is_error) *is_error = 1;
		const char *emsg = (sse.data && sse.len)   ? (const char *)sse.data
		                   : (sso.data && sso.len) ? (const char *)sso.data
		                                           : "git sync failed";
		buf_puts(out, "{\"ok\":false,\"stage\":");
		hw_dt_buf_append_json_str(out, mode);
		buf_puts(out, ",\"path\":");
		hw_dt_buf_append_json_str(out, wt);
		buf_puts(out, ",\"branch\":");
		if (cur_branch[0])
			hw_dt_buf_append_json_str(out, cur_branch);
		else
			buf_puts(out, "null");
		buf_printf(out, ",\"conflicts\":%s,\"rebaseInProgress\":%s,\"error\":", conflicts,
		           (!abort_on_conflict && reb) ? "true" : "false");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		hw_buf_free(&sso);
		hw_buf_free(&sse);
		return -1;
	}
	hw_buf_free(&sso);
	hw_buf_free(&sse);

	hw_buf fields;
	hw_buf_init(&fields);
	(void)inspect_wt_inner(wt, &fields, NULL, 0, NULL, NULL, NULL, NULL, 0);
	buf_puts(out, "{\"ok\":true,\"mode\":");
	hw_dt_buf_append_json_str(out, mode);
	buf_puts(out, ",");
	(void)hw_buf_append(out, fields.data, fields.len);
	buf_puts(out, "}");
	buf_nul(out);
	hw_buf_free(&fields);
	return 0;
}

int hw_ops_worktree_cleanup(const char *args_json, hw_buf *out, int *is_error) {
	if (is_error) *is_error = 0;
	char wt[512] = "";
	if (!hw_dt_json_get_str(args_json, "path", wt, sizeof(wt)) || !wt[0]) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"error\":\"Missing required argument: path\"}");
		buf_nul(out);
		return -1;
	}
	int force = hw_dt_json_get_bool(args_json, "force", 0);
	int remove_branch = hw_dt_json_get_bool(args_json, "removeBranch", 0);

	if (!path_exists(wt)) {
		if (is_error) *is_error = 1;
		char emsg[600];
		snprintf(emsg, sizeof(emsg), "Worktree path does not exist: %s", wt);
		buf_puts(out, "{\"ok\":false,\"path\":");
		hw_dt_buf_append_json_str(out, wt);
		buf_puts(out, ",\"error\":");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		return -1;
	}

	char branch[128] = "";
	int clean = 1, build_mb = 0;
	hw_buf st_fields;
	hw_buf_init(&st_fields);
	int st_rc = inspect_wt_inner(wt, &st_fields, branch, sizeof(branch), &clean, &build_mb, NULL, NULL, 0);
	hw_buf_free(&st_fields);

	// Check whether wt is the primary repo checkout.
	const char *cd_argv[] = {"git", "-C", wt, "rev-parse", "--path-format=absolute", "--git-common-dir", NULL};
	hw_buf cso, cse;
	hw_buf_init(&cso);
	hw_buf_init(&cse);
	char main_repo[640] = "";
	if (git_capture(cd_argv, 5000ULL, &cso, &cse) == 0 && cso.data) {
		char common_dir[640];
		snprintf(common_dir, sizeof(common_dir), "%s", (const char *)cso.data);
		trim_nl(common_dir);
		snprintf(main_repo, sizeof(main_repo), "%s", dirname(common_dir));
	}
	hw_buf_free(&cso);
	hw_buf_free(&cse);

	char *real_wt = realpath(wt, NULL);
	char *real_main = main_repo[0] ? realpath(main_repo, NULL) : NULL;
	const char *rwt = real_wt ? real_wt : wt;
	const char *rmain = real_main ? real_main : main_repo;
	if (rmain[0] && strcmp(rwt, rmain) == 0) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"path\":");
		hw_dt_buf_append_json_str(out, wt);
		buf_puts(out, ",\"error\":\"Refusing to remove the primary repository checkout.\"}");
		buf_nul(out);
		free(real_wt);
		free(real_main);
		return -1;
	}

	if (st_rc == 0 && !clean && !force) {
		if (is_error) *is_error = 1;
		buf_puts(out, "{\"ok\":false,\"path\":");
		hw_dt_buf_append_json_str(out, wt);
		buf_puts(
		    out,
		    ",\"error\":\"Worktree has uncommitted changes or untracked files. Commit/stash them or pass force=true.\"}");
		buf_nul(out);
		free(real_wt);
		free(real_main);
		return -1;
	}

	hw_buf stopped_ids;
	hw_buf_init(&stopped_ids);
	(void)hw_ops_dev_stop_for_worktree(rwt, &stopped_ids);
	free(real_wt);
	free(real_main);

	int total_mb = du_mb(wt);
	if (total_mb <= 0) total_mb = build_mb;

	for (size_t i = 0; i < sizeof(HEAVY_BUILD_DIRS) / sizeof(HEAVY_BUILD_DIRS[0]); i++) {
		char sub[700];
		snprintf(sub, sizeof(sub), "%s/%s", wt, HEAVY_BUILD_DIRS[i]);
		if (path_exists(sub)) (void)rm_rf(sub);
	}

	char wt_copy[640];
	snprintf(wt_copy, sizeof(wt_copy), "%s", wt);
	const char *repo_for_rm = main_repo[0] ? main_repo : dirname(wt_copy);

	const char *rm_argv[8];
	size_t rc_argc = 0;
	rm_argv[rc_argc++] = "git";
	rm_argv[rc_argc++] = "-C";
	rm_argv[rc_argc++] = repo_for_rm;
	rm_argv[rc_argc++] = "worktree";
	rm_argv[rc_argc++] = "remove";
	if (force) rm_argv[rc_argc++] = "--force";
	rm_argv[rc_argc++] = wt;
	rm_argv[rc_argc] = NULL;

	hw_buf rso, rse;
	hw_buf_init(&rso);
	hw_buf_init(&rse);
	if (git_capture(rm_argv, 20000ULL, &rso, &rse) != 0) {
		if (is_error) *is_error = 1;
		const char *emsg = (rse.data && rse.len)   ? (const char *)rse.data
		                   : (rso.data && rso.len) ? (const char *)rso.data
		                                           : "git worktree remove failed";
		buf_puts(out, "{\"ok\":false,\"path\":");
		hw_dt_buf_append_json_str(out, wt);
		buf_printf(out,
		           ",\"stoppedDevServers\":%s,\"error\":", stopped_ids.data ? (const char *)stopped_ids.data : "[]");
		hw_dt_buf_append_json_str(out, emsg);
		buf_puts(out, "}");
		buf_nul(out);
		hw_buf_free(&rso);
		hw_buf_free(&rse);
		hw_buf_free(&stopped_ids);
		return -1;
	}
	hw_buf_free(&rso);
	hw_buf_free(&rse);

	const char *pr_argv[] = {"git", "-C", repo_for_rm, "worktree", "prune", NULL};
	hw_buf pso, pse;
	hw_buf_init(&pso);
	hw_buf_init(&pse);
	(void)git_capture(pr_argv, 10000ULL, &pso, &pse);
	hw_buf_free(&pso);
	hw_buf_free(&pse);

	int branch_deleted = 0;
	if (remove_branch && branch[0] && strcmp(branch, "master") != 0 && strcmp(branch, "main") != 0) {
		const char *del_argv[] = {"git", "-C", repo_for_rm, "branch", force ? "-D" : "-d", branch, NULL};
		hw_buf dso, dse;
		hw_buf_init(&dso);
		hw_buf_init(&dse);
		branch_deleted = (git_capture(del_argv, 5000ULL, &dso, &dse) == 0);
		hw_buf_free(&dso);
		hw_buf_free(&dse);
	}

	int free_gb = get_disk_free_gb(repo_for_rm);
	char note[768];
	snprintf(note, sizeof(note), "Removed worktree %s (freed ~%d MB; devbox free %dG).", wt, total_mb,
	         free_gb >= 0 ? free_gb : 0);

	buf_puts(out, "{\"ok\":true,\"removedPath\":");
	hw_dt_buf_append_json_str(out, wt);
	buf_printf(out, ",\"freedMb\":%d,\"stoppedDevServers\":%s,\"branchDeleted\":%s,\"branch\":", total_mb,
	           stopped_ids.data ? (const char *)stopped_ids.data : "[]", branch_deleted ? "true" : "false");
	if (branch[0])
		hw_dt_buf_append_json_str(out, branch);
	else
		buf_puts(out, "null");
	buf_printf(out, ",\"diskFreeGb\":%d,\"noteForLilXan\":", free_gb >= 0 ? free_gb : 0);
	hw_dt_buf_append_json_str(out, note);
	buf_puts(out, "}");
	buf_nul(out);

	hw_buf_free(&stopped_ids);
	return 0;
}

// ---- Registration table (schemas copied verbatim from mcp/server.mjs) ------------------------

static const char
    *const
        WT_TOOL_SCHEMAS[] =
            {
                "{\"name\":\"hw_worktree_create\",\"description\":\"Safely create a new git worktree (verifying e9x origin, rejecting github2, warning when >3 worktrees or low disk).\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"project\":{\"type\":\"string\",\"description\":\"Project name.\"},\"repoPath\":{\"type\":\"string\",\"description\":\"Explicit repository path.\"},\"name\":{\"type\":\"string\",\"description\":\"Short worktree name (created under <repo>/.worktrees/<name>).\"},\"branch\":{\"type\":\"string\",\"description\":\"Branch name to create or check out (defaults to `name`).\"},\"baseRef\":{\"type\":\"string\",\"description\":\"Base ref to branch from (default HEAD).\"},\"worktreePath\":{\"type\":\"string\",\"description\":\"Optional explicit worktree directory path.\"},\"detach\":{\"type\":\"boolean\",\"description\":\"Create detached HEAD worktree (default false).\"}}}}",
                "{\"name\":\"hw_worktree_status\",\"description\":\"Inspect a worktree's branch, dirty/untracked files, merge/rebase state, conflicts, origin URL, and build dir disk usage.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"description\":\"Worktree directory path.\"}},\"required\":[\"path\"]}}",
                "{\"name\":\"hw_worktree_sync\",\"description\":\"Fetch, fast-forward, or rebase a worktree safely with structured conflict reporting.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"description\":\"Worktree directory path.\"},\"mode\":{\"type\":\"string\",\"enum\":[\"fetch\",\"ff\",\"rebase\"],\"description\":\"Sync mode (default fetch).\"},\"remote\":{\"type\":\"string\",\"description\":\"Git remote (default origin).\"},\"branch\":{\"type\":\"string\",\"description\":\"Remote branch name (defaults to upstream).\"},\"abortOnConflict\":{\"type\":\"boolean\",\"description\":\"Automatically run `git rebase --abort` if rebase conflicts (default false).\"}},\"required\":[\"path\"]}}",
                "{\"name\":\"hw_worktree_cleanup\",\"description\":\"Cleanly stop any dev servers in a worktree, delete heavy build dirs (target/, build/, dist/), remove the git worktree, prune git metadata, and report freed MB for lil xan.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\",\"description\":\"Worktree directory path.\"},\"force\":{\"type\":\"boolean\",\"description\":\"Force removal even with uncommitted/untracked files (default false).\"},\"removeBranch\":{\"type\":\"boolean\",\"description\":\"Also delete the worktree's local branch (default false).\"}},\"required\":[\"path\"]}}",
};

const char *const *hw_ops_worktree_schemas(size_t *count_out) {
	if (count_out) *count_out = sizeof(WT_TOOL_SCHEMAS) / sizeof(WT_TOOL_SCHEMAS[0]);
	return WT_TOOL_SCHEMAS;
}

int hw_ops_worktree_register(int (*add_tool)(const char *schema_json, void *ud), void *ud) {
	if (!add_tool) return -1;
	size_t n = sizeof(WT_TOOL_SCHEMAS) / sizeof(WT_TOOL_SCHEMAS[0]);
	for (size_t i = 0; i < n; i++) {
		int rc = add_tool(WT_TOOL_SCHEMAS[i], ud);
		if (rc != 0) return rc;
	}
	return 0;
}

int hw_ops_worktree_exec(const char *tool_name, const char *args_json, hw_buf *out, int *is_error) {
	if (!tool_name) return 0;
	if (strcmp(tool_name, "hw_worktree_create") == 0) {
		(void)hw_ops_worktree_create(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_worktree_status") == 0) {
		(void)hw_ops_worktree_status(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_worktree_sync") == 0) {
		(void)hw_ops_worktree_sync(args_json, out, is_error);
		return 1;
	}
	if (strcmp(tool_name, "hw_worktree_cleanup") == 0) {
		(void)hw_ops_worktree_cleanup(args_json, out, is_error);
		return 1;
	}
	return 0;
}
