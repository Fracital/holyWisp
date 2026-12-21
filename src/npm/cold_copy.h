/*
 * src/npm/cold_copy.h - Pure-C11 cold-copy backup CLI and USB LUKS volume state tracker.
 *
 * Tracks a removable USB LUKS cold-storage drive by partition UUID (never by transient
 * /dev/sdX names), works completely unprivileged (zero sudo) via /dev/disk/by-uuid,
 * /proc/mounts, /sys/block, lsblk, and udisksctl helper commands, and mirrors a
 * SHA-256-verified COLD snapshot ledger atomically across both the offline host state
 * (~/.local/state/holywisp/cold-ledger.json) and the drive (<mount>/.holywisp-cold/ledger.json).
 */
#ifndef HOLYWISP_COLD_COPY_H
#define HOLYWISP_COLD_COPY_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define HW_COLD_DEFAULT_UUID  "8b1c5a3b-ee5e-4786-9137-718592d59993"
#define HW_COLD_DEFAULT_MODEL "CT2000P3PSSD8"
#define HW_COLD_DEFAULT_SLOT  "usb-luks-2tb"
#define HW_COLD_LEDGER_SCHEMA 1

typedef enum {
	HW_COLD_STATE_DISCONNECTED = 0,
	HW_COLD_STATE_LOCKED = 1,
	HW_COLD_STATE_CONNECTED = 2
} hw_cold_vol_state;

typedef struct {
	char uuid[64];
	char slot[64];
	char label[64];
	char model[128];
	char default_source[64];
	char default_remote[256];
	char state_dir[512];
	char config_path[512];
	char mount_override[512];
} hw_cold_config;

typedef struct {
	hw_cold_vol_state state;
	char uuid[64];
	char slot[64];
	char label[64];
	char model[128];
	char block_dev[256];
	char parent_dev[256];
	char mapper_dev[256];
	char mount_point[512];
	char fstype[32];
	uint64_t total_bytes;
	uint64_t used_bytes;
	uint64_t avail_bytes;
	int unlocked;
} hw_cold_volume;

typedef struct {
	char id[128];
	char rel_path[512];
	char sha256[65];
	char state[16];
	char label[64];
	char source[256];
	char volume_uuid[64];
	char volume_slot[64];
	char volume_label[64];
	uint64_t size_bytes;
	int64_t created_at;
	int64_t verified_at;
} hw_cold_entry;

typedef struct {
	int schema_version;
	char volume_uuid[64];
	char volume_slot[64];
	char volume_label[64];
	char volume_model[128];
	char last_state[32];
	char last_mount[512];
	int64_t last_seen_at;
	int64_t last_pull_at;
	hw_cold_entry *entries;
	size_t count;
	size_t cap;
} hw_cold_ledger;

/* Optional probe path overrides for deterministic testing without kernel mocks. */
typedef struct {
	const char *dev_by_uuid_dir;
	const char *proc_mounts_path;
	const char *sys_block_dir;
	const char *lsblk_json_override;
	int skip_lsblk;
} hw_cold_probe_env;

/* CLI entrypoint wired by `holywisp cold <subcommand> ...`. */
int hw_cold_main(int argc, char **argv);

/* Human-readable state string: "CONNECTED", "CONNECTED (LOCKED)", or "DISCONNECTED". */
const char *hw_cold_state_str(hw_cold_vol_state st);

/* Config loading and defaults (~/.config/holywisp/cold.json). */
void hw_cold_config_default(hw_cold_config *cfg);
int hw_cold_config_load(const char *path, hw_cold_config *cfg);

/* Non-root volume detection by UUID via /dev/disk/by-uuid, /sys/block, /proc/mounts, lsblk. */
int hw_cold_probe_volume(const hw_cold_config *cfg, const hw_cold_probe_env *env, hw_cold_volume *out);

/* Streaming SHA-256 of a file on disk using in-tree hw_sha256_*. */
int hw_cold_sha256_file(const char *path, char out_hex[65], uint64_t *out_size);

/* Ledger lifecycle, atomic persistence (temp + fsync + rename), and offline/drive reconciliation. */
void hw_cold_ledger_init(hw_cold_ledger *lg, const hw_cold_config *cfg);
void hw_cold_ledger_free(hw_cold_ledger *lg);
int hw_cold_ledger_load(const char *path, hw_cold_ledger *out);
int hw_cold_ledger_save(const char *path, const hw_cold_ledger *lg);
int hw_cold_ledger_upsert(hw_cold_ledger *lg, const hw_cold_entry *entry);
int hw_cold_ledger_reconcile(hw_cold_ledger *local_lg, hw_cold_ledger *drive_lg);

/* Register an existing file as COLD (computes SHA-256 on disk). */
int hw_cold_mark_file(hw_cold_ledger *lg, const hw_cold_volume *vol, const char *path, const char *label,
                      const char *source, hw_cold_entry *out_entry);

/* Re-hash every COLD entry on the mounted volume against the ledger. */
int hw_cold_verify_entries(hw_cold_ledger *lg, const hw_cold_volume *vol, int color, FILE *out, size_t *out_ok,
                           size_t *out_fail, size_t *out_missing);

/* Render status dashboard and aligned COLD table to out. */
int hw_cold_render_status(const hw_cold_volume *vol, const hw_cold_ledger *lg, int color, FILE *out);
int hw_cold_render_list(const hw_cold_volume *vol, const hw_cold_ledger *lg, int color, FILE *out);

#endif
