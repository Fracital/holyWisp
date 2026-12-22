/*
 * common/sandbox_stub.c - non-Linux stub for holywisp/sandbox.h.
 *
 * Forked-child namespace/Landlock/seccomp isolation is Linux-specific; on
 * Darwin and Windows, hw_sandbox_run_cmd reports HW_SANDBOX_UNAVAILABLE.
 */
#include "holywisp/sandbox.h"

#include <stdio.h>
#include <string.h>

void hw_sandbox_opts_defaults(hw_sandbox_opts *opts, hw_sandbox_tier tier) {
	if (!opts) return;
	memset(opts, 0, sizeof(*opts));
	opts->tier = tier;
	opts->limits.timeout_s = 60u;
}

int hw_sandbox_run_cmd(const hw_sandbox_opts *opts, char *const argv[], char *stdout_buf, size_t stdout_cap,
                       char *stderr_buf, size_t stderr_cap, hw_sandbox_result *result, char *err, size_t err_cap) {
	(void)opts;
	(void)argv;
	if (stdout_buf && stdout_cap) stdout_buf[0] = '\0';
	if (stderr_buf && stderr_cap) stderr_buf[0] = '\0';
	if (result) {
		memset(result, 0, sizeof(*result));
		result->exit_code = -1;
	}
	if (err && err_cap) snprintf(err, err_cap, "sandbox is only supported on Linux");
	return HW_SANDBOX_UNAVAILABLE;
}
