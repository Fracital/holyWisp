/*
 * engine/legacy_client.h - Legacy Roblox client playback, era validation, asset indexing,
 * isolated offline sandbox launcher, build discovery, and Luau script extraction fallback.
 *
 * Manages archived classic Roblox builds (2007-2013, e.g. archive.org ROBLOX20072013) alongside
 * parsed .rbxl/.rbxm place files (hw_rcc_place). When an era client binary cannot run locally
 * (e.g. Windows PE without Wine or era mismatch), extracted Script/LocalScript/ModuleScript
 * sources can be handed directly to holyWisp's sandboxed Luau VM (engine/luau_vm.h).
 *
 * Threading: hw_legacy_client handles are single-threaded (owned by the caller). Build discovery
 * and place/script helpers are stateless and thread-safe.
 */
#ifndef HOLYWISP_ENGINE_LEGACY_CLIENT_H
#define HOLYWISP_ENGINE_LEGACY_CLIENT_H

#include "../apps/rcc_rooms.h"
#include "luau_vm.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- Constants & limits -----------------------------------------------------------------------

#define HW_LEGACY_PATH_MAX          512u
#define HW_LEGACY_TAIL_BYTES        4096u
#define HW_LEGACY_DEFAULT_TIMEOUT_S 10u
#define HW_LEGACY_SANDBOX_PREFIX    "/tmp/holywisp-legacy-"

// ---- Version & Era model ----------------------------------------------------------------------

typedef enum hw_legacy_era {
	HW_LEGACY_ERA_UNKNOWN = 0,
	HW_LEGACY_ERA_2006_2007 = 1, // Classic Early (0.3.x, XML places, pre-2008)
	HW_LEGACY_ERA_2008_2009 = 2, // Classic (0.3.6xx - 0.5x, HopperBin/Hint era)
	HW_LEGACY_ERA_2010_2011 = 3, // Golden (0.6x - 0.9x, early Terrain/Studio)
	HW_LEGACY_ERA_2012_2013 = 4, // Modern Classic (0.100 - 0.140, binary RBXL rollout)
	HW_LEGACY_ERA_2014_PLUS = 5  // Post-2013 (0.141+, FilteringEnabled / R15)
} hw_legacy_era;

typedef struct hw_legacy_version {
	uint32_t major;
	uint32_t minor;
	uint32_t patch;
	uint32_t build;
	uint16_t year; // 0 if unknown (e.g. 2007..2013)
	int has_tuple; // 1 if major.minor.patch[.build] was parsed
	int valid;     // 1 if either tuple or year was parsed
} hw_legacy_version;

const char *hw_legacy_era_name(hw_legacy_era era);
hw_legacy_era hw_legacy_era_from_year(uint16_t year);
hw_legacy_era hw_legacy_era_from_version(const hw_legacy_version *ver);
int hw_legacy_version_parse(const char *str, hw_legacy_version *out);
int hw_legacy_version_cmp(const hw_legacy_version *a, const hw_legacy_version *b);

// ---- Place era validation ---------------------------------------------------------------------

typedef enum hw_legacy_compat {
	HW_LEGACY_COMPAT_EXACT = 0,    // Place era matches client build era
	HW_LEGACY_COMPAT_WARN = 1,     // Adjacent newer client era; may run with minor quirks
	HW_LEGACY_COMPAT_MISMATCH = 2, // Incompatible era (e.g. 2007 place on 2013 client, or client older than place)
	HW_LEGACY_COMPAT_UNKNOWN = 3   // Insufficient metadata on place or client to judge
} hw_legacy_compat;

typedef struct hw_legacy_place_info {
	int64_t place_version;   // PlaceVersion property (-1 if absent)
	int64_t roblox_place_id; // RobloxPlaceId / PlaceId property (-1 if absent)
	uint16_t inferred_year;  // 0 if unknown
	hw_legacy_era era;
	size_t script_count;     // Script + LocalScript + ModuleScript instances with Source
	size_t source_bytes;     // Total Source property byte count
	int has_modern_classes;  // ModuleScript / RemoteEvent / ReplicatedStorage / MeshPart
	int has_classic_classes; // HopperBin / Hint / Message
} hw_legacy_place_info;

