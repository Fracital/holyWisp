/*
 * src/npm/scripts.c - Fail-closed --allow-scripts allowlist for package lifecycle scripts.
 * Never executes untrusted preinstall/install/postinstall by default.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/wait.h>

int hw_hnpm_script_allowed(const char *pkg_name, const char *const *allowlist, size_t allow_count);
int hw_hnpm_run_lifecycle_script(const char *pkg_name, const char *pkg_dir, const char *cmd,
                                 const char *const *allowlist, size_t allow_count, int *out_skipped);
int hw_hnpm_parse_allowlist(const char *csv, char **out_items, size_t max_items, size_t *out_count);

int hw_hnpm_script_allowed(const char *pkg_name, const char *const *allowlist, size_t allow_count) {
	if (!pkg_name || !pkg_name[0] || !allowlist || allow_count == 0) return 0;
	for (size_t i = 0; i < allow_count; i++) {
		if (!allowlist[i]) continue;
		if (strcmp(allowlist[i], "*") == 0 || strcmp(allowlist[i], pkg_name) == 0) return 1;
	}
	return 0;
}

int hw_hnpm_parse_allowlist(const char *csv, char **out_items, size_t max_items, size_t *out_count) {
	if (!out_items || !out_count) return -1;
	*out_count = 0;
	if (!csv || !csv[0]) return 0;

	const char *p = csv;
	while (*p) {
		while (*p == ',' || *p == ' ' || *p == '\t') p++;
		if (!*p) break;
		const char *start = p;
		while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
		size_t n = (size_t)(p - start);
		if (n > 0) {
			if (*out_count >= max_items) return -1;
			char *s = malloc(n + 1);
			if (!s) return -1;
			memcpy(s, start, n);
			s[n] = '\0';
			out_items[(*out_count)++] = s;
		}
	}
	return 0;
}

int hw_hnpm_run_lifecycle_script(const char *pkg_name, const char *pkg_dir, const char *cmd,
                                 const char *const *allowlist, size_t allow_count, int *out_skipped) {
	if (out_skipped) *out_skipped = 0;
	if (!pkg_name || !pkg_dir || !cmd || !cmd[0]) return -1;

	/* Fail-closed: refuse to run lifecycle scripts unless explicitly allowlisted. */
	if (!hw_hnpm_script_allowed(pkg_name, allowlist, allow_count)) {
		if (out_skipped) *out_skipped = 1;
		return 0;
	}

	pid_t pid = fork();
	if (pid < 0) return -1;
	if (pid == 0) {
		if (chdir(pkg_dir) != 0) _exit(126);
		char sh_bin[] = "/bin/sh";
		char sh_flag[] = "-c";
		char *const sh_argv[] = {sh_bin, sh_flag, (char *)cmd, NULL};
		execv("/bin/sh", sh_argv);
		_exit(127);
	}

	int status = 0;
	for (;;) {
		pid_t r = waitpid(pid, &status, 0);
		if (r < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		break;
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return -1;
	return 0;
}
