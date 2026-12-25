/*
 * src/mcp/hw_ops_backup.h - Pure-C11 encrypted divide backup explorer and CLI.
 *
 * Mirrors the former mcp/lib/backup.mjs module and `holywisp backup` / `holywisp backups`
 * CLI commands without Node.js. Decrypts and browses restic snapshots stored on Google
 * Drive via SSH to `divide` (with optional fallback jump through `wisp.baby`) or locally
 * when --local is passed with RESTIC_* / RCLONE_CONFIG configured.
 */
#ifndef HW_OPS_BACKUP_H
#define HW_OPS_BACKUP_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define HW_BACKUP_DEFAULT_HOST           "root@91.199.82.174"
#define HW_BACKUP_DEFAULT_WISP_JUMP_HOST "wisp.baby"
#define HW_BACKUP_DEFAULT_PORT           8765
#define HW_BACKUP_DEFAULT_BIND           "127.0.0.1"

#define HW_BACKUP_REMOTE_RESTIC_ENV                                                                \
	"HOME=/root XDG_CACHE_HOME=/var/cache/restic RESTIC_REPOSITORY=rclone:gdrive:divide-backups "  \
	"RESTIC_PASSWORD_FILE=/root/.config/divide-backup/restic-password "                            \
	"RCLONE_CONFIG=/root/.config/rclone/rclone.conf RCLONE_DRIVE_CHUNK_SIZE=64M"

typedef struct {
	const char *label;
	const char *path;
	const char *group;
} hw_backup_quick_path;

typedef struct {
	char name[256];
	char path[1024];
	char type[32];
	uint64_t size;
	char mtime[64];
	char mode[32];
	char linktarget[512];
} hw_backup_entry;

typedef struct {
	char path[1024];
	char type[32];
	uint64_t size;
	char mtime[64];
	char mode[32];
} hw_backup_find_match;

typedef struct {
	int is_local;
	char host[256];
	char identity_file[512];
	int via_wisp_baby;
} hw_backup_conn;

/* Optional probe callback for deterministic unit testing of SSH resolution. */
typedef int (*hw_backup_probe_fn)(const char *host, const char *identity_file, const char *remote_cmd,
                                  char *stdout_buf, size_t stdout_cap, void *ud);

typedef struct {
	const char *host;
	const char *ssh_key;
	int local;
	const char *const *candidate_keys;
	size_t candidate_key_count;
	const char *home_dir;
	const char *cwd;
	hw_backup_probe_fn probe_fn;
	void *probe_ud;
} hw_backup_conn_opts;

/* Optional backend overrides for testing explorer HTTP server without SSH/restic. */
typedef struct {
	int (*get_status_json)(void *ud, char **out_json, char *err, size_t err_cap);
	int (*list_snapshots_json)(void *ud, int force, char **out_json, char *err, size_t err_cap);
	int (*list_dir_json)(void *ud, const char *snap, const char *path, int force, char **out_json,
	                     char *err, size_t err_cap);
	int (*find_files_json)(void *ud, const char *snap, const char *query, char **out_json,
	                       char *err, size_t err_cap);
	int (*preview_file_json)(void *ud, const char *snap, const char *path, size_t max_bytes,
	                         char **out_json, char *err, size_t err_cap);
	int (*stream_file)(void *ud, const char *snap, const char *path, int out_fd, char *err,
	                   size_t err_cap);
	int (*check_repo_json)(void *ud, const char *subset, char **out_json, char *err,
	                       size_t err_cap);
	void *ud;
} hw_backup_backend;

typedef struct hw_backup_server hw_backup_server;

/* CLI entrypoint wired by `holywisp backup ...` / `holywisp backups ...`. */
int hw_backup_main(int argc, char **argv);

/* Quick-jump paths shown in the explorer UI sidebar. */
const hw_backup_quick_path *hw_backup_quick_paths(size_t *count_out);

/* Input validation, quoting, and formatting helpers. */
int hw_backup_shell_quote(const char *arg, char *out, size_t cap);
int hw_backup_validate_snapshot_id(const char *id, char *out, size_t cap);
int hw_backup_normalize_path(const char *input, char *out, size_t cap);
int hw_backup_validate_search_pattern(const char *pattern, char *out, size_t cap);
int hw_backup_validate_read_data_subset(const char *subset, char *out, size_t cap);
void hw_backup_format_bytes(uint64_t bytes, char *out, size_t cap);

/* Restic NDJSON/JSON parsers. Caller frees returned arrays with free(). */
int hw_backup_parse_ls_output(const char *ndjson, const char *target_dir,
                              const char *const *snapshot_paths, size_t snapshot_path_count,
                              hw_backup_entry **out_entries, size_t *out_count);
int hw_backup_parse_find_output(const char *json, hw_backup_find_match **out_matches,
                                size_t *out_count);

/* SSH / local connection resolution with fallback to wisp.baby jump host. */
int hw_backup_resolve_connection(const hw_backup_conn_opts *opts, hw_backup_conn *out, char *err,
                                 size_t err_cap);

/* Text renderers matching backup.mjs output format. */
int hw_backup_render_status_text(const char *status_json, char *out, size_t cap);
int hw_backup_render_snapshots_text(const char *snapshots_json, char *out, size_t cap);

/* Embedded HTTP explorer server (port=0 binds an ephemeral port). */
int hw_backup_server_start(const char *bind_addr, int port, const hw_backup_backend *backend,
                           hw_backup_server **out_srv, int *out_port, char *err, size_t err_cap);
int hw_backup_server_handle_once(hw_backup_server *srv, int timeout_ms);
void hw_backup_server_stop(hw_backup_server *srv);

#endif