typedef struct hw_legacy_validation {
	hw_legacy_compat compat;
	hw_legacy_era place_era;
	hw_legacy_era client_era;
	hw_legacy_place_info place_info;
	char reason[256];
} hw_legacy_validation;

// ---- Client build asset index -----------------------------------------------------------------

typedef enum hw_legacy_asset_kind {
	HW_LEGACY_ASSET_DLL = 0,
	HW_LEGACY_ASSET_PAK = 1,
	HW_LEGACY_ASSET_XML = 2,
	HW_LEGACY_ASSET_DAT = 3
} hw_legacy_asset_kind;

typedef struct hw_legacy_asset {
	char *name;     // Basename (e.g. "RobloxProxy.dll", "AppSettings.xml")
	char *rel_path; // Path relative to client build directory
	uint64_t size;  // File size in bytes
	int64_t mtime;  // Modification time (seconds since epoch)
	hw_legacy_asset_kind kind;
} hw_legacy_asset;

typedef struct hw_legacy_asset_index {
	hw_legacy_asset *items; // Sorted by name (ascending, case-insensitive tie-broken by rel_path)
	size_t count;
	size_t cap;
	uint64_t total_bytes;
} hw_legacy_asset_index;

void hw_legacy_asset_index_free(hw_legacy_asset_index *idx);
const hw_legacy_asset *hw_legacy_asset_index_find(const hw_legacy_asset_index *idx, const char *name);

// ---- Build discovery --------------------------------------------------------------------------

typedef struct hw_legacy_build {
	char *path;            // Full path to extracted build directory or archive file
	char *name;            // Basename of directory or archive
	hw_legacy_version ver; // Parsed version & year
	hw_legacy_era era;     // Mapped era
	int is_archive;        // 1 for .zip/.7z/.tar/.tgz, 0 for extracted directory
	uint64_t size_bytes;   // Archive file size (0 for directories)
} hw_legacy_build;

typedef struct hw_legacy_build_list {
	hw_legacy_build *builds; // Sorted ascending by hw_legacy_version_cmp()
	size_t count;
	size_t cap;
} hw_legacy_build_list;

// Walk root recursively and return all discovered client builds sorted by version.
// Caller owns the returned list and must release it with hw_legacy_build_list_free().
// Returns NULL on invalid root or I/O error.
hw_legacy_build_list *hw_legacy_client_find_build(const char *root);
void hw_legacy_build_list_free(hw_legacy_build_list *list);
const hw_legacy_build *hw_legacy_build_list_pick_for_era(const hw_legacy_build_list *list, hw_legacy_era era);

// ---- Script source extraction & Luau VM handoff -----------------------------------------------

typedef enum hw_legacy_script_kind {
	HW_LEGACY_SCRIPT_SERVER = 0, // Script
	HW_LEGACY_SCRIPT_LOCAL = 1,  // LocalScript
	HW_LEGACY_SCRIPT_MODULE = 2  // ModuleScript
} hw_legacy_script_kind;

typedef struct hw_legacy_script {
	char *name;
	char *source; // NUL-terminated copy of Source property
	size_t source_len;
	hw_legacy_script_kind kind;
	int32_t instance_ref;
	int32_t parent_ref;
	int disabled;
} hw_legacy_script;

typedef struct hw_legacy_script_list {
	hw_legacy_script *scripts;
	size_t count;
	size_t cap;
	size_t total_source_bytes;
} hw_legacy_script_list;

#define HW_LEGACY_RUN_SERVER_SCRIPTS   (1u << 0)
#define HW_LEGACY_RUN_LOCAL_SCRIPTS    (1u << 1)
#define HW_LEGACY_RUN_MODULE_SCRIPTS   (1u << 2)
#define HW_LEGACY_RUN_INCLUDE_DISABLED (1u << 3)
#define HW_LEGACY_RUN_DEFAULT          (HW_LEGACY_RUN_SERVER_SCRIPTS | HW_LEGACY_RUN_LOCAL_SCRIPTS)

typedef struct hw_legacy_script_run_result {
	size_t extracted;
	size_t executed;
	size_t skipped_disabled;
	size_t skipped_kind;
	size_t failed;
	hw_luau_err first_err;
	char first_err_script[128];
} hw_legacy_script_run_result;

typedef hw_luau_err (*hw_legacy_luau_exec_fn)(hw_luau_vm *vm, const char *src, size_t len);

