/*
 * src/npm/doctor.h - Pure-C11 environment diagnostics and safe repair CLI:
 *   holywisp doctor [--json] [--offline] [--registry URL] [--home DIR] [--bin-dir DIR]
 *   holywisp setup  [--json] [--offline] [--registry URL] [--home DIR] [--bin-dir DIR]
 *
 * `doctor` inspects without modifying any file or segment.
 * `setup` applies safe, idempotent repairs owned by the current user and never
 * touches files it cannot prove safe to modify.
 */
#ifndef HOLYWISP_NPM_DOCTOR_H
#define HOLYWISP_NPM_DOCTOR_H

#include <stddef.h>
#include <stdio.h>

#define HW_DOCTOR_MAX_CHECKS 24

typedef enum {
	HW_CHECK_PASS = 0,
	HW_CHECK_FIXED = 1,
	HW_CHECK_WARN = 2,
	HW_CHECK_FAIL = 3,
	HW_CHECK_SKIP = 4
} hw_check_status;

typedef struct {
	char name[40];
	hw_check_status status;
	int needs_human;
	char detail[384];
} hw_doctor_check;

typedef struct {
	hw_doctor_check checks[HW_DOCTOR_MAX_CHECKS];
	size_t count;
	int passed;
	int fixed;
	int warnings;
	int failed;
	int manual;
} hw_doctor_report;

typedef struct {
	const char *home_dir;     /* Override for HOLYWISP_HOME (default $HOME/.holywisp) */
	const char *bin_dir;      /* Override for HOLYWISP_BIN_DIR (default $HOME/.local/bin) */
	const char *user_home;    /* Override for $HOME (for .npmrc and disk checks) */
	const char *etc_dir;      /* Override for /etc/holywisp */
	const char *shm_dir;      /* Override for /dev/shm */
	const char *self_bin;     /* Override for current executable path */
	const char *path_env;     /* Override for PATH */
	const char *registry_url; /* Override for pm.eli.gift URL */
	const char *pid_file;     /* Override for /run/holywisp/holywisp.pid */
	int offline;              /* Skip network checks when non-zero */
	int json;                 /* Emit JSON instead of plain text */
	int skip_system_probes;   /* Skip systemctl probes when non-zero (tests) */
	int is_server_override;   /* -1 = auto-detect, 0 = workstation, 1 = server */
} hw_doctor_opts;

/*
 * Main CLI dispatch hook called from src/server/main.c.
 * Returns -1 if argv[1] is not "doctor" or "setup".
 * Otherwise returns 0 when all checks pass/are fixed, 1 when any failure remains,
 * or 2 on invalid arguments.
 */
int hw_doctor_dispatch(int argc, char **argv);

/* Run read-only diagnostics into report. Returns 0 on pass, 1 if any FAIL. */
int hw_doctor_run(const hw_doctor_opts *opts, hw_doctor_report *report);

/* Run safe, idempotent repairs and re-check state. Returns 0 on pass, 1 if any FAIL remains. */
int hw_setup_run(const hw_doctor_opts *opts, hw_doctor_report *report);

/* Print report as human-readable lines or JSON to out. */
void hw_doctor_print(const hw_doctor_report *report, const char *mode, int json, FILE *out);

/* Compute lowercase hex SHA-256 of a file. Returns 0 on success, -1 on error. */
int hw_doctor_sha256_file(const char *path, char hex_out[65]);

/*
 * Reads the DT_NEEDED list of the 64-bit ELF at path and resolves each soname with dlopen(RTLD_LAZY).
 * Returns 0 when every one resolves (or the file is static), 1 when some do not (their names, comma
 * separated, in missing; the version this system has instead of the first one, such as libcrypt.so.2 for
 * libcrypt.so.1, in hint, empty when none), -1 when path is not a readable 64-bit ELF or this is not Linux.
 */
int hw_doctor_elf_needed_check(const char *path, char *missing, size_t missing_cap, char *hint, size_t hint_cap);

/* Plain words for a missing soname (and the one this system has instead), shared by doctor and update. */
void hw_doctor_missing_text(const char *missing, const char *hint, char *out, size_t cap);

#endif /* HOLYWISP_NPM_DOCTOR_H */