int hw_legacy_client_extract_scripts(const hw_rcc_place *place, hw_legacy_script_list *out);
void hw_legacy_script_list_free(hw_legacy_script_list *list);

// Extract Script/LocalScript/ModuleScript sources from place and hand matching scripts to vm
// through exec_fn. Returns 0 when all executed scripts succeeded, -1 on error or script failure.
int hw_legacy_client_run_scripts(const hw_rcc_place *place, hw_luau_vm *vm, hw_legacy_luau_exec_fn exec_fn,
                                 unsigned flags, hw_legacy_script_run_result *out);

// Convenience wrapper that binds directly to hw_luau_vm_exec() from engine/luau_vm.h.
static inline int hw_legacy_client_exec_in_luau(const hw_rcc_place *place, hw_luau_vm *vm, unsigned flags,
                                                hw_legacy_script_run_result *out) {
	return hw_legacy_client_run_scripts(place, vm, hw_luau_vm_exec, flags, out);
}

// ---- Isolated sandbox launch & hw_legacy_client handle ----------------------------------------

typedef struct hw_legacy_launch_opts {
	const char *executable; // Optional override binary; NULL auto-detects inside client_dir
	uint32_t timeout_ms;    // Hard wall-clock timeout in ms (0 -> 10000 ms)
	int keep_sandbox;       // 0 = remove /tmp/holywisp-legacy-* after exit; 1 = keep for inspection
	int allow_era_mismatch; // 0 = refuse launch on HW_LEGACY_COMPAT_MISMATCH; 1 = proceed
	int offline_only;       // 1 = enforce offline AppSettings.xml + network namespace isolation
} hw_legacy_launch_opts;

typedef struct hw_legacy_launch_result {
	int launched;
	int exit_code;            // Child exit code, or -signal, or -1 if not launched
	int timed_out;            // 1 if child was killed after timeout_ms
	int reached_join;         // 1 if stdout/stderr/logs reported reaching the join stage
	int used_netns;           // 1 if CLONE_NEWNET isolated the child from all network interfaces
	int sandbox_cleaned;      // 1 if sandbox directory was verified removed after launch
	int fallback_recommended; // 1 if caller should run scripts in holyWisp's Luau + physics engine
	uint64_t elapsed_ms;
	char sandbox_path[HW_LEGACY_PATH_MAX];
	char stdout_tail[HW_LEGACY_TAIL_BYTES];
	char stderr_tail[HW_LEGACY_TAIL_BYTES];
	char error[256];
} hw_legacy_launch_result;

typedef struct hw_legacy_client {
	char place_path[HW_LEGACY_PATH_MAX];
	char client_dir[HW_LEGACY_PATH_MAX];
	hw_legacy_version client_ver;
	hw_legacy_era client_era;
	hw_rcc_place place;
	int has_place;
	hw_legacy_asset_index assets;
	int has_assets;
} hw_legacy_client;

void hw_legacy_launch_opts_default(hw_legacy_launch_opts *opts);

// Initialize a legacy client handle for (place_path, client_dir). Loads binary .rbxl/.rbxm places
// via hw_rcc_place_load() when present; XML places are accepted with has_place = 0.
int hw_legacy_client_init(hw_legacy_client *c, const char *place_path, const char *client_dir, char *err,
                          size_t err_cap);
void hw_legacy_client_free(hw_legacy_client *c);

// Enumerate *.dll, *.pak, *.xml, *.dat inside c->client_dir, indexed by name with size and mtime.
int hw_legacy_client_scan_assets(hw_legacy_client *c);

// Validate c's place against c's client era.
int hw_legacy_client_validate_place(const hw_legacy_client *c, hw_legacy_validation *out);

// Standalone validation of an already-parsed hw_rcc_place against a target client version.
int hw_legacy_client_validate_place_obj(const hw_rcc_place *place, const char *place_path,
                                        const hw_legacy_version *client_ver, hw_legacy_validation *out);

// Launch the client inside an isolated offline sandbox under /tmp/holywisp-legacy-<pid>-<seq>.
int hw_legacy_client_launch(hw_legacy_client *c, const hw_legacy_launch_opts *opts, hw_legacy_launch_result *out);

#ifdef __cplusplus
}
#endif

#endif
